#include "SensorRecorder.h"

#include "Async/Async.h"
#include "CabCamera.h"
#include "CabLidar.h"
#include "Excavator.h"
#include "GradeJob.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonWriter.h"
#include "SoilPit.h"

static TAutoConsoleVariable<int32> CVarRecord(TEXT("VizDig.Record"), 0, TEXT("1 saves the sensors and the truth during the next job, to Saved/Recordings. Set it before play starts."));

namespace
{
	void WriteTransform(TJsonWriter<>& Json, const TCHAR* Name, const FTransform& T)
	{
		const FVector P = T.GetLocation() / 100.0;
		const FQuat Q = T.GetRotation();
		Json.WriteObjectStart(Name);
		Json.WriteValue(TEXT("position_m"), TArray<double>{ P.X, P.Y, P.Z });
		Json.WriteValue(TEXT("rotation_xyzw"), TArray<double>{ Q.X, Q.Y, Q.Z, Q.W });
		Json.WriteObjectEnd();
	}

	FString PoseText(const FMachinePose& Pose, const FTransform& Pit)
	{
		const FTransform At = Pose.Machine.GetRelativeTransform(Pit);
		const FVector P = At.GetLocation() / 100.0;
		const FQuat Q = At.GetRotation();
		return FString::Printf(TEXT(",%.5f,%.5f,%.5f,%.7f,%.7f,%.7f,%.7f,%.4f,%.3f,%.3f,%.3f,%.4f"), P.X, P.Y, P.Z, Q.X, Q.Y, Q.Z, Q.W, Pose.Swing, Pose.Lengths.X, Pose.Lengths.Y, Pose.Lengths.Z, AExcavator::BoomDegrees(Pose.Lengths.X));
	}
}

bool FSensorRecorder::IsAsked()
{
	return CVarRecord.GetValueOnGameThread() != 0;
}

FSensorRecorder::~FSensorRecorder()
{
	Stop();
}

TArray64<uint8> FSensorRecorder::MakeNpy(const ANSICHAR* Type, TConstArrayView<int32> Shape, const void* Data, int64 Bytes)
{
	FString Sizes;
	for (const int32 Size : Shape)
	{
		Sizes += FString::Printf(TEXT("%d,"), Size);
	}
	FString Header = FString::Printf(TEXT("{'descr': '%s', 'fortran_order': False, 'shape': (%s), }"), ANSI_TO_TCHAR(Type), *Sizes);
	// The data has to start at a multiple of 64 bytes, after 10 bytes of preamble and a line end.
	Header += FString::ChrN((64 - (10 + Header.Len() + 1) % 64) % 64, TEXT(' ')) + TEXT("\n");
	TArray64<uint8> Out;
	Out.Reserve(10 + Header.Len() + Bytes);
	Out.Append(reinterpret_cast<const uint8*>("\x93NUMPY\x01\x00"), 8);
	Out.Add(uint8(Header.Len() & 255));
	Out.Add(uint8(Header.Len() >> 8));
	Out.Append(reinterpret_cast<const uint8*>(TCHAR_TO_ANSI(*Header)), Header.Len());
	Out.Append(static_cast<const uint8*>(Data), Bytes);
	return Out;
}

void FSensorRecorder::Save(const FString& Name, TArray64<uint8>&& Bytes, double At, const TCHAR* Kind, int32 Sensor)
{
	Index += FString::Printf(TEXT("%.4f,%s,%d,%s\n"), At, Kind, Sensor, *Name);
	++*Writing;
	Async(EAsyncExecution::ThreadPool, [Path = Folder / Name, Bytes = MoveTemp(Bytes), Writing = Writing, Failed = Failed]()
	{
		if (!FFileHelper::SaveArrayToFile(Bytes, *Path))
		{
			++*Failed;
		}
		--*Writing;
	});
}

bool FSensorRecorder::HasRoom()
{
	constexpr uint64 Spare = 5ull * 1024 * 1024 * 1024;
	uint64 Total = 0, Free = 0;
	return !FPlatformMisc::GetDiskTotalAndFreeSpace(Folder, Total, Free) || Free > Spare;
}

void FSensorRecorder::Begin(const AExcavator& Machine, const AGradeJob& Job, TConstArrayView<UCabLidar*> Lidars, TConstArrayView<UCabCamera*> Cameras)
{
	Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Recordings") / FString::Printf(TEXT("Site%d_Level%d_Pit%d_%s"), Job.GetSiteSeed(), Job.GetPitLevel(), Job.GetPitNumber(), *FDateTime::Now().ToString()));
	IPlatformFile& Files = FPlatformFileManager::Get().GetPlatformFile();
	if (!Files.CreateDirectoryTree(*Folder) || !HasRoom())
	{
		UE_LOG(LogTemp, Warning, TEXT("RECORD can't start: no folder, or less than 5 GB free at %s"), *Folder);
		bDone = true;
		return;
	}
	const USceneComponent* House = Lidars[0]->GetAttachParent();
	const FGradeTarget Target = Job.GetTarget();
	FString Text;
	const TSharedRef<TJsonWriter<>> Json = TJsonWriterFactory<>::Create(&Text);
	Json->WriteObjectStart();
	Json->WriteValue(TEXT("format"), 3);
	Json->WriteValue(TEXT("lidar_step_m"), LidarStepM);
	Json->WriteValue(TEXT("frame"), TEXT("Origin at the middle of the pit at ground level. X along the pit, Y to the right of X, Z up: a left-handed frame, as in Unreal. Meters. Rotations turn sensor or machine axes into this frame."));
	Json->WriteValue(TEXT("site_seed"), Job.GetSiteSeed());
	Json->WriteValue(TEXT("level"), Job.GetPitLevel());
	Json->WriteValue(TEXT("pit"), Job.GetPitNumber());
	Json->WriteValue(TEXT("sense_seed"), AExcavator::GetSenseSeed());
	Json->WriteValue(TEXT("script_goes_by"), int32(AExcavator::GetSenseBy()));
	Json->WriteObjectStart(TEXT("target"));
	Json->WriteValue(TEXT("min_m"), TArray<double>{ Target.Area.Min.X, Target.Area.Min.Y });
	Json->WriteValue(TEXT("max_m"), TArray<double>{ Target.Area.Max.X, Target.Area.Max.Y });
	Json->WriteValue(TEXT("depth_m"), Target.Depth);
	Json->WriteValue(TEXT("slope_percent"), Job.Slope);
	Json->WriteValue(TEXT("tolerance_cm"), Job.Tolerance);
	Json->WriteObjectEnd();
	const FSoilHeightfield& Ground = Job.GetGround();
	Json->WriteObjectStart(TEXT("map"));
	Json->WriteValue(TEXT("rows_y"), Ground.Size.Y);
	Json->WriteValue(TEXT("columns_x"), Ground.Size.X);
	Json->WriteValue(TEXT("cell_m"), Ground.CellSizeM);
	Json->WriteValue(TEXT("origin_m"), TArray<double>{ Ground.OriginM.X, Ground.OriginM.Y });
	Json->WriteObjectEnd();
	const FSenseErrors Errors;
	Json->WriteObjectStart(TEXT("sensor_errors_one_sigma"));
	Json->WriteValue(TEXT("position_level_cm"), Errors.LevelCm);
	Json->WriteValue(TEXT("position_up_cm"), Errors.UpCm);
	Json->WriteValue(TEXT("tilt_fixed_deg"), Errors.TiltFixed);
	Json->WriteValue(TEXT("tilt_moving_deg"), Errors.TiltMoving);
	Json->WriteValue(TEXT("heading_deg"), Errors.Heading);
	Json->WriteValue(TEXT("swing_deg"), Errors.Swing);
	Json->WriteValue(TEXT("lidar_range_cm"), UCabLidar::RangeNoiseCm);
	Json->WriteObjectEnd();
	// The house turns on the machine about its own upright axis.
	const FTransform HouseAtZero = FTransform(FRotator(0.0, -Machine.GetPose().Swing, 0.0)) * House->GetComponentTransform().GetRelativeTransform(Machine.GetActorTransform());
	WriteTransform(*Json, TEXT("house_on_machine_at_zero_swing"), HouseAtZero);
	// The boom turns on the house about its own X axis.
	if (const USceneComponent* Boom = Machine.FindPart(TEXT("Boom")))
	{
		WriteTransform(*Json, TEXT("boom_on_house_at_zero"), FTransform(Boom->GetRelativeLocation()));
	}
	const auto WriteMount = [&](const USceneComponent& Sensor)
	{
		Json->WriteValue(TEXT("on"), Sensor.GetAttachParent() == House ? TEXT("house") : TEXT("boom"));
		WriteTransform(*Json, TEXT("mount"), Sensor.GetRelativeTransform());
	};
	Json->WriteArrayStart(TEXT("lidars"));
	for (const UCabLidar* Lidar : Lidars)
	{
		Json->WriteObjectStart();
		WriteMount(*Lidar);
		Json->WriteValue(TEXT("channels"), UCabLidar::Channels);
		Json->WriteValue(TEXT("tall_deg"), UCabLidar::ViewDegrees);
		Json->WriteValue(TEXT("around_deg"), UCabLidar::AroundDegrees);
		Json->WriteObjectEnd();
	}
	Json->WriteArrayEnd();
	Json->WriteArrayStart(TEXT("cameras"));
	for (const UCabCamera* Camera : Cameras)
	{
		Json->WriteObjectStart();
		WriteMount(*Camera);
		Json->WriteValue(TEXT("width"), UCabCamera::Width);
		Json->WriteValue(TEXT("height"), UCabCamera::Height);
		Json->WriteValue(TEXT("focal_px"), 0.5 * UCabCamera::Width / FMath::Tan(FMath::DegreesToRadians(0.5 * UCabCamera::AcrossDegrees)));
		Json->WriteValue(TEXT("axes"), TEXT("X into the picture, Y right, Z up"));
		Json->WriteObjectEnd();
	}
	Json->WriteArrayEnd();
	Json->WriteValue(TEXT("lidar_labels"), TArray<FString>{ TEXT("ground"), TEXT("machine") });
	Json->WriteValue(TEXT("camera_labels"), TArray<FString>{ TEXT("other"), TEXT("dirt"), TEXT("machine"), TEXT("truck") });
	Json->WriteValue(TEXT("map_sources"), TArray<FString>{ TEXT("never seen"), TEXT("lidar"), TEXT("bucket") });
	Json->WriteObjectEnd();
	Json->Close();
	FFileHelper::SaveStringToFile(Text, *(Folder / TEXT("run.json")));
	States = TEXT("time_s");
	for (const TCHAR* Which : { TEXT("measured"), TEXT("true") })
	{
		for (const TCHAR* What : { TEXT("x_m"), TEXT("y_m"), TEXT("z_m"), TEXT("qx"), TEXT("qy"), TEXT("qz"), TEXT("qw"), TEXT("swing_deg"), TEXT("boom_cm"), TEXT("stick_cm"), TEXT("bucket_cm"), TEXT("boom_deg") })
		{
			States += FString::Printf(TEXT(",%s_%s"), Which, What);
		}
	}
	States += TEXT(",lever_boom_up,lever_stick_out,lever_bucket_curl,lever_swing_right,lever_left_track,lever_right_track,payload_kg\n");
	Index = TEXT("time_s,kind,sensor,file\n");
	NextScan[0] = NextScan[1] = NextPicture = NextMap = 0.0;
	NextFlush = 5.0;
	bRecording = true;
	UE_LOG(LogTemp, Display, TEXT("RECORD started: %s"), *Folder);
}

void FSensorRecorder::Update(double Dt, const AExcavator& Machine, const AGradeJob& Job, TConstArrayView<UCabLidar*> Lidars, TConstArrayView<UCabCamera*> Cameras, const FLidarMap& Map)
{
	if (bDone || Lidars.IsEmpty())
	{
		return;
	}
	if (Job.GetStage() == EJobStage::Done)
	{
		Stop();
		return;
	}
	if (!bRecording)
	{
		if (Map.SeenAt.IsEmpty() || Job.GetGround().Size != Map.Ground.Size)
		{
			return;
		}
		Begin(Machine, Job, Lidars, Cameras);
		if (!bRecording)
		{
			return;
		}
	}
	// The lidars tick after the machine, so their clock still shows the last frame.
	Time = Lidars[0]->GetTime() + Dt;
	const FTransform Pit = Job.GetPit()->Soil->GetComponentTransform();
	const FExcavatorLevers& L = Machine.GetLevers();
	States += FString::Printf(TEXT("%.4f"), Time) + PoseText(Machine.GetMeasuredPose(), Pit) + PoseText(Machine.GetPose(), Pit)
		+ FString::Printf(TEXT(",%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.0f\n"), L.BoomUp, L.StickOut, L.BucketCurl, L.SwingRight, L.LeftTrack, L.RightTrack, FMath::Max(0.0, Machine.GetPayloadKg()));
	const int32 Tenths = FMath::RoundToInt32(10.0 * Time);
	// Leave some out rather than fill the memory if the disk is slow.
	constexpr int32 MostWaiting = 60;
	const bool bBusy = *Writing > MostWaiting;
	for (int32 I = 0; I < Lidars.Num() && I < 2; ++I)
	{
		const UCabLidar& Lidar = *Lidars[I];
		if (Lidar.GetScanNumber() == LastScan[I] || Lidar.GetScanTime() < NextScan[I])
		{
			continue;
		}
		LastScan[I] = Lidar.GetScanNumber();
		NextScan[I] = Lidar.GetScanTime() + 1.0 / ScansPerSecond - 0.02;
		if (bBusy)
		{
			++Skipped;
			continue;
		}
		// Four numbers a point: where it is by the machine's sensors, and what it hit. Steps of 2 mm reach 65 m in 16 bits.
		const auto Steps = [](float Meters) { return int16(FMath::Clamp(FMath::RoundToInt32(Meters / LidarStepM), -32767, 32767)); };
		TArray<int16> Points;
		Points.Reserve(4 * Lidar.GetPoints().Num());
		for (const FLidarPoint& P : Lidar.GetPoints())
		{
			Points.Append({ Steps(P.At.X), Steps(P.At.Y), Steps(P.At.Z), int16(P.Hit) });
		}
		Save(FString::Printf(TEXT("lidar%d_%06d.npy"), I, Tenths), MakeNpy("<i2", { Lidar.GetPoints().Num(), 4 }, Points.GetData(), Points.Num() * sizeof(int16)), Lidar.GetScanTime(), TEXT("lidar"), I);
	}
	if (Time >= NextMap)
	{
		NextMap = Time + 1.0;
		const FSoilHeightfield& True = Job.GetGround();
		const TArray<int32> Shape = { True.Size.Y, True.Size.X };
		Save(FString::Printf(TEXT("true_map_%06d.npy"), Tenths), MakeNpy("<f4", Shape, True.HeightsM.GetData(), True.HeightsM.Num() * sizeof(float)), Time, TEXT("true_map"), 0);
		Save(FString::Printf(TEXT("sensed_map_%06d.npy"), Tenths), MakeNpy("<f4", Shape, Map.Ground.HeightsM.GetData(), Map.Ground.HeightsM.Num() * sizeof(float)), Time, TEXT("sensed_map"), 0);
		Save(FString::Printf(TEXT("map_source_%06d.npy"), Tenths), MakeNpy("|u1", Shape, Map.Source.GetData(), Map.Source.Num()), Time, TEXT("map_source"), 0);
	}
	for (int32 I = 0; I < Cameras.Num(); ++I)
	{
		FCameraShot Shot;
		if (Cameras[I]->Collect(Shot))
		{
			const int32 At = FMath::RoundToInt32(10.0 * Shot.Time);
			const FString Picture = FString::Printf(TEXT("camera%d_%06d.jpg"), I, At);
			const FString Far = FString::Printf(TEXT("depth%d_%06d.png"), I, At), Label = FString::Printf(TEXT("label%d_%06d.png"), I, At);
			Index += FString::Printf(TEXT("%.4f,camera,%d,%s\n%.4f,depth_cm,%d,%s\n%.4f,label,%d,%s\n"), Shot.Time, I, *Picture, Shot.Time, I, *Far, Shot.Time, I, *Label);
			++*Writing;
			Async(EAsyncExecution::ThreadPool, [Color = Folder / Picture, Far = Folder / Far, Label = Folder / Label, Shot = MoveTemp(Shot), Writing = Writing, Failed = Failed]() mutable
			{
				for (FColor& C : Shot.Color) { C.A = 255; }
				// Whole centimeters in 16 bits.
				TArray<uint16> Cm;
				Cm.Reserve(Shot.Depth.Num());
				for (const float D : Shot.Depth) { Cm.Add(uint16(FMath::Clamp(D, 0.f, 65535.f))); }
				const auto Write = [&](const FImageView& View, const TCHAR* Type, const FString& Path)
				{
					TArray64<uint8> Bytes;
					if (!FImageUtils::CompressImage(Bytes, Type, View, 90) || !FFileHelper::SaveArrayToFile(Bytes, *Path))
					{
						++*Failed;
					}
				};
				Write(FImageView(Shot.Color.GetData(), Shot.Width, Shot.Height, EGammaSpace::sRGB), TEXT("jpg"), Color);
				Write(FImageView(Cm.GetData(), Shot.Width, Shot.Height, 1, ERawImageFormat::G16, EGammaSpace::Linear), TEXT("png"), Far);
				Write(FImageView(Shot.Label.GetData(), Shot.Width, Shot.Height, 1, ERawImageFormat::G8, EGammaSpace::Linear), TEXT("png"), Label);
				--*Writing;
			});
		}
	}
	if (Time >= NextPicture && !Cameras.IsEmpty())
	{
		NextPicture = Time + 1.0 / PicturesPerSecond;
		for (UCabCamera* Camera : Cameras)
		{
			if (bBusy || !Camera->Shoot(Time))
			{
				++Skipped;
			}
		}
	}
	if (Time >= NextFlush)
	{
		NextFlush = Time + 5.0;
		if (!HasRoom())
		{
			UE_LOG(LogTemp, Warning, TEXT("RECORD stops: less than 5 GB free."));
			Stop();
		}
	}
}

void FSensorRecorder::Stop()
{
	if (!bRecording)
	{
		return;
	}
	bRecording = false;
	bDone = true;
	while (*Writing > 0)
	{
		FPlatformProcess::Sleep(0.005f);
	}
	const bool bStates = FFileHelper::SaveStringToFile(States, *(Folder / TEXT("state.csv")));
	const bool bIndex = FFileHelper::SaveStringToFile(Index, *(Folder / TEXT("index.csv")));
	UE_LOG(LogTemp, Display, TEXT("RECORD done: %s, %d files failed, %d scans or pictures left out"), *Folder, int32(*Failed) + !bStates + !bIndex, Skipped);
	States.Reset();
	Index.Reset();
}
