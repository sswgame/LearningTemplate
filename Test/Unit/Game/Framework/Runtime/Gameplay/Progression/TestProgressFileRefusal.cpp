// ProgressFileRefusalTest — 읽지 못한 진행 파일은 그 실행의 저장이 덮지 않는다(nogpu, 임시 폴더의 파일 저장소).
#include "pch.h"

#include "Core/Path/AbsolutePath.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"

SW_TEST_FILE_BEGIN( TestProgressFileRefusal )

using namespace sw;

namespace
{
    constexpr const utf8* kProgressFileField = "_progressFile"; ///< `GameModeComponent` 의 씬 칸 이름

    /** @brief 폴더 하나의 파일 저장소에 플랫폼을 세운 통계 서브시스템을 만듭니다. 다시 만들면 같은 폴더를 읽는 다시 켠 실행이다. */
    struct RefusalFixture
    {
        test::LocalStoreSealParts _seal;
        AbsolutePath              _root{ test::makeScratchPath( "progress_refusal" ) };
        GameSettings              _settings; ///< 통계 카탈로그를 적지 않았다 — 진행 파일만 오간다

        unique_ptr<PlayerStatsSubsystem> makeStats()
        {
            unique_ptr<ILocalStore> store = make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( _root ), _seal.makeSealContext() );
            return make_unique<PlayerStatsSubsystem>( _settings, make_unique<LocalPlatformServices>( std::move( store ) ) );
        }
    };
} // namespace

/**
 * @brief [ProgressFileRefusalTest] 읽기를 거절한 진행 파일은 그 실행의 `writeProgress` 가 덮지 않고, 일부러 버린 뒤에만 덮는다
 * @details 결함: 거절 뒤 지금 값으로 이어 간 판(MonsterHunt · JRPG · BeastHunt · BossRaid · MechArena)이 다음 저장에서 그 파일을 빈 진행으로 덮었다.
 *          "읽었나" 깃발을 키트마다 들던 것을 서브시스템 한 곳이 기억한다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, RefusedFileIsNotOverwrittenUntilDiscarded )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, kProgressFileField, string( "refusal.progress" ) );

    RefusalFixture     fixture;
    RunAccountProgress unreadable;
    unreadable._gold     = 7;
    unreadable._runCount = -1; // 읽기 검사가 거절하는 값이다(쓰기는 값을 믿는다) — 다른 빌드가 남긴 읽지 못하는 파일의 자리
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->writeProgress( *pGame, unreadable ) );
    } // 소멸이 남은 쓰기를 마친다

    RunAccountProgress current;
    current._gold = 1;
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     read;
        SW_EXPECT_FALSE( stats->readProgress( *pGame, read ) );
        SW_EXPECT_EQUAL( 0, read._gold );
        SW_EXPECT_FALSE( stats->writeProgress( *pGame, current ) ); // 거절한 파일은 덮지 않는다
    }
    {
        // 파일은 그대로다 — 다시 켠 실행도 같은 파일을 거절한다. 일부러 버리면 덮는다.
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     read;
        SW_EXPECT_FALSE( stats->readProgress( *pGame, read ) );
        stats->discardRefusedProgress( *pGame );
        SW_REQUIRE_TRUE( stats->writeProgress( *pGame, current ) );
    }
    const unique_ptr<PlayerStatsSubsystem> restarted = fixture.makeStats();
    RunAccountProgress                     read;
    SW_REQUIRE_TRUE( restarted->readProgress( *pGame, read ) );
    SW_EXPECT_EQUAL( 1, read._gold );
    SW_EXPECT_TRUE( restarted->writeProgress( *pGame, current ) ); // 읽힌 파일은 그대로 쓴다
}

SW_TEST_FILE_END()
