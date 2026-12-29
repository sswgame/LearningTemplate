// SquadGuildJudgeTest — 길드 협동 보스의 서버 판정: 버튼 기록을 다시 돌린 피해, 하루 입장 횟수, 마감, 순위(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Samples/Hub/FeatureDemo/SquadGuildJudge.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSquadGuildJudge )

using namespace sw;

namespace
{
    /** @brief 분대원 둘과 넉넉한 체력의 보스, 하루 한 번 · 2 초짜리 길드 보스입니다. */
    struct SquadGuildFixture
    {
        static constexpr int64  kDay  = 100;
        static constexpr uint32 kFire = SquadInputRun::makeMask( SquadButton::Fire );

        WeaponCatalog         _weapons{};
        ProjectileCatalog     _projectiles{};
        SquadBattleDef        _setup{};
        PeriodicProgressRules _progressRules{};
        SquadGuildRules       _rules{};
        SquadGuildJudge       _judge{};
        MonotonicNanoseconds  _closeTime{ MonotonicNanoseconds{} + Duration::fromSeconds( 7 ) };

        SquadGuildFixture()
        {
            ProjectileDef round;
            round._id     = hashed_string( "round" );
            round._damage = 10.0f;
            WeaponDef rifle;
            rifle._id             = hashed_string( "rifle" );
            rifle._projectileID   = CatalogKey<ProjectileDef>( hashed_string( "round" ) );
            rifle._fireInterval   = Duration::fromSeconds( 0.1 );
            rifle._reloadTime     = Duration::fromSeconds( 1 );
            rifle._magazineSize   = 30;
            rifle._maxReserveAmmo = 300;
            rifle._bAutomatic     = true;
            SW_EXPECT_TRUE( _projectiles.tryAdd( round ).has_value() );
            SW_EXPECT_TRUE( _weapons.tryAdd( rifle ).has_value() );
            for ( int32 index = 0; index < 2; ++index )
            {
                SquadMemberDef member;
                member._id         = hashed_string( index == 0 ? "a" : "b" );
                member._weaponID   = hashed_string( "rifle" );
                member._burstStage = index + 1;
                _setup._listMember.push_back( member );
            }
            SquadPartDef core;
            core._id    = hashed_string( "core" );
            core._hp    = 100000;
            core._bCore = true;
            _setup._listPart.push_back( core );
            AllowanceDef entry;
            entry._id    = hashed_string( "GuildBoss" );
            entry._limit = 1;
            _progressRules._listAllowance.push_back( entry );

            _rules._pSetup         = &_setup;
            _rules._pWeapons       = &_weapons;
            _rules._pProjectiles   = &_projectiles;
            _rules._pProgressRules = &_progressRules;
            _rules._allowanceID    = entry._id;
            _rules._timeLimit      = Duration::fromSeconds( 2 );
            _rules._seed           = 7;
        }

        /** @brief 화면의 판을 끝까지 돌리며 걸음마다의 버튼을 @p outRecorder 에 적고 피해를 돌려줍니다. 묶음이 갈리는 자리(누름 · 뗌 · 교체 · 재장전)를 지납니다. */
        int32 playLocal( SquadInputRecorder& outRecorder, uint32 heldMask ) const
        {
            constexpr int32 kSwitchStep = 30;
            constexpr int32 kReloadStep = 50;
            constexpr int32 kPausePeriod = 20;
            SquadTrial trial;
            SW_EXPECT_TRUE( trial.start( _setup, _weapons, _projectiles, _rules._modifiers, _rules._seed, _rules._timeLimit ) );
            for ( int32 step = 0; trial.isRunning(); ++step )
            {
                uint32 buttonMask = step % kPausePeriod == 0 ? 0 : heldMask;
                if ( step == kSwitchStep )
                    buttonMask |= SquadInputRun::makeMask( SquadButton::Switch ) | SquadInputRun::makeMask( SquadButton::Burst );
                if ( step == kReloadStep )
                    buttonMask |= SquadInputRun::makeMask( SquadButton::Reload );
                trial.step( _setup, nullptr, buttonMask );
                outRecorder.push( buttonMask );
            }
            outRecorder.flush();
            return trial.getBattle().getTotalDamage();
        }

        /** @brief @p key 로 들어가 한 판을 보내고 서버가 낸 가장 좋은 피해를 돌려줍니다. */
        int32 playOnServer( const SquadContenderKey& key, uint32 heldMask )
        {
            SquadInputRecorder recorder;
            (void)playLocal( recorder, heldMask );
            SW_EXPECT_TRUE( _judge.start( _rules, key, kDay, _closeTime ) );
            for ( const SquadInputRun& run : recorder.takeRuns() )
            {
                _judge.applyInput( _rules, key, run );
            }
            return _judge.getBestDamage( key );
        }
    };
} // namespace

/** @brief [SquadGuildJudgeTest] 서버가 받은 버튼 기록을 다시 돌리면 화면의 판과 같은 피해가 나오고, 그 계정의 점수로 나간다 */
SW_TEST_CASE( SquadGuildJudgeTest, ReplayedButtonsGiveTheSameDamage )
{
    SquadGuildFixture       fixture;
    const SquadContenderKey key = SquadContenderKey::make( 42, 3 );
    SquadInputRecorder      recorder;
    const int32             localDamage = fixture.playLocal( recorder, SquadGuildFixture::kFire );
    SW_REQUIRE_TRUE( localDamage > 0 );

    SW_REQUIRE_TRUE( fixture._judge.start( fixture._rules, key, SquadGuildFixture::kDay, fixture._closeTime ) );
    SW_EXPECT_EQUAL( 1u, fixture._judge.makeState( fixture._rules, key, SquadGuildFixture::kDay )._runNumber );
    for ( const SquadInputRun& run : recorder.takeRuns() )
    {
        const optional<SquadInputRun> received = SquadInputRun::unpack( run.pack() ); // 선을 지나온 값
        SW_REQUIRE_TRUE( received.has_value() );
        fixture._judge.applyInput( fixture._rules, key, *received );
    }
    const vector<SquadGuildScore> listScore = fixture._judge.takeScores();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listScore.size() );
    SW_EXPECT_EQUAL( uint64{ 42 }, listScore[0]._accountID );
    SW_EXPECT_EQUAL( localDamage, listScore[0]._damage );
    SW_EXPECT_EQUAL( localDamage, fixture._judge.getBestDamage( key ) );

    fixture._judge.applyInput( fixture._rules, key, SquadInputRun{ SquadGuildFixture::kFire, SquadInputRun::kMaxStepCount } );
    SW_EXPECT_TRUE( fixture._judge.takeScores().empty() ); // 끝난 판에 더 보낸 기록은 버린다
}

/** @brief [SquadGuildJudgeTest] 모르는 버튼 · 0 이하 · 상한을 넘는 걸음의 기록은 풀리지 않는다 */
SW_TEST_CASE( SquadGuildJudgeTest, MalformedInputIsRejected )
{
    const int32 valid = SquadInputRun{ SquadGuildFixture::kFire, SquadInputRun::kMaxStepCount }.pack();
    SW_EXPECT_TRUE( SquadInputRun::unpack( valid ).has_value() );
    SW_EXPECT_FALSE( SquadInputRun::unpack( 0 ).has_value() );
    SW_EXPECT_FALSE( SquadInputRun::unpack( -1 ).has_value() );
    SW_EXPECT_FALSE( SquadInputRun::unpack( SquadInputRun{ SquadGuildFixture::kFire, SquadInputRun::kMaxStepCount + 1 }.pack() ).has_value() );
    SW_EXPECT_FALSE( SquadInputRun::unpack( SquadInputRun{ SquadInputRun::makeMask( SquadButton::Count ), 1 }.pack() ).has_value() );
}

/** @brief [SquadGuildJudgeTest] 하루 입장은 서버가 계정으로 센다. 기록을 보내지 않은 판은 마감에 닫히고, 다시 접속해도 횟수가 차지 않으며 다음 날 다시 찬다 */
SW_TEST_CASE( SquadGuildJudgeTest, EntriesAndDeadlineBelongToTheServer )
{
    SquadGuildFixture       fixture;
    const SquadContenderKey key = SquadContenderKey::make( 42, 3 );
    SW_EXPECT_EQUAL( 1, fixture._judge.makeState( fixture._rules, key, SquadGuildFixture::kDay )._tryCount );
    SW_REQUIRE_TRUE( fixture._judge.start( fixture._rules, key, SquadGuildFixture::kDay, fixture._closeTime ) );
    SW_EXPECT_FALSE( fixture._judge.start( fixture._rules, key, SquadGuildFixture::kDay + 1, fixture._closeTime ) ); // 도는 판이 있다

    fixture._judge.applyInput( fixture._rules, key, SquadInputRun{ SquadGuildFixture::kFire, SquadInputRun::kMaxStepCount } );
    fixture._judge.closeExpired( fixture._closeTime + Duration::fromSeconds( -1 ) );
    SW_EXPECT_TRUE( fixture._judge.takeScores().empty() );
    fixture._judge.closeExpired( fixture._closeTime );
    const vector<SquadGuildScore> listScore = fixture._judge.takeScores();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listScore.size() );
    SW_EXPECT_TRUE( listScore[0]._damage > 0 ); // 그때까지 넣은 만큼이다

    const SquadContenderKey reconnected = SquadContenderKey::make( 42, 8 );
    SW_EXPECT_FALSE( fixture._judge.start( fixture._rules, reconnected, SquadGuildFixture::kDay, fixture._closeTime ) );
    SW_EXPECT_EQUAL( 0, fixture._judge.makeState( fixture._rules, reconnected, SquadGuildFixture::kDay )._tryCount );
    SW_EXPECT_TRUE( fixture._judge.start( fixture._rules, reconnected, SquadGuildFixture::kDay + 1, fixture._closeTime ) );
}

/** @brief [SquadGuildJudgeTest] 계정의 판은 저장된 답이 와야 열린다. 답하지 못한 청은 풀리고, 저장된 횟수가 다 찼으면 청하지 않는다 */
SW_TEST_CASE( SquadGuildJudgeTest, AccountRunOpensOnlyOnTheStoredAnswer )
{
    SquadGuildFixture       fixture;
    const SquadContenderKey key = SquadContenderKey::make( 42, 3 );
    SW_EXPECT_TRUE( fixture._judge.markLoadRequested( key ) );
    SW_EXPECT_FALSE( fixture._judge.markLoadRequested( key ) );

    SW_REQUIRE_TRUE( fixture._judge.beginEntry( fixture._rules, key, SquadGuildFixture::kDay ) );
    SW_EXPECT_FALSE( fixture._judge.beginEntry( fixture._rules, key, SquadGuildFixture::kDay ) ); // 답을 기다린다
    SquadGuildEntryResult failed;
    failed._accountID = 42;
    failed._bSpend    = SW_TRUE;
    fixture._judge.applyEntry( fixture._rules, failed, fixture._closeTime );
    SW_EXPECT_EQUAL( 0u, fixture._judge.makeState( fixture._rules, key, SquadGuildFixture::kDay )._runNumber );

    SW_REQUIRE_TRUE( fixture._judge.beginEntry( fixture._rules, key, SquadGuildFixture::kDay ) ); // 청이 풀렸다
    SquadGuildEntryResult granted = failed;
    granted._bOk                  = SW_TRUE;
    granted._bGranted             = SW_TRUE;
    granted._progress.advanceDay( fixture._progressRules, SquadGuildFixture::kDay );
    SW_REQUIRE_TRUE( granted._progress.trySpend( fixture._progressRules, fixture._rules._allowanceID, 1 ) );
    fixture._judge.applyEntry( fixture._rules, granted, fixture._closeTime );
    const SquadGuildNetState state = fixture._judge.makeState( fixture._rules, key, SquadGuildFixture::kDay );
    SW_EXPECT_EQUAL( 1u, state._runNumber );
    SW_EXPECT_EQUAL( 0, state._tryCount );

    fixture._judge.closeExpired( fixture._closeTime );
    SW_EXPECT_FALSE( fixture._judge.beginEntry( fixture._rules, key, SquadGuildFixture::kDay ) ); // 저장된 횟수가 다 찼다
    SW_EXPECT_TRUE( fixture._judge.beginEntry( fixture._rules, key, SquadGuildFixture::kDay + 1 ) );
}

/** @brief [SquadGuildJudgeTest] 순위는 서버가 돌린 피해로 매긴다. 계정 없이 접속한 사람은 나가면 지워지고, 계정의 기록은 남는다 */
SW_TEST_CASE( SquadGuildJudgeTest, RankFollowsTheJudgedDamage )
{
    SquadGuildFixture       fixture;
    const SquadContenderKey account = SquadContenderKey::make( 42, 3 );
    const SquadContenderKey guest   = SquadContenderKey::make( 0, 5 );
    const int32             idle    = fixture.playOnServer( account, 0 ); // 조종 분대원은 숨어 있고 둘째만 쏜다
    const int32             firing  = fixture.playOnServer( guest, SquadGuildFixture::kFire );
    SW_REQUIRE_TRUE( firing > idle );
    SW_EXPECT_EQUAL( 1, fixture._judge.getRank( guest ) );
    SW_EXPECT_EQUAL( 2, fixture._judge.getRank( account ) );
    SW_EXPECT_EQUAL( 0, fixture._judge.getRank( SquadContenderKey{} ) ); // 기록이 없다

    fixture._judge.recordDamage( SquadContenderKey{}, firing + 1 ); // 서버가 직접 돌린 호스트의 판
    SW_EXPECT_EQUAL( 2, fixture._judge.getRank( guest ) );

    fixture._judge.removeDeparted( { nullopt, nullopt } );
    SW_EXPECT_EQUAL( 0, fixture._judge.getRank( guest ) );
    SW_EXPECT_EQUAL( 2, fixture._judge.getRank( account ) );
    SW_EXPECT_EQUAL( 1, fixture._judge.getRank( SquadContenderKey{} ) );
}

SW_TEST_FILE_END()
