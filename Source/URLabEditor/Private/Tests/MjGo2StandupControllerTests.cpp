#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "MuJoCo/Components/Controllers/MjGo2StandupController.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjGo2StandupControllerGenesisDefaults,
	"URLab.MuJoCo.Controllers.Go2Standup.GenesisDefaults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMjGo2StandupControllerGenesisDefaults::RunTest(const FString& Parameters)
{
	UMjGo2StandupController* Controller = NewObject<UMjGo2StandupController>();
	TestNotNull(TEXT("Controller"), Controller);

	TestEqual(TEXT("StandHip"), Controller->StandHip, 0.0f);
	TestEqual(TEXT("StandThigh front"), Controller->StandThigh, 0.8f);
	TestEqual(TEXT("StandRearThigh"), Controller->StandRearThigh, 1.0f);
	TestEqual(TEXT("StandCalf"), Controller->StandCalf, -1.5f);
	TestEqual(TEXT("LowKv"), Controller->LowKv, 1.0f);
	TestEqual(TEXT("FinalKp"), Controller->FinalKp, 60.0f);
	TestEqual(TEXT("FinalKv"), Controller->FinalKv, 2.0f);

	return true;
}

#endif
