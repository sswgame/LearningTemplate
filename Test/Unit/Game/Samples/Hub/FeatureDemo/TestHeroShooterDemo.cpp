// HeroShooterDemoTest — 히어로 슈터 시연의 체간 일격(표식 둘) · 회생 표식 · 동료 부활과, 그것들이 올리고 식히는 전투 강도 단계(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Samples/Hub/FeatureDemo/HeroShooterDemoComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHeroShooterDemo )

using namespace sw;

namespace
{
    /** @brief 씬 데이터(`dev/game/maps/gameplay/hero_shooter`)와 같은 규칙으로 연 시연입니다. 칸 이름은 여기 한 곳에 둡니다. */
    struct HeroShooterDemoFixture
    {
        GameObjectManager         _manager;
        HeroShooterDemoComponent* _pDemo{ nullptr };

        HeroShooterDemoFixture()
        {
            _pDemo = _manager.createGameObject( hashed_string( "HeroDemo" ) )->addComponent<HeroShooterDemoComponent>();
            HeroDef hero;
            hero._id                        = hashed_string( "anvil" );
            hero._role                      = hashed_string( "tank" );
            hero._ultimate._capacity        = 100.0f;
            hero._ultimate._gainPerHitDealt = 25.0f;
            HeroDef support                 = hero;
            support._id                     = hashed_string( "medic" );
            support._role                   = hashed_string( "support" );
            HeroRosterRules& roster         = test::ReflectedFieldRead::edit<HeroRosterRules>( *_pDemo, "_rosterRules" );
            roster._listHero.push_back( hero );
            roster._listHero.push_back( support );

            GameSpeedRange& speed = test::ReflectedFieldRead::edit<GameSpeedRange>( *_pDemo, "_speedRange" );
            speed._minTimeScale   = 0.5f;
            speed._maxTimeScale   = 4.0f;
            speed._stepFactor     = 2.0f;
            test::ReflectedFieldRead::edit<PeriodicProgressRules>( *_pDemo, "_liveRules" )._seasonDays = 30;

            HealthRules& boss        = test::ReflectedFieldRead::edit<HealthRules>( *_pDemo, "_bossHealthRules" );
            boss._maxHealth          = 300.0f;
            boss._poiseMax           = 30.0f;
            boss._poiseBreakDuration = Duration::fromSeconds( 5 );
            test::ReflectedFieldRead::edit<StrikeRules>( *_pDemo, "_bossStrikeRules" )._executionMarks = 2;
            HealthRules& heroRules   = test::ReflectedFieldRead::edit<HealthRules>( *_pDemo, "_heroHealthRules" );
            heroRules._bDownedEnabled = SW_TRUE;
            heroRules._bleedoutRate   = 0.0f;
            heroRules._reviveTime     = Duration::fromMilliseconds( 500 );

            AIDirectorIntensityDef& intensity = test::ReflectedFieldRead::edit<AIDirectorIntensityDef>( *_pDemo, "_intensityRules" );
            intensity._max                    = 3.0f;
            intensity._decayPerSecond         = 6.0f;
            intensity._decayDelay             = Duration::fromMilliseconds( 300 );
            vector<AIDirectorSignalDef>& listSignal = test::ReflectedFieldRead::edit<vector<AIDirectorSignalDef>>( *_pDemo, "_listIntensitySignal" );
            listSignal.push_back( makeSignal( "hit", 0.5f, AIDirectorSignalType::Impulse, true ) );
            listSignal.push_back( makeSignal( "execution", 3.0f, AIDirectorSignalType::Impulse, true ) );
            listSignal.push_back( makeSignal( "event", 1.0f, AIDirectorSignalType::Level, false ) );
            listSignal.push_back( makeSignal( "downed", 2.0f, AIDirectorSignalType::Level, false ) );
        }

        static AIDirectorSignalDef makeSignal( const utf8* pID, float32 scale, AIDirectorSignalType type, bool bCombat )
        {
            AIDirectorSignalDef signal;
            signal._id      = hashed_string( pID );
            signal._scale   = scale;
            signal._type    = type;
            signal._bCombat = bCombat;
            return signal;
        }

        void advance( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ 0.1f } );
            }
        }
    };
} // namespace

/** @brief [HeroShooterDemoTest] 체간이 남은 보스는 처치할 수 없고, 체간을 무너뜨린 뒤의 첫 일격은 보스를 다시 세우며 둘째 일격이 죽인다. 처치한 자리는 궁극기와 회생 표식을 얻는다 */
SW_TEST_CASE( HeroShooterDemoTest, DeathblowNeedsABrokenPostureAndTakesTwoMarks )
{
    HeroShooterDemoFixture fixture;
    fixture._manager.beginPlay();
    SW_REQUIRE_TRUE( fixture._pDemo->isStarted() );
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 0, hashed_string( "anvil" ), true ) == HeroPickResult::Ok );
    SW_EXPECT_TRUE( fixture._pDemo->getBossText() == "alive hp 300 posture 30 deathblows 0" );

    SW_EXPECT_FALSE( fixture._pDemo->executeBoss( 0 ) );
    fixture._pDemo->strikeBoss( 0, 40.0f, 20.0f );
    SW_EXPECT_TRUE( fixture._pDemo->getBossText() == "alive hp 260 posture 10 deathblows 0" );
    fixture._pDemo->strikeBoss( 0, 40.0f, 20.0f );
    SW_EXPECT_TRUE( fixture._pDemo->getBossText() == "broken hp 220 posture 0 deathblows 0" );
    SW_EXPECT_TRUE( fixture._pDemo->getHeroText() == "anvil:50 -:0" );

    SW_REQUIRE_TRUE( fixture._pDemo->executeBoss( 0 ) );
    SW_EXPECT_TRUE( fixture._pDemo->getBossText() == "alive hp 300 posture 30 deathblows 1" ); // 첫 표식 — 체력 · 체간을 채워 다시 선다
    SW_EXPECT_TRUE( fixture._pDemo->getHeroText() == "anvil:100 -:0" );                         // 처치는 궁극기 두 타격 몫
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "alive:1 alive:0" );                       // 회생 표식 하나
    SW_EXPECT_EQUAL( 3, fixture._pDemo->getMusicIntensity() );                                  // 격전

    fixture._pDemo->strikeBoss( 0, 40.0f, 20.0f );
    fixture._pDemo->strikeBoss( 0, 40.0f, 20.0f );
    SW_REQUIRE_TRUE( fixture._pDemo->executeBoss( 0 ) );
    SW_EXPECT_TRUE( fixture._pDemo->getBossText() == "dead deathblows 2" );
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "alive:1 alive:0" ); // 표식은 상한(1)을 넘지 않는다
    SW_EXPECT_FALSE( fixture._pDemo->executeBoss( 0 ) );
}

/** @brief [HeroShooterDemoTest] 쓰러진 영웅은 회생 표식이 있으면 그 자리에서 일어나고, 없으면 동료가 일으켜야 한다. 일으킨 자리는 궁극기를 얻고 쓰러진 사람은 남을 일으키지 못한다 */
SW_TEST_CASE( HeroShooterDemoTest, DownedHeroResurrectsWithAMarkOrIsRevivedByATeammate )
{
    HeroShooterDemoFixture fixture;
    fixture._manager.beginPlay();
    SW_REQUIRE_TRUE( fixture._pDemo->isStarted() );
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 0, hashed_string( "anvil" ), true ) == HeroPickResult::Ok );
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 1, hashed_string( "medic" ), true ) == HeroPickResult::Ok );
    fixture._pDemo->strikeBoss( 0, 0.0f, 30.0f );
    SW_REQUIRE_TRUE( fixture._pDemo->executeBoss( 0 ) ); // 자리 0 이 회생 표식을 얻는다

    fixture._pDemo->downHero( 0 );
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "downed:1 alive:0" );
    SW_EXPECT_FALSE( fixture._pDemo->reviveHero( 0, 1 ) ); // 쓰러진 사람은 남을 일으키지 못하고, 자리 1 은 쓰러지지 않았다
    SW_REQUIRE_TRUE( fixture._pDemo->reviveHero( 0, 0 ) );
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "alive:0 alive:0" );

    fixture._pDemo->downHero( 0 );
    SW_EXPECT_FALSE( fixture._pDemo->reviveHero( 0, 0 ) ); // 표식을 다 썼다
    SW_REQUIRE_TRUE( fixture._pDemo->reviveHero( 1, 0 ) );
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "downed:0 alive:0" ); // 일으키는 데 0.5 초가 걸린다
    fixture.advance( 6 );
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "alive:0 alive:0" );
    SW_EXPECT_TRUE( fixture._pDemo->getHeroText() == "anvil:75 medic:25" ); // 일격 처치(타격 1 + 처치 2) · 부활(1)의 궁극기 몫
}

/** @brief [HeroShooterDemoTest] 영웅은 상대 팀의 영웅만 치고, 역할 상성이 피해를 바꾼다. 쓰러진 영웅은 치지도 맞지도 않는다 */
SW_TEST_CASE( HeroShooterDemoTest, HeroesHurtOpponentsByRoleDamage )
{
    HeroShooterDemoFixture fixture;
    test::ReflectedFieldRead::edit<int32>( *fixture._pDemo, "_opponentSeatCount" ) = 1;
    HeroRoleDamage roleDamage;
    roleDamage._role        = hashed_string( "tank" );
    roleDamage._targetRole  = hashed_string( "support" );
    roleDamage._damageScale = 1.5f;
    test::ReflectedFieldRead::edit<HeroRosterRules>( *fixture._pDemo, "_rosterRules" )._listRoleDamage.push_back( roleDamage );
    fixture._manager.beginPlay();
    SW_REQUIRE_TRUE( fixture._pDemo->isStarted() );
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 0, hashed_string( "anvil" ), true ) == HeroPickResult::Ok );
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 1, hashed_string( "medic" ), true ) == HeroPickResult::Ok );
    SW_EXPECT_FALSE( fixture._pDemo->strikeHero( 0, 2, 20.0f ) ); // 상대 자리가 비어 있다
    SW_REQUIRE_TRUE( fixture._pDemo->pickHero( 2, hashed_string( "medic" ), true ) == HeroPickResult::Ok );
    SW_EXPECT_FALSE( fixture._pDemo->strikeHero( 0, 1, 20.0f ) ); // 같은 팀

    SW_REQUIRE_TRUE( fixture._pDemo->strikeHero( 0, 2, 20.0f ) );
    SW_EXPECT_TRUE( fixture._pDemo->getOpponentText() == "medic:alive:70" ); // 탱커 → 지원 1.5 배
    SW_REQUIRE_TRUE( fixture._pDemo->strikeHero( 1, 2, 20.0f ) );
    SW_EXPECT_TRUE( fixture._pDemo->getOpponentText() == "medic:alive:50" ); // 적지 않은 짝은 그대로
    SW_EXPECT_TRUE( fixture._pDemo->getHeroText() == "anvil:25 medic:25" );  // 때린 자리의 궁극기가 찬다
    SW_EXPECT_TRUE( fixture._pDemo->getLifeText() == "alive:0 alive:0" );    // 상대 자리는 내 팀 줄에 들지 않는다

    SW_REQUIRE_TRUE( fixture._pDemo->strikeHero( 0, 2, 40.0f ) );
    SW_EXPECT_FALSE( fixture._pDemo->strikeHero( 0, 2, 40.0f ) ); // 쓰러진 상대
    SW_EXPECT_FALSE( fixture._pDemo->strikeHero( 2, 0, 40.0f ) ); // 쓰러진 영웅은 치지 못한다
}

/** @brief [HeroShooterDemoTest] 전투 강도는 타격 · 일격 처치가 올렸다가 싸움이 멎으면 식고, 공동 이벤트와 쓰러진 영웅이 바닥을 올린다(둠의 겹 음악 네 단계) */
SW_TEST_CASE( HeroShooterDemoTest, CombatIntensityRisesWithHitsAndFloorsWhileSomeoneIsDown )
{
    HeroShooterDemoFixture fixture;
    fixture._manager.beginPlay();
    SW_REQUIRE_TRUE( fixture._pDemo->isStarted() );
    SW_EXPECT_EQUAL( 0, fixture._pDemo->getMusicIntensity() ); // 탐색

    fixture._pDemo->hitEnemy( 0, 2 );
    SW_EXPECT_EQUAL( 1, fixture._pDemo->getMusicIntensity() ); // 산발
    fixture._pDemo->hitEnemy( 0, 2 );
    SW_EXPECT_EQUAL( 2, fixture._pDemo->getMusicIntensity() ); // 중간
    fixture.advance( 10 );                                     // 0.3 초 뒤부터 초당 6 씩 식는다
    SW_EXPECT_EQUAL( 0, fixture._pDemo->getMusicIntensity() );

    fixture._pDemo->startEvent();
    SW_EXPECT_EQUAL( 1, fixture._pDemo->getMusicIntensity() ); // 이벤트가 도는 동안의 바닥
    fixture._pDemo->downHero( 1 );
    SW_EXPECT_EQUAL( 3, fixture._pDemo->getMusicIntensity() ); // 이벤트(1) + 쓰러진 영웅(2)
    fixture.advance( 10 );
    SW_EXPECT_EQUAL( 3, fixture._pDemo->getMusicIntensity() ); // 바닥은 식지 않는다
    SW_REQUIRE_TRUE( fixture._pDemo->reviveHero( 0, 1 ) );
    fixture.advance( 6 );
    SW_EXPECT_EQUAL( 1, fixture._pDemo->getMusicIntensity() );
}

SW_TEST_FILE_END()
