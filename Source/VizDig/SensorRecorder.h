#pragma once

#include "CoreMinimal.h"

class AExcavator;
class AGradeJob;
class UCabCamera;
class UCabLidar;
struct FLidarMap;

/**
 * Saves what the machine's sensors give during a job, with the truth beside it, so other software can train or be tested on it.
 * Off unless VizDig.Record is 1 when play starts. One folder per run in Saved/Recordings. Tools/read_recording.py opens them.
 */
class VIZDIG_API FSensorRecorder
{
public:
	~FSensorRecorder();

	static bool IsAsked();
	/** Lidar scans and pictures saved per second. */
	static constexpr double ScansPerSecond = 2.0;
	/** Lidar points are saved in whole steps this long. */
	static constexpr double LidarStepM = 0.002;
	static constexpr double PicturesPerSecond = 1.0;

	/** Call every frame. Starts with the job's first dig and stops when the job ends. */
	void Update(double Dt, const AExcavator& Machine, const AGradeJob& Job, TConstArrayView<UCabLidar*> Lidars, TConstArrayView<UCabCamera*> Cameras, const FLidarMap& Map);
	/** Writes out what is left. */
	void Stop();

	/** The bytes of a NumPy file. Type is NumPy's name for it, such as "<f4". */
	static TArray64<uint8> MakeNpy(const ANSICHAR* Type, TConstArrayView<int32> Shape, const void* Data, int64 Bytes);

private:
	void Begin(const AExcavator& Machine, const AGradeJob& Job, TConstArrayView<UCabLidar*> Lidars, TConstArrayView<UCabCamera*> Cameras);
	/** Hands the bytes to another thread to write, and lists the file in the index. */
	void Save(const FString& Name, TArray64<uint8>&& Bytes, double Time, const TCHAR* Kind, int32 Sensor);
	bool HasRoom();

	FString Folder;
	FString States;
	FString Index;
	double Time = 0.0;
	double NextScan[2] = {};
	uint32 LastScan[2] = {};
	double NextPicture = 0.0;
	double NextMap = 0.0;
	double NextFlush = 0.0;
	/** Files still being written, shared with the threads that write them. */
	TSharedRef<TAtomic<int32>, ESPMode::ThreadSafe> Writing = MakeShared<TAtomic<int32>, ESPMode::ThreadSafe>(0);
	TSharedRef<TAtomic<int32>, ESPMode::ThreadSafe> Failed = MakeShared<TAtomic<int32>, ESPMode::ThreadSafe>(0);
	int32 Skipped = 0;
	bool bRecording = false;
	bool bDone = false;
};
