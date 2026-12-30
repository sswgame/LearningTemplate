// LoadingScreenSubscriptionTest — UI 가 없는 호스트의 로딩 화면 컨트롤러와, 내려간 뒤 남는 구독 수(DevTools 의 `EngineStateCounts` 로 센다).
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Tools/Diagnostics/Interface/EngineStateCounts.h"

#include "Game/Framework/Client/Flow/LoadingScreenSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestLoadingScreenSubscriptions )

using namespace sw;

/** @brief [LoadingScreenSubscriptionTest] 저장 · 불러오기 실패 이벤트는 UI 가 없는 호스트(전용 서버 · 헤드리스)에서 아무 화면도 열지 않고, 컨트롤러가 내려간 뒤에는 받지 않는다 */
SW_TEST_CASE( LoadingScreenSubscriptionTest, FailedSaveWithoutUISystem )
{
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope  scopedScope( scope );
    LoadingScreenSubsystem controller;
    SW_REQUIRE_TRUE( controller.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const size_t       subscriberCount = EngineStateCounts::countSubscribers( dispatcher );
    SaveGameSavedEvent saved;
    saved._bSuccess = false;
    GameEventUtil::send( saved );
    SaveGameLoadedEvent loaded;
    loaded._bSuccess = false;
    GameEventUtil::send( loaded );
    SW_EXPECT_FALSE( controller.isShowingSaveFailure() );
    controller.shutdownSubsystem();
    SW_EXPECT_EQUAL( subscriberCount - 3u, EngineStateCounts::countSubscribers( dispatcher ) ); // 씬 로드 · 저장 · 불러오기
}

SW_TEST_FILE_END()
