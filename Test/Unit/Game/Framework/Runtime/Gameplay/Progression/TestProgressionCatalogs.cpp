// ProgressionCatalogsTest — 통계 · 경험치 곡선 · 날씨 표의 칸 읽기(스키마: StatDef · ExperienceCurveParams · ExperienceLevelParams · WeatherDef), 평판 변화량의 범위, 판마다 다른 진행 파일 이름과 파일 왕복, 상태 머리가 다른 진행 파일의 거절.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Gameplay/Progression/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"

SW_TEST_FILE_BEGIN( TestProgressionCatalogs )

using namespace sw;

namespace
{
    /** @brief 폴더 하나의 파일 저장소에 플랫폼을 세운 통계 서브시스템을 만듭니다(게임 인스턴스가 넣는 것과 같은 바닥 · 같은 입구). 다시 만들면 같은 폴더를 읽는 다시 켠 실행이다. */
    struct ProgressFileFixture
    {
        test::LocalStoreSealParts _seal;
        AbsolutePath              _root{ test::makeScratchPath( "progress_file" ) };
        GameSettings              _settings; ///< 통계 카탈로그를 적지 않았다 — 통계 · 업적은 서지 않고 진행 파일만 오간다

        unique_ptr<PlayerStatsSubsystem> makeStats()
        {
            unique_ptr<ILocalStore>          store = make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( _root ), _seal.makeSealContext() );
            unique_ptr<PlayerStatsSubsystem> stats = make_unique<PlayerStatsSubsystem>( _settings );
            stats->setPlatform( make_unique<LocalPlatformServices>( std::move( store ) ) );
            return stats;
        }
    };

    /** @brief `RunAccountProgress` 와 상태 머리의 표가 다른 진행 상태입니다(같은 이름의 파일을 다른 형식이 썼을 때의 바이트). */
    struct ForeignProgress
    {
        int32 _value{ 0 };

        static constexpr StateFormatDesc kStateFormat{ "TFPG" };

        SW_DECLARE_STATE_IO()
        {
            io.header( kStateFormat );
            io.value( _value );
            io.end();
        }
    };
} // namespace

/** @brief [ProgressionCatalogsTest] 통계 — 종류는 열거자 이름, 이름을 적지 않으면 id, 상한은 `max` */
SW_TEST_CASE( ProgressionCatalogsTest, StatReadsKindNameAndMax )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter" max="9999"/><Stat id="best" name="Best Score" kind="Max"/></StatCatalog>)", "stats" ) );
    const StatDef* pKills = catalog.findStat( hashed_string( "kills" ) );
    SW_REQUIRE_NOT_NULL( pKills );
    SW_EXPECT_TRUE( pKills->_name == "kills" );
    SW_EXPECT_NEAR( 9999.0, pKills->_maxValue, 1e-9 );
    const StatDef* pBest = catalog.findStat( hashed_string( "best" ) );
    SW_REQUIRE_NOT_NULL( pBest );
    SW_EXPECT_TRUE( pBest->_kind == StatKind::Max );
    SW_EXPECT_TRUE( pBest->_name == "Best Score" );
}

/** @brief [ProgressionCatalogsTest] 통계 · 업적의 id 가 겹치면 뒤의 것이 앞의 것을 덮지 않고 파일째 거절한다(오타 하나로 정의가 말없이 바뀌었다) */
SW_TEST_CASE( ProgressionCatalogsTest, StatCatalogRefusesDuplicateIDs )
{
    StatCatalog catalog;
    {
        SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter"/><Stat id="kills" kind="Max"/></StatCatalog>)", "stats" ) );
    }
    SW_EXPECT_TRUE( catalog.getStats().empty() );
    {
        SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter"/>
            <Achievement id="first"><Condition statID="kills" threshold="1"/></Achievement><Achievement id="first"><Condition statID="kills" threshold="9"/></Achievement></StatCatalog>)",
                                                       "stats" ) );
    }
    SW_EXPECT_TRUE( catalog.getAchievements().empty() );
}

/** @brief [ProgressionCatalogsTest] 통계는 유한하지 않은 값을 거절한다(첫 NaN 이 기록을 막고 저장 파일을 읽을 수 없게 했다), 큰 기록은 정수로 바꿀 때 int64 끝에서 자른다 */
SW_TEST_CASE( ProgressionCatalogsTest, StatRefusesNonFiniteValues )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="best" kind="Max"/><Stat id="played" kind="Time"/></StatCatalog>)", "stats" ) );
    const hashed_string best( "best" );
    const hashed_string played( "played" );
    static_assert( std::is_default_constructible_v<PlayerStats> == false, "카탈로그 없는 통계는 형식으로 만들 수 없다" );
    PlayerStats stats{ catalog };
    {
        SW_EXPECT_LOG( "PlayerStats.NonFiniteValueRefused" ); // 둘 다
        SW_EXPECT_FALSE( stats.submit( best, std::nan( "" ) ) );
        SW_EXPECT_FALSE( stats.addTime( played, std::nan( "" ) ) );
    }
    SW_EXPECT_FALSE( stats.hasValue( best ) );
    SW_EXPECT_FALSE( stats.hasValue( played ) );
    SW_EXPECT_TRUE( stats.submit( best, 1.0e300 ) );
    SW_EXPECT_TRUE( stats.getCount( best ) > 0 );
    SW_EXPECT_TRUE( PlayerStats::toCount( -1.0e300 ) < 0 );
}

/** @brief [ProgressionCatalogsTest] 업적이 카탈로그에 없는 통계를 보면 추적기를 세우기 전에 거절한다(추적기는 기본 생성도 되지 않는다) */
SW_TEST_CASE( ProgressionCatalogsTest, AchievementValidateRefusesUnknownStat )
{
    static_assert( std::is_default_constructible_v<AchievementTracker> == false, "카탈로그 없는 추적기는 형식으로 만들 수 없다" );
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter"/><Achievement id="first"><Condition statID="kills" threshold="1"/></Achievement></StatCatalog>)", "stats" ) );
    SW_EXPECT_TRUE( AchievementTracker::validate( catalog ) );
    StatCatalog orphan;
    SW_REQUIRE_TRUE( orphan.loadFromDetachedText( R"(<StatCatalog><Achievement id="first"><Condition statID="missing" threshold="1"/></Achievement></StatCatalog>)", "stats" ) );
    {
        SW_EXPECT_LOG( "AchievementTracker.UnknownStat" );
        SW_EXPECT_FALSE( AchievementTracker::validate( orphan ) );
    }
    StatCatalog loop;
    SW_REQUIRE_TRUE( loop.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter"/>
        <Achievement id="a" previous="b"><Condition statID="kills" threshold="1"/></Achievement>
        <Achievement id="b" previous="a"><Condition statID="kills" threshold="2"/></Achievement></StatCatalog>)",
                                                "stats" ) );
    SW_EXPECT_LOG( "AchievementTracker.BadPrevious" );
    SW_EXPECT_FALSE( AchievementTracker::validate( loop ) );
}

/** @brief [ProgressionCatalogsTest] 업적에 조건이 없으면 읽기를 거절한다 */
SW_TEST_CASE( ProgressionCatalogsTest, AchievementWithoutConditionRefused )
{
    StatCatalog catalog;
    SW_EXPECT_LOG( "PlayerStats.AchievementNoCondition" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<StatCatalog><Achievement id="first"/></StatCatalog>)", "stats" ) );
}

/** @brief [ProgressionCatalogsTest] 경험치 곡선 — 공식의 빠진 칸은 생성자 값, 표의 xp 는 1 이상이어야 한다 */
SW_TEST_CASE( ProgressionCatalogsTest, ExperienceCurveFormulaAndTable )
{
    ExperienceCurve formula;
    SW_REQUIRE_TRUE( formula.loadFromDetachedText( R"(<ExperienceCurve maxLevel="10" base="50"/>)", "curve" ) );
    SW_EXPECT_EQUAL( 10, formula.getMaxLevel() );

    ExperienceCurve table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"(<ExperienceCurve><Level xp="100"/><Level xp="250"/></ExperienceCurve>)", "table" ) );
    SW_EXPECT_EQUAL( 3, table.getMaxLevel() );
    SW_EXPECT_EQUAL( int64( 250 ), table.getXPToNext( 2 ) );

    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    ExperienceCurve bad;
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"(<ExperienceCurve><Level xp="0"/></ExperienceCurve>)", "bad" ) );
}

/**
 * @brief [ProgressionCatalogsTest] 경험치 공식은 레벨 값이 무한이거나 누적이 int64 를 넘으면 거절하고, 끝값 경험치를 더해도 누적이 넘치지 않는다
 * @details 1e30 × L^2 는 int64 로 바꿀 수 없는 값이라 예전에는 `roundToInt` 가 정의되지 않은 값을 냈다.
 */
SW_TEST_CASE( ProgressionCatalogsTest, ExperienceCurveRefusesOverflowingFormula )
{
    ExperienceCurve curve;
    SW_EXPECT_LOG( "LevelProgress.ExperienceCurveFormulaOverflow" );
    SW_EXPECT_FALSE( curve.setFormula( ExperienceCurveParams{ 1.0e30f, 2.0f, 0.0f, 10 } ) );
    SW_EXPECT_LOG( "LevelProgress.ExperienceCurveFormulaOverflow" );
    SW_EXPECT_FALSE( curve.setFormula( ExperienceCurveParams{ 1.0e18f, 0.0f, 0.0f, 99 } ) ); // 레벨마다는 int64 에 들지만 98 번 더하면 넘친다

    SW_REQUIRE_TRUE( curve.setFormula( ExperienceCurveParams{ 100.0f, 1.0f, 0.0f, 5 } ) );
    LevelProgress progress;
    progress.setLevel( curve, 2 );
    SW_EXPECT_EQUAL( 3, progress.addXP( curve, MathUtil::kMaxInt64 ) );
    SW_EXPECT_EQUAL( 5, progress.getLevel() );
    SW_EXPECT_EQUAL( curve.computeTotalXP( 5 ), progress.getTotalXP() );
}

/** @brief [ProgressionCatalogsTest] 날씨 — 전환 시간 · 지속 시간을 읽고, 최대가 최소보다 작은 날씨가 있으면 카탈로그를 파일째 거절한다 */
SW_TEST_CASE( ProgressionCatalogsTest, WeatherReadsDurationsAndRejectsOrder )
{
    WeatherCatalog catalog;
    SW_EXPECT_LOG( "WeatherState.WeatherDurationOrder" );
    SW_EXPECT_LOG( "WeatherState.WeatherInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="5">
        <Weather id="Rain" weight="2" minDuration="60" maxDuration="120" seasons="Spring:3,Summer"/>
        <Weather id="Bad" minDuration="300" maxDuration="100"/>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_EXPECT_TRUE( catalog.find( hashed_string( "Rain" ) ) == nullptr );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="5">
        <Weather id="Rain" weight="2" minDuration="60" maxDuration="120" seasons="Spring:3,Summer"/>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_EXPECT_TRUE( catalog.getTransitionSeconds() == Duration::fromSeconds( 5 ) );
    const WeatherDef* pRain = catalog.find( hashed_string( "Rain" ) );
    SW_REQUIRE_NOT_NULL( pRain );
    SW_EXPECT_TRUE( pRain->_minDuration == Duration::fromSeconds( 60 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), pRain->_listSeasonWeight.size() );
}

/** @brief [ProgressionCatalogsTest] 평판 — 시작값은 [min, max] 안(필드 경계 PROPERTY, 벗어난 세력이 있으면 파일째 거절한다), 단계 · 연결을 읽는다 */
SW_TEST_CASE( ProgressionCatalogsTest, ReputationReadsFieldBoundsTiersAndLinks )
{
    ReputationCatalog catalog;
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Reputation.FactionInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ReputationCatalog>
        <Faction id="Town" min="-100" max="100" start="10"><Tier name="Friendly" min="50"/><Link faction="Bandits" ratio="-0.5"/></Faction>
        <Faction id="Bad" min="0" max="10" start="20"/>
    </ReputationCatalog>)",
                                                   "reputation" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ReputationCatalog>
        <Faction id="Town" min="-100" max="100" start="10"><Tier name="Friendly" min="50"/><Link faction="Bandits" ratio="-0.5"/></Faction>
    </ReputationCatalog>)",
                                                   "reputation" ) );
    const FactionDef* pTown = catalog.find( hashed_string( "Town" ) );
    SW_REQUIRE_NOT_NULL( pTown );
    SW_EXPECT_EQUAL( 10, pTown->_startValue );
    SW_REQUIRE_EQUAL( size_t( 1 ), pTown->_listTier.size() );
    SW_EXPECT_EQUAL( 50, pTown->_listTier[0]._minValue );
    SW_REQUIRE_EQUAL( size_t( 1 ), pTown->_listLink.size() );
    SW_EXPECT_NEAR( -0.5f, pTown->_listLink[0]._ratio, 1e-6f );
    SW_EXPECT_TRUE( catalog.find( hashed_string( "Bad" ) ) == nullptr );
}

/** @brief [ProgressionCatalogsTest] 평판 변화량이 int32 끝값이어도 넘치지 않고 세력 범위에서 멈추고, 큰 비율의 연결도 넘치지 않는다(미니게임 보상은 결과 값을 int32 끝값까지 넘긴다) */
SW_TEST_CASE( ProgressionCatalogsTest, ReputationExtremeDeltaClampsWithoutOverflow )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ReputationCatalog>
        <Faction id="Town" min="-100" max="100" start="10"><Link faction="Rival" ratio="1000000"/></Faction>
        <Faction id="Rival" min="-50" max="50" start="0"/>
    </ReputationCatalog>)",
                                                   "reputation" ) );
    const hashed_string town( "Town" );
    const hashed_string linked( "Rival" );
    ReputationState     state{ catalog };
    SW_EXPECT_EQUAL( 90, state.changeValue( town, MathUtil::kMaxInt32 ) );
    SW_EXPECT_EQUAL( 100, state.getValue( town ) );
    SW_EXPECT_EQUAL( 50, state.getValue( linked ) );
    SW_EXPECT_EQUAL( -200, state.changeValue( town, -MathUtil::kMaxInt32 ) );
    SW_EXPECT_EQUAL( -100, state.getValue( town ) );
    SW_EXPECT_EQUAL( -50, state.getValue( linked ) );
    state.setValue( hashed_string( "Stranger" ), MathUtil::kMaxInt32 ); // 카탈로그에 없는 id 는 0..1000
    SW_EXPECT_EQUAL( 1000, state.getValue( hashed_string( "Stranger" ) ) );
}

/** @brief [ProgressionCatalogsTest] 업적 추적기 — 조건이 모두 닿아야 풀리고, 기록 없는 최소 통계는 닿지 않은 것이며, 다음 단계는 앞 단계가 풀릴 때 이어서 풀린다 */
SW_TEST_CASE( ProgressionCatalogsTest, AchievementTrackerNeedsAllConditionsAndPreviousStage )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="kills" kind="Counter"/><Stat id="lap" kind="Min"/>
        <Achievement id="stage2" previous="stage1"><Condition statID="kills" threshold="2"/></Achievement>
        <Achievement id="stage1"><Condition statID="kills" threshold="2"/><Condition statID="lap" threshold="60"/></Achievement></StatCatalog>)",
                                                   "stats" ) );
    SW_REQUIRE_TRUE( AchievementTracker::validate( catalog ) );
    test::LocalStoreSealParts seal;
    LocalPlatformServices     platform{ make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( test::makeScratchPath( "achievement_tracker" ) ), seal.makeSealContext() ) };
    PlayerStats               stats{ catalog };
    AchievementTracker        tracker{ catalog, stats, platform };

    SW_EXPECT_TRUE( stats.increment( hashed_string( "kills" ), 2 ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, tracker.getUnlockedCount() ); // lap 기록이 없고(0 <= 60 으로 읽지 않는다), stage2 는 앞 단계를 기다린다
    SW_EXPECT_NEAR( 0.5, tracker.computeProgress( *catalog.findAchievement( hashed_string( "stage1" ) ) ), 1e-9 );
    SW_EXPECT_TRUE( stats.submit( hashed_string( "lap" ), 55.0 ) );
    SW_EXPECT_TRUE( tracker.isUnlocked( hashed_string( "stage1" ) ) );
    SW_EXPECT_TRUE( tracker.isUnlocked( hashed_string( "stage2" ) ) );
}

/**
 * @brief [ProgressionCatalogsTest] 진행 파일 이름은 판의 씬 칸에서 온다 — 디렉터 형식이 같은 두 판이 다른 파일을 쓰고, 빈 칸 · 슬롯 규칙 밖 이름 · 통계 파일 이름은 거절한다
 * @details 결함: 이름이 키트 상수라 같은 키트의 둘째 게임이 첫 게임의 진행을 읽었다. 이름 글을 받는 입구는 private 이라 디렉터를 넘기는 길 하나만 남았다.
 */
SW_TEST_CASE( ProgressionCatalogsTest, TwoGamesOfOneDirectorTypeUseDifferentProgressFiles )
{
    GameObjectManager      manager;
    GameModeTestComponent* pFirst  = manager.createGameObject( hashed_string( "First" ) )->addComponent<GameModeTestComponent>();
    GameModeTestComponent* pSecond = manager.createGameObject( hashed_string( "Second" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    test::ReflectedFieldRead::write( *pFirst, test::ProgressFileStartCheck::kField, string( "first.progress" ) );
    test::ReflectedFieldRead::write( *pSecond, test::ProgressFileStartCheck::kField, string( "second.progress" ) );
    SW_EXPECT_TRUE( PlayerStatsSubsystem::findProgressFileName( *pFirst ) == "first.progress" );
    SW_EXPECT_TRUE( PlayerStatsSubsystem::findProgressFileName( *pSecond ) == "second.progress" );

    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressFileInvalid" );
    for ( const utf8* pName : { "", "Upper.progress", "../outside.progress", PlayerStatsSubsystem::kStatsCloudFile, PlayerStatsSubsystem::kAchievementsCloudFile } )
    {
        test::ReflectedFieldRead::write( *pSecond, test::ProgressFileStartCheck::kField, string( pName ) );
        SW_EXPECT_TRUE_MSG( PlayerStatsSubsystem::findProgressFileName( *pSecond ).empty(), pName );
    }
}

/**
 * @brief [ProgressionCatalogsTest] 진행은 파일까지 왕복한다 — 한 판이 쓴 진행을 다시 켠 실행의 같은 판이 읽고, 씬 칸이 다른 판은 그 파일을 읽지 않는다
 * @details 서브시스템이 플랫폼을 스스로 만들던 동안에는 이름 고르기까지만 볼 수 있었다. 저장 자리는 호스트가 넣으므로(`setPlatform`) 임시 폴더의 플랫폼에 쓴다.
 */
SW_TEST_CASE( ProgressionCatalogsTest, ProgressFileSurvivesARestartAndStaysWithItsGame )
{
    GameObjectManager      manager;
    GameModeTestComponent* pFirst  = manager.createGameObject( hashed_string( "First" ) )->addComponent<GameModeTestComponent>();
    GameModeTestComponent* pSecond = manager.createGameObject( hashed_string( "Second" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    test::ReflectedFieldRead::write( *pFirst, test::ProgressFileStartCheck::kField, string( "first.progress" ) );
    test::ReflectedFieldRead::write( *pSecond, test::ProgressFileStartCheck::kField, string( "second.progress" ) );

    ProgressFileFixture fixture;
    RunAccountProgress  saved;
    saved._gold     = 7;
    saved._runCount = 3;
    saved._listRescued.push_back( hashed_string( "smith" ) );
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        RunAccountProgress                     fresh;
        SW_EXPECT_TRUE( stats->readProgress( *pFirst, fresh ) ); // 파일이 없으면 그대로 두고 true
        SW_EXPECT_EQUAL( 0, fresh._gold );
        SW_REQUIRE_TRUE( stats->writeProgress( *pFirst, saved ) );
    } // 소멸이 남은 쓰기를 마친다
    const unique_ptr<PlayerStatsSubsystem> restarted = fixture.makeStats();
    RunAccountProgress                     read;
    SW_REQUIRE_TRUE( restarted->readProgress( *pFirst, read ) );
    SW_EXPECT_EQUAL( 7, read._gold );
    SW_EXPECT_EQUAL( 3, read._runCount );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listRescued.size() );
    SW_EXPECT_TRUE( read._listRescued[0] == hashed_string( "smith" ) );
    RunAccountProgress other;
    SW_REQUIRE_TRUE( restarted->readProgress( *pSecond, other ) ); // 둘째 판의 파일은 없다
    SW_EXPECT_EQUAL( 0, other._gold );

    // 빈 칸의 판은 쓰지도 읽지도 않는다 — 이름 없는 진행이 남의 파일에 닿지 않는다.
    SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressFileInvalid" );
    test::ReflectedFieldRead::write( *pSecond, test::ProgressFileStartCheck::kField, string{} );
    SW_EXPECT_FALSE( restarted->writeProgress( *pSecond, saved ) );
    SW_EXPECT_FALSE( restarted->readProgress( *pSecond, other ) );
}

/**
 * @brief [ProgressionCatalogsTest] 상태 머리가 다른 진행 파일(다른 형식이 쓴 바이트)은 읽기를 거절하고 받는 상태를 그대로 둔다 — 파일이 없을 때(true)와 갈린다
 * @details 디렉터는 이 false 를 보고 오류를 남긴 뒤 읽기 전 상태로 판을 연다. 거절은 파일을 건드리지 않아 제 형식으로는 다시 읽힌다.
 */
SW_TEST_CASE( ProgressionCatalogsTest, ProgressFileWithAnotherStateHeaderIsRefused )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    test::ReflectedFieldRead::write( *pGameMode, test::ProgressFileStartCheck::kField, string( "foreign.progress" ) );

    ProgressFileFixture fixture;
    ForeignProgress     foreign;
    foreign._value = 9;
    {
        const unique_ptr<PlayerStatsSubsystem> stats = fixture.makeStats();
        SW_REQUIRE_TRUE( stats->writeProgress( *pGameMode, foreign ) );
    } // 소멸이 남은 쓰기를 마친다
    const unique_ptr<PlayerStatsSubsystem> restarted = fixture.makeStats();
    RunAccountProgress                     progress;
    progress._gold = 7;
    {
        SW_EXPECT_LOG( "StateIO.HeaderTagMismatch" );
        SW_EXPECT_FALSE( restarted->readProgress( *pGameMode, progress ) );
    }
    SW_EXPECT_EQUAL( 7, progress._gold );
    ForeignProgress kept;
    SW_REQUIRE_TRUE( restarted->readProgress( *pGameMode, kept ) );
    SW_EXPECT_EQUAL( 9, kept._value );
}

SW_TEST_FILE_END()
