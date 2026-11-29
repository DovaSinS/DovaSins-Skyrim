// DovahKin: the game module. File readers, converter and gameplay go here, one step at a time.
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogDovahKin, Log, All);

class FDovahKinModule : public FDefaultGameModuleImpl
{
	virtual void StartupModule() override
	{
		UE_LOG(LogDovahKin, Display, TEXT("DovahKin v6 module loaded"));
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE(FDovahKinModule, DovahKin, "DovahKin");
