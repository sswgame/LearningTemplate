// ProgressFileRefusalTest — 거절한 진행 파일(틀린 상태 · 플랫폼이 읽지 못한 봉투 · 키트 카탈로그와 맞지 않는 값)과 읽지 못한 통계 파일은 그 실행의 저장이 덮지 않고, 버린 뒤에만 덮는다(nogpu, 임시 폴더의 파일 저장소).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/ProgressFileFixture.h"

SW_TEST_FILE_BEGIN( TestProgressFileRefusal )

using namespace sw;

namespace
{
    constexpr const utf8* kProgressFileField = "_progressFile"; ///< `GameModeComponent` 의 씬 칸 이름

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

    test::ProgressFileFixture fixture{ "progress_refusal" };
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

/**
 * @brief [ProgressFileRefusalTest] 플랫폼이 읽지 못한 진행 파일(봉투가 깨짐)은 없는 파일과 달리 읽기가 false 이고, 그 실행의 `writeProgress` 가 덮지 않는다
 * @details 결함: `readCloudFile` 이 없음과 읽기 실패를 같은 false 로 돌려 `readStateFile` 이 둘 다 "없음 → true" 로 보았고, 다음 저장이 그 파일을 덮었다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, FileThePlatformCannotReadIsNotOverwritten )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, kProgressFileField, string( "unreadable.progress" ) );

    test::ProgressFileFixture fixture{ "progress_unreadable" };
    RunAccountProgress        saved;
    saved._gold = 7;
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     fresh;
        SW_EXPECT_TRUE( stats->readProgress( *pGame, fresh ) ); // 없는 파일은 true 이고 쓸 수 있다
        SW_REQUIRE_TRUE( stats->writeProgress( *pGame, saved ) );
    } // 소멸이 남은 쓰기를 마친다

    // 한 번만 쓴 슬롯이라 직전 세대가 없다 — 지금 봉투를 깨면 저장소는 Corrupt 로 답한다.
    string slot( LocalPlatformServices::kCloudSlotPrefix );
    slot.append( "unreadable.progress" );
    const AbsolutePath  slotPath = FileLocalStoreBackend{ fixture._root }.makeSlotPath( slot );
    const vector<uint8> garbage{ 0xDE, 0xAD, 0xBE, 0xEF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotPath, garbage.data(), garbage.size() ).has_value() );

    SW_EXPECT_LOG( "LocalPlatformServices.CloudFileUnreadable" );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     current;
        current._gold = 1;
        SW_EXPECT_FALSE( stats->readProgress( *pGame, current ) );
        SW_EXPECT_EQUAL( 1, current._gold );
        SW_EXPECT_FALSE( stats->writeProgress( *pGame, current ) );
    } // 덮었다면 소멸이 그 쓰기를 마쳤다
    vector<uint8> kept;
    SW_REQUIRE_TRUE( FileUtil::readFile( slotPath, kept ).has_value() );
    SW_EXPECT_TRUE( kept == garbage );
}

/**
 * @brief [ProgressFileRefusalTest] 바이트는 읽히지만 강화 카탈로그와 맞지 않는 진행 파일은 `RunAccountProgress::load` 가 거절하고, 깃발 없이 부른 `save` 가 덮지 않는다
 * @details 결함 자리: 이 거절(`isAllowed`)은 `readProgress` 가 true 를 돌려준 뒤라 서브시스템이 몰랐고, 디렉터 셋(Survivors · ActionPlatformer · ExtractionRaid)이
 *          "읽었나" 깃발을 손으로 들어 저장을 건너뛰었다. `load` 가 `refuseProgress` 로 알려 서브시스템 한 곳이 막는다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, FileTheCatalogRefusesIsNotOverwritten )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, kProgressFileField, string( "catalog_refusal.progress" ) );
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog><Upgrade id="lamp" type="Permanent" maxRank="3" price="1"><Stats maxHP="30"/></Upgrade></RunUpgradeCatalog>)", "ProgressFileRefusalTest" ) );

    test::ProgressFileFixture fixture{ "progress_catalog_refusal" };
    RunAccountProgress        refused;
    refused._gold = 7;
    refused._permanent._listRank.push_back( SkillRank{ hashed_string( "ghost" ), 1 } ); // 상태 검사는 통과하고 카탈로그에는 없는 강화다
    SW_REQUIRE_FALSE( refused.isAllowed( catalog ) );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->writeProgress( *pGame, refused ) );
    } // 소멸이 남은 쓰기를 마친다

    SW_EXPECT_LOG( "RunAccountProgress.Refused" );
    SW_EXPECT_LOG( "RunAccountProgress.NotSaved" );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SubsystemCollection                    scope;
        SW_REQUIRE_TRUE( scope.registerBorrowed<PlayerStatsSubsystem>( stats.get() ) );
        const game::ScopedGameScope scopedScope( scope );
        RunAccountProgress          current;
        current._gold = 1;
        current.load( catalog, *pGame );
        SW_EXPECT_EQUAL( 1, current._gold ); // 거절한 파일의 값은 얹지 않는다
        current.save( *pGame );              // 디렉터는 깃발 없이 이렇게 부른다 — 서브시스템이 막는다
    } // 덮었다면 소멸이 그 쓰기를 마쳤다
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     kept;
        SW_REQUIRE_TRUE( stats->readProgress( *pGame, kept ) );
        SW_EXPECT_EQUAL( 7, kept._gold );
        // 키트가 알린 거절도 일부러 버린 뒤에는 덮는다(진행 초기화 명령의 길)
        stats->refuseProgress( *pGame );
        RunAccountProgress emptied;
        SW_EXPECT_FALSE( stats->writeProgress( *pGame, emptied ) );
        stats->discardRefusedProgress( *pGame );
        SW_REQUIRE_TRUE( stats->writeProgress( *pGame, emptied ) );
    }
    const unique_ptr<PlayerStatsSubsystem> restarted = fixture.makeStats();
    RunAccountProgress                     read;
    read._gold = 9;
    SW_REQUIRE_TRUE( restarted->readProgress( *pGame, read ) );
    SW_EXPECT_EQUAL( 0, read._gold );
}

/**
 * @brief [ProgressFileRefusalTest] 읽지 못한 통계 파일은 그 실행의 `save` 가 덮지 않고, `discardRefusedStats` 뒤에만 지금 값으로 덮는다
 * @details 결함 자리: 버리는 입구가 없어 깨진 `stats.bin` 은 손으로 지우기 전까지 실행마다 경고하고 통계가 저장되지 않았다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, UnreadableStatsFileIsOverwrittenOnlyAfterDiscard )
{
    const hashed_string       bestWave{ "best_wave" }; // 최대 통계 — 이 값들로는 업적이 풀리지 않아 저장은 종료 때 한 번뿐이다
    test::ProgressFileFixture fixture{ "progress_stats_discard" };
    string                    hubSettingsPath;
    SW_REQUIRE_TRUE( GamePackDataUtil::tryMakeTypePath( "game", "gamesettings", hubSettingsPath ) );
    SW_REQUIRE_TRUE( fixture._settings.loadFromAsset( AssetID{ hubSettingsPath } ) ); // 통계 카탈로그를 적은 설정(Hub)이라 통계 · 업적이 선다
    SW_REQUIRE_TRUE( fixture._settings._statCatalog.isSet() );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->initializeSubsystem() == SubsystemInitResult::Succeeded );
        SW_REQUIRE_TRUE( stats->isActive() );
        SW_REQUIRE_TRUE( stats->requireStats().submit( bestWave, 1.0 ) );
    } // 소멸이 통계 · 업적 파일을 한 번 쓴다

    // 한 번만 쓴 슬롯이라 직전 세대가 없다 — 지금 봉투를 깨면 저장소는 Corrupt 로 답한다.
    string slot( LocalPlatformServices::kCloudSlotPrefix );
    slot.append( PlayerStatsSubsystem::kStatsCloudFile );
    const AbsolutePath  slotPath = FileLocalStoreBackend{ fixture._root }.makeSlotPath( slot );
    const vector<uint8> garbage{ 0xDE, 0xAD, 0xBE, 0xEF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotPath, garbage.data(), garbage.size() ).has_value() );

    SW_EXPECT_LOG( "LocalPlatformServices.CloudFileUnreadable" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.StatsUnreadable" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.NotSaved" );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->initializeSubsystem() == SubsystemInitResult::Succeeded );
        SW_EXPECT_NEAR( 0.0, stats->requireStats().getValue( bestWave ), 1e-9 );
        SW_EXPECT_FALSE( stats->save() ); // 읽지 못한 파일은 덮지 않는다
    } // 덮었다면 소멸이 그 쓰기를 마쳤다
    vector<uint8> kept;
    SW_REQUIRE_TRUE( FileUtil::readFile( slotPath, kept ).has_value() );
    SW_EXPECT_TRUE( kept == garbage );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->initializeSubsystem() == SubsystemInitResult::Succeeded );
        SW_REQUIRE_TRUE( stats->requireStats().submit( bestWave, 2.0 ) );
        stats->discardRefusedStats();
        SW_REQUIRE_TRUE( stats->save() );
    }
    const unique_ptr<PlayerStatsSubsystem> restarted = fixture.makeStats();
    SW_REQUIRE_TRUE( restarted->initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_EXPECT_NEAR( 2.0, restarted->requireStats().getValue( bestWave ), 1e-9 );
}

SW_TEST_FILE_END()
