#include "LoadingScreen.h"
#include "Modules/ModuleManager.h"

class FVizDigModule : public FDefaultGameModuleImpl
{
public:
	virtual void StartupModule() override
	{
		ULoadingScreen::CoverLevelLoads();
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE(FVizDigModule, VizDig, "VizDig");
