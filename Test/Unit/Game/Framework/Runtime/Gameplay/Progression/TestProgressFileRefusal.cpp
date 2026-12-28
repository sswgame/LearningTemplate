// ProgressFileRefusalTest — 거절한 진행 파일(틀린 상태 · 플랫폼이 읽지 못한 봉투 · 키트 카탈로그와 맞지 않는 값)과 읽지 못한 통계 파일은 그 실행의 저장이 덮지 않고, 일부러 비울 때만 덮는다(nogpu, 임시 폴더의 파일 저장소).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/ProgressFileFixture.h"

SW_TEST_FILE_BEGIN( TestProgressFileRefusal )

using namespace sw;

/**
 * @brief [ProgressFileRefusalTest] 읽기를 거절한 진행 파일은 그 실행의 `saveProgress` 가 덮지 않고, 초기화 입구(`resetProgress`)는 덮어 다시 켠 실행이 새 값을 읽는다
 * @details 결함: 거절 뒤 지금 값으로 이어 간 판(MonsterHunt · JRPG · BeastHunt · BossRaid · MechArena)이 다음 저장에서 그 파일을 빈 진행으로 덮었고, 거절 풀기를 빠뜨린 초기화 명령은 그 파일을 지우지 못했다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, RefusedFileIsNotOverwrittenUntilReset )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, test::ProgressFileFixture::kField, string( "refusal.progress" ) );

    test::ProgressFileFixture fixture{ "progress_refusal" };
    RunAccountProgress        unreadable;
    unreadable._gold     = 7;
    unreadable._runCount = -1; // 읽기 검사가 거절하는 값이다(쓰기는 값을 믿는다) — 다른 빌드가 남긴 읽지 못하는 파일의 자리
    {
        const test::ProgressFileRun run{ fixture };
        PlayerStatsSubsystem::saveProgress( *pGame, unreadable );
    }

    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressRefused" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressNotSaved" );
    RunAccountProgress current;
    current._gold = 1;
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          read;
        SW_EXPECT_TRUE( PlayerStatsSubsystem::openProgress( *pGame, read ) ); // 거절해도 판은 연다
        SW_EXPECT_EQUAL( 0, read._gold );
        PlayerStatsSubsystem::saveProgress( *pGame, current ); // 거절한 파일은 덮지 않는다
    }
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          read;
        SW_EXPECT_TRUE( PlayerStatsSubsystem::openProgress( *pGame, read ) );
        SW_EXPECT_EQUAL( 0, read._gold ); // 파일은 그대로다(덮었다면 1 이 읽힌다)
        PlayerStatsSubsystem::resetProgress( *pGame, current );
    }
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          read;
        SW_REQUIRE_TRUE( PlayerStatsSubsystem::openProgress( *pGame, read ) );
        SW_EXPECT_EQUAL( 1, read._gold );
        current._gold = 2;
        PlayerStatsSubsystem::saveProgress( *pGame, current ); // 비운 뒤에는 그대로 쓴다
    }
    const test::ProgressFileRun run{ fixture };
    RunAccountProgress          read;
    SW_REQUIRE_TRUE( PlayerStatsSubsystem::openProgress( *pGame, read ) );
    SW_EXPECT_EQUAL( 2, read._gold );
}

/**
 * @brief [ProgressFileRefusalTest] 플랫폼이 읽지 못한 진행 파일(봉투가 깨짐)은 없는 파일과 달리 거절되고, 그 실행의 `saveProgress` 가 덮지 않는다
 * @details 결함: `readCloudFile` 이 없음과 읽기 실패를 같은 false 로 돌려 `readStateFile` 이 둘 다 "없음 → true" 로 보았고, 다음 저장이 그 파일을 덮었다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, FileThePlatformCannotReadIsNotOverwritten )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, test::ProgressFileFixture::kField, string( "unreadable.progress" ) );

    test::ProgressFileFixture fixture{ "progress_unreadable" };
    RunAccountProgress        saved;
    saved._gold = 7;
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          fresh;
        SW_EXPECT_TRUE( PlayerStatsSubsystem::openProgress( *pGame, fresh ) ); // 없는 파일은 거절이 아니라 쓸 수 있다
        PlayerStatsSubsystem::saveProgress( *pGame, saved );
    }

    // 한 번만 쓴 슬롯이라 직전 세대가 없다 — 지금 봉투를 깨면 저장소는 Corrupt 로 답한다.
    string slot( LocalPlatformServices::kCloudSlotPrefix );
    slot.append( "unreadable.progress" );
    const AbsolutePath  slotPath = FileLocalStoreBackend{ fixture._root }.makeSlotPath( slot );
    const vector<uint8> garbage{ 0xDE, 0xAD, 0xBE, 0xEF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotPath, garbage.data(), garbage.size() ).has_value() );

    SW_EXPECT_LOG( "LocalPlatformServices.CloudFileUnreadable" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressRefused" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressNotSaved" );
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          current;
        current._gold = 1;
        SW_EXPECT_TRUE( PlayerStatsSubsystem::openProgress( *pGame, current ) );
        SW_EXPECT_EQUAL( 1, current._gold );
        PlayerStatsSubsystem::saveProgress( *pGame, current );
    } // 덮었다면 소멸이 그 쓰기를 마쳤다
    vector<uint8> kept;
    SW_REQUIRE_TRUE( FileUtil::readFile( slotPath, kept ).has_value() );
    SW_EXPECT_TRUE( kept == garbage );
}

/**
 * @brief [ProgressFileRefusalTest] 바이트는 읽히지만 강화 카탈로그와 맞지 않는 진행 파일은 `RunAccountProgress::open` 이 거절해 `saveProgress` 가 덮지 않고, 초기화 입구는 덮는다
 * @details 결함 자리: 이 거절(`isAllowed`)은 바이트가 읽힌 뒤라 서브시스템이 몰랐고, 디렉터 셋(Survivors · ActionPlatformer · ExtractionRaid)이
 *          "읽었나" 깃발을 손으로 들어 저장을 건너뛰었다. `open` 이 `refuseProgress` 로 알려 서브시스템 한 곳이 막는다.
 */
SW_TEST_CASE( ProgressFileRefusalTest, FileTheCatalogRefusesIsNotOverwritten )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGame = manager.createGameObject( hashed_string( "Game" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    test::ReflectedFieldRead::write( *pGame, test::ProgressFileFixture::kField, string( "catalog_refusal.progress" ) );
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog><Upgrade id="lamp" type="Permanent" maxRank="3" price="1"><Stats maxHP="30"/></Upgrade></RunUpgradeCatalog>)", "ProgressFileRefusalTest" ) );

    test::ProgressFileFixture fixture{ "progress_catalog_refusal" };
    RunAccountProgress        refused;
    refused._gold = 7;
    refused._permanent._ranks.push_back( SkillRank{ hashed_string( "ghost" ), 1 } ); // 상태 검사는 통과하고 카탈로그에는 없는 강화다
    SW_REQUIRE_FALSE( refused.isAllowed( catalog ) );
    {
        const test::ProgressFileRun run{ fixture };
        PlayerStatsSubsystem::saveProgress( *pGame, refused );
    }

    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressRefused" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressNotSaved" );
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          current;
        current._gold = 1;
        SW_EXPECT_TRUE( current.open( catalog, *pGame ) );
        SW_EXPECT_EQUAL( 1, current._gold ); // 거절한 파일의 값은 얹지 않는다
        PlayerStatsSubsystem::saveProgress( *pGame, current );
    }
    {
        const test::ProgressFileRun run{ fixture };
        RunAccountProgress          kept;
        SW_REQUIRE_TRUE( PlayerStatsSubsystem::openProgress( *pGame, kept ) ); // 카탈로그를 보지 않는 읽기 — 파일은 그대로다
        SW_EXPECT_EQUAL( 7, kept._gold );
        RunAccountProgress emptied;
        SW_EXPECT_TRUE( emptied.open( catalog, *pGame ) ); // 다시 거절한다
        PlayerStatsSubsystem::resetProgress( *pGame, emptied );
    }
    const test::ProgressFileRun run{ fixture };
    RunAccountProgress          read;
    read._gold = 9;
    SW_REQUIRE_TRUE( read.open( catalog, *pGame ) );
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
    // 업적 파일을 지워 둔다 — 통계 파일을 덮지 않는 실행도 업적 파일은 쓴다.
    string achievementsSlot( LocalPlatformServices::kCloudSlotPrefix );
    achievementsSlot.append( PlayerStatsSubsystem::kAchievementsCloudFile );
    const AbsolutePath achievementsPath = FileLocalStoreBackend{ fixture._root }.makeSlotPath( achievementsSlot );
    SW_REQUIRE_TRUE( FileUtil::removeFile( achievementsPath ).has_value() );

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
    SW_EXPECT_TRUE( FileUtil::readFile( achievementsPath, kept ).has_value() );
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
