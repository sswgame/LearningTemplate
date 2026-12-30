// MonsterCollectorGameModeTest — 몬스터 수집 디렉터: 명령은 판이 열린 동안만 받고, 씬 데이터가 비었으면 판을 열지 않으며, 걸음 조우 → 기술 승리 · 볼 포획 → 목표 승리와 상태 왕복, 위조 걸음 거리 거절(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestMonsterCollectorGameMode )

using namespace sw;

namespace
{
    /** @struct MonsterCollectorGameModeComponentTestAccess @brief `MonsterCollectorGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonsterCollectorGameModeComponentTestAccess
    {
        static constexpr const utf8* kGetPartySize = "getPartySize";
        static constexpr const utf8* kGetLeaderXP  = "getLeaderXP";

        static int32 getPartySize( const MonsterCollectorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetPartySize ); }
        static int32 getLeaderXP( const MonsterCollectorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetLeaderXP ); }

        static constexpr const utf8* kFieldMonsterField = "_fieldMonster";

        static int32 getFieldMonsterCount( const MonsterCollectorGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<MonsterInstance>( self, kFieldMonsterField )._speciesID.empty() ? 0 : 1; }
        static int32 getFoeHP( const MonsterCollectorGameModeComponent& self )
        {
            if ( self.getPhase() != MonsterCollectorPhase::Battle )
                return 0;
            // 2:2 에서 첫 자리가 비었으면 남은 상대의 HP 다.
            const MonsterBattle& battle   = self.getBattle();
            const int32          position = battle.isStanding( kEnemyTeam ) ? kEnemyTeam : MonsterBattle::computePosition( kEnemyTeam, battle.getSlotCount() - 1 );
            return battle.getActive( position )._hp;
        }
        static int32 getFoeStandingCount( const MonsterCollectorGameModeComponent& self ) { return self.getPhase() == MonsterCollectorPhase::Battle ? self.getBattle().countStanding( kEnemyTeam ) : 0; }
    };

    // 시작 개체는 늘 먼저 움직이고(스피드) 야생(레벨 3)을 한 번에 쓰러뜨린다. 야생의 포획률 255 × 볼 3 은 반드시 잡는다.
    constexpr const utf8* kCollectorGameModeXML = R"(<MonsterCollectorCatalog>
  <Move id="leafslap" name="Leaf Slap" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="nudge" name="Nudge" type="Spark" power="10" accuracy="0" pp="30"/>
  <Species id="fernling" name="Fernling" types="Moss" stats="50 90 50 50 50 100"><Learn level="1" move="leafslap"/><Evolve to="fernwarden" item="leaf_stone"/></Species>
  <Species id="fernwarden" name="Fernwarden" types="Moss" stats="70 110 70 60 70 100"><Learn level="1" move="leafslap"/></Species>
  <Species id="glintbug" name="Glintbug" types="Spark" stats="40 30 30 30 30 30" catchRate="255" baseExp="56"><Learn level="1" move="nudge"/></Species>
  <Species id="ambermite" name="Ambermite" types="Spark" stats="50 40 40 40 40 40"><Learn level="1" move="nudge"/><Evolve to="amberwing" trade="true"/></Species>
  <Species id="amberwing" name="Amberwing" types="Spark" stats="70 80 60 60 60 90"><Learn level="1" move="nudge"/></Species>
  <Encounter id="glade" area="glade"><Slot species="glintbug" min="3" max="3" weight="1"/></Encounter>
</MonsterCollectorCatalog>)";

    // 시작 레벨 10 에 슬롯 넷이 차는 개체다(`m5` 는 배우는 줄 없이 막혔다고 친 기술).
    constexpr const utf8* kFullMovesXML = R"(<MonsterCollectorCatalog>
  <Move id="m1" name="M1" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m2" name="M2" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m3" name="M3" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m4" name="M4" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m5" name="M5" type="Moss" power="40" accuracy="0" pp="30"/>
  <Species id="fernling" name="Fernling" types="Moss" stats="50 90 50 50 50 100"><Learn level="1" move="m1"/><Learn level="2" move="m2"/><Learn level="3" move="m3"/><Learn level="4" move="m4"/></Species>
  <Species id="glintbug" name="Glintbug" types="Spark" stats="40 30 30 30 30 30" catchRate="255" baseExp="56"><Learn level="1" move="m1"/></Species>
  <Encounter id="glade" area="glade"><Slot species="glintbug" min="3" max="3" weight="1"/></Encounter>
</MonsterCollectorCatalog>)";

    constexpr const utf8* kCollectorChartXML = R"(<ElementChart><Element id="Moss"/><Element id="Spark"/></ElementChart>)";

    constexpr const utf8* kTrainerWinCountField = "_trainerWinCount"; ///< `PROPERTY( RuntimeState )` 칸(테스트만 부르는 getter 를 두지 않는다)

    constexpr float32 kCollectorFrame = 0.125f; ///< 한 프레임에 0.5 m — 걸음(1 m) 하나가 두 프레임이고 float 오차가 없다

    /** @brief 카탈로그를 건 게임 범위와 씬 데이터를 읽은 디렉터입니다. 상성표는 임시 도메인의 파일이다. 테스트 본문이 범위를 `ScopedGameScope` 로 겁니다. */
    struct MonsterCollectorGameModeFixture
    {
        MonsterCollectorCatalog            _catalog;
        RecordingSoundPlayer               _soundPlayer{};
        SubsystemCollection                _scope;
        GameObjectManager                  _manager;
        MonsterCollectorGameModeComponent* _pGameMode{ nullptr };

        /** @param pExtraAttributes 디렉터 원소에 더할 속성(앞 공백 없이, 끝 공백 포함). @param pExtraChildren 디렉터 원소에 더할 자식 원소 */
        [[nodiscard]] bool initialize( const test::ScopedScratchDomain& domain, const utf8* pExtraAttributes = "", const utf8* pExtraChildren = "", const utf8* pCatalogXML = kCollectorGameModeXML )
        {
            (void)domain.makeDiskFolder( "glade" ); // 폴더만 만든다
            if ( FileUtil::writeFile( domain.makeDiskPath( "glade/types.elementchart.xml" ), kCollectorChartXML ).has_value() == false )
                return false;
            const bool bCatalogBound = _catalog.loadFromDetachedText( pCatalogXML, "MonsterCollectorGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const MonsterCollectorCatalog>( &_catalog );
            if ( bCatalogBound == false )
                return false;
            StringBuilder<constant::buffer::kMax4096> sceneText;
            sceneText.appendFormat( "<MonsterCollectorGameModeComponent %#_elementChart=\"%#\" _starterLevel=\"10\" _area=\"glade\" _encounterRate=\"1\" _graceSteps=\"3\" _ballCount=\"3\" _ballMultiplier=\"3\" "
                                    "_captureGoal=\"2\" _captureReward=\"10\" _startPosition=\"0,0\" _stepLength=\"1\" _encounterSound=\"MonsterCollectorEncounter\" _evolvedSound=\"MonsterCollectorEvolved\" _restSound=\"MonsterCollectorRest\" _wonSound=\"MonsterCollectorWon\" _lostSound=\"MonsterCollectorLost\">"
                                    "<_walkSettings _moveSpeed=\"4\" _min=\"0,-1\" _max=\"40,1\" />"
                                    "<_arrEventSound><entry key=\"MoveUsed\"></entry><entry key=\"NoPp\">MonsterCollectorRefused</entry><entry key=\"Missed\">MonsterCollectorMissed</entry><entry key=\"Immune\">MonsterCollectorMissed</entry><entry key=\"Damage\">MonsterCollectorHit</entry><entry key=\"Critical\">MonsterCollectorCritical</entry><entry key=\"StatusApplied\">MonsterCollectorStatus</entry><entry key=\"StatusDamage\">MonsterCollectorHit</entry><entry key=\"StatChanged\">MonsterCollectorStat</entry><entry key=\"FullyParalyzed\">MonsterCollectorStatus</entry><entry key=\"Asleep\">MonsterCollectorStatus</entry><entry key=\"Woke\">MonsterCollectorRecovered</entry><entry key=\"Frozen\">MonsterCollectorStatus</entry><entry key=\"Thawed\">MonsterCollectorRecovered</entry><entry key=\"WeatherStarted\">MonsterCollectorWeather</entry><entry key=\"WeatherDamage\">MonsterCollectorHit</entry><entry key=\"WeatherEnded\">MonsterCollectorWeather</entry><entry key=\"Switched\">MonsterCollectorSwitched</entry><entry key=\"Fainted\">MonsterCollectorFainted</entry><entry key=\"ExpGained\"></entry><entry key=\"LevelUp\">MonsterCollectorLevelUp</entry><entry key=\"LearnedMove\">MonsterCollectorLearned</entry><entry key=\"MoveLearnBlocked\">MonsterCollectorRefused</entry><entry key=\"CaptureShake\">MonsterCollectorShake</entry><entry key=\"Captured\">MonsterCollectorCaptured</entry><entry key=\"BrokeFree\">MonsterCollectorBrokeFree</entry><entry key=\"Escaped\">MonsterCollectorEscaped</entry><entry key=\"EscapeFailed\">MonsterCollectorRefused</entry><entry key=\"TraitTriggered\"></entry></_arrEventSound>"
                                    "<_listStarter><item>fernling</item></_listStarter>%#</MonsterCollectorGameModeComponent>",
                                    pExtraAttributes, test::ScopedScratchDomain::makeID( "glade/types.elementchart.xml" ).str(), pExtraChildren );
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterCollectorGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *MonsterCollectorGameModeComponent::StaticType(), sceneText.view() ).isRead();
        }

        /** @brief 판을 열고 빈 프레임 하나를 돌립니다(첫 프레임은 틱 그룹을 옮기는 일이 든다). */
        void beginPlay()
        {
            _manager.beginPlay();
            _manager.update( GameSeconds{ kCollectorFrame } );
        }

        /** @brief 다음 조우까지 동쪽으로 4 m 걷습니다(유예 세 걸음 뒤의 걸음). */
        void walkToEncounter()
        {
            for ( int32 frame = 0; frame < 8; ++frame )
            {
                (void)_pGameMode->submitMove( float2{ 1.0f, 0.0f } );
                _manager.update( GameSeconds{ kCollectorFrame } );
            }
        }
    };
} // namespace

/** @brief [MonsterCollectorGameModeTest] 판이 열리기 전의 명령은 모두 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, CommandsBeforeTheOutingOpensAreRefused )
{
    GameObjectManager                  manager;
    MonsterCollectorGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterCollectorGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitMove( float2{ 1.0f, 0.0f } ) );
    SW_EXPECT_FALSE( pGameMode->submitAttack( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitBall() );
    SW_EXPECT_FALSE( pGameMode->submitSwitch( 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitRun() );
    SW_EXPECT_FALSE( pGameMode->submitRest() );
    SW_EXPECT_FALSE( pGameMode->submitDeposit() );
    SW_EXPECT_FALSE( pGameMode->submitWithdraw() );
    SW_EXPECT_FALSE( pGameMode->submitSwapLead() );
    SW_EXPECT_FALSE( pGameMode->submitChallenge() );
    SW_EXPECT_FALSE( pGameMode->submitUseStone() );
    SW_EXPECT_FALSE( pGameMode->submitTrade() );
    SW_EXPECT_NULL( pGameMode->findLead() );
    SW_EXPECT_EQUAL( 0, MonsterCollectorGameModeComponentTestAccess::getFoeHP( *pGameMode ) );
}

/** @brief [MonsterCollectorGameModeTest] 씬이 상성표를 적지 않았으면 오류를 남기고 판을 열지 않는다 — C++ 기본값으로 열지 않는다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, OutingWithoutElementChartDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    MonsterCollectorCatalog catalog;
    SubsystemCollection     scope;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCollectorGameModeXML, "MonsterCollectorGameModeTest" ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<const MonsterCollectorCatalog>( &catalog ) );
    game::ScopedGameScope              scopedScope( scope );
    GameObjectManager                  manager;
    MonsterCollectorGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterCollectorGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_encounterSound" ) = hashed_string( "MonsterCollectorEncounter" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_evolvedSound" )   = hashed_string( "MonsterCollectorEvolved" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_restSound" )      = hashed_string( "MonsterCollectorRest" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_wonSound" )       = hashed_string( "MonsterCollectorWon" );
    sw::test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, "_lostSound" )      = hashed_string( "MonsterCollectorLost" );
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 걸음 조우가 전투를 열고, 이기면 경험치가 파티로 돌아오며, 볼로 정한 수를 잡으면 승리한다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, WinsAndCapturesLeadToVictory )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1000, MonsterCollectorGameModeComponentTestAccess::getLeaderXP( *fixture._pGameMode ) ); // 레벨 10 의 총 경험치(보통 10³)
    SW_EXPECT_FALSE( fixture._pGameMode->submitBall() );                                                      // 걷는 동안은 전투 명령이 없다

    fixture.walkToEncounter();
    SW_REQUIRE_EQUAL( MonsterCollectorPhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_TRUE( MonsterCollectorGameModeComponentTestAccess::getFoeHP( *fixture._pGameMode ) > 0 );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAttack( 1 ) ); // 빈 슬롯
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1024, MonsterCollectorGameModeComponentTestAccess::getLeaderXP( *fixture._pGameMode ) ); // 56 × 3 / 7 = 24

    fixture.walkToEncounter();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBall() );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getCaptureCount() );
    SW_EXPECT_EQUAL( 2, MonsterCollectorGameModeComponentTestAccess::getPartySize( *fixture._pGameMode ) );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getRemainingBallCount() );

    fixture.walkToEncounter();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitSwitch( 1 ) ); // 잡은 개체로 바꾼다 — 라운드를 쓴다
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getBattle().getActiveIndex( kPlayerTeam ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBall() );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitMove( float2{ 1.0f, 0.0f } ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 쉼터 명령은 맡길 수 없을 때 거절하고, 진화석은 한 번만 앞선 개체를 진화시키며, 트레이너전은 볼 없이 이기면 한 번만 센다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, CampStoneAndTrainerCommandsFollowTheirRules )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_restPosition=\"0,0\" _useRadius=\"1\" _stoneItem=\"leaf_stone\" _stoneCount=\"1\" _trainerPosition=\"0,0\" _trainerLevel=\"3\" _trainerReward=\"20\" ",
                                         "<_listTrainerFoe><item>glintbug</item></_listTrainerFoe>" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitDeposit() );  // 싸울 수 있는 개체가 하나뿐이다
    SW_EXPECT_FALSE( fixture._pGameMode->submitWithdraw() ); // 보관함이 비었다
    SW_EXPECT_FALSE( fixture._pGameMode->submitSwapLead() ); // 파티가 하나뿐이다
    SW_EXPECT_EQUAL( 0, static_cast<int32>( fixture._pGameMode->getStorage().getBox().size() ) );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitUseStone() );
    SW_REQUIRE_NOT_NULL( fixture._pGameMode->findLead() );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "fernwarden" ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitUseStone() ); // 돌이 없다

    SW_REQUIRE_TRUE( fixture._pGameMode->submitChallenge() );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_FALSE( fixture._pGameMode->getBattle().isWild() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitBall() ); // 트레이너전은 볼을 받지 않는다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *fixture._pGameMode, kTrainerWinCountField ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitChallenge() ); // 이미 이겼다
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 돌 분기가 여럿이면 고를 때까지 기다리고(취소하면 돌이 남는다), 되돌릴 수 있는 분기는 쉼터에서 앞 종으로 돌아간다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, StoneWithTwoBranchesWaitsForAChoiceAndDevolves )
{
    constexpr const utf8* kBranchXML = R"(<MonsterCollectorCatalog>
  <Move id="leafslap" name="Leaf Slap" type="Moss" power="40" accuracy="0" pp="30"/>
  <Species id="fernling" name="Fernling" types="Moss" stats="50 90 50 50 50 100"><Learn level="1" move="leafslap"/><Evolve to="fernwarden" item="leaf_stone" revertible="true"/><Evolve to="fernbloom" item="leaf_stone" revertible="true"/></Species>
  <Species id="fernwarden" name="Fernwarden" types="Moss" stats="70 110 70 60 70 100"><Learn level="1" move="leafslap"/></Species>
  <Species id="fernbloom" name="Fernbloom" types="Moss" stats="60 80 80 80 80 80"><Learn level="1" move="leafslap"/></Species>
  <Species id="glintbug" name="Glintbug" types="Spark" stats="40 30 30 30 30 30" catchRate="255" baseExp="56"><Learn level="1" move="leafslap"/></Species>
  <Encounter id="glade" area="glade"><Slot species="glintbug" min="3" max="3" weight="1"/></Encounter>
</MonsterCollectorCatalog>)";

    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_restPosition=\"0,0\" _useRadius=\"1\" _stoneItem=\"leaf_stone\" _stoneCount=\"1\" ", "", kBranchXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitUseStone() );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getPendingBranchCount() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitRest() ); // 고르는 동안 쉼터 명령은 받지 않는다
    SW_EXPECT_FALSE( fixture._pGameMode->submitEvolve( 2 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCancelEvolution() );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "fernling" ) );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitUseStone() ); // 취소한 돌은 남았다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitEvolve( 1 ) );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "fernbloom" ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitUseStone() ); // 돌이 없다

    SW_REQUIRE_TRUE( fixture._pGameMode->submitDevolve() );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "fernling" ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitDevolve() );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 보이는 야생은 사거리 안에서만 던져 잡고, 등 뒤에서 잡으면 전투 없이 파티에 들어온다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, ThrowFromBehindCatchesTheVisibleWildMonster )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_throwRange=\"5\" _fieldMonsterPosition=\"-4,0\" _fieldMonsterFacing=\"-1,0\" _backHitMultiplier=\"2\" " ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_EQUAL( 1, MonsterCollectorGameModeComponentTestAccess::getFieldMonsterCount( *fixture._pGameMode ) );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitThrowBall() );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getCaptureCount() );
    SW_EXPECT_EQUAL( 2, MonsterCollectorGameModeComponentTestAccess::getPartySize( *fixture._pGameMode ) );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getRemainingBallCount() );
    SW_EXPECT_EQUAL( 0, MonsterCollectorGameModeComponentTestAccess::getFieldMonsterCount( *fixture._pGameMode ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitThrowBall() ); // 더 던질 상대가 없다
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 결함: 상대의 쓰러진 자리를 아무도 채우지 않아 예비가 있는 트레이너전이 멈췄다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, TrainerSendsTheNextMonsterAfterAFaint )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_restPosition=\"0,0\" _useRadius=\"1\" _trainerPosition=\"0,0\" _trainerLevel=\"3\" ",
                                         "<_listTrainerFoe><item>glintbug</item><item>glintbug</item></_listTrainerFoe>" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitChallenge() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, MonsterCollectorGameModeComponentTestAccess::getFoeStandingCount( *fixture._pGameMode ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *fixture._pGameMode, kTrainerWinCountField ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 교환은 원하는 종이 앞설 때 한 번이고, 받은 개체는 교환 진화를 하며 도감에 둘 다 남는다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, TradeHandsOverALeadAndTriggersTradeEvolution )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_tradePosition=\"0,0\" _tradeWant=\"fernling\" _tradeGive=\"ambermite\" " ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getStorage().getCaughtCount() );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitTrade() );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "amberwing" ) );
    SW_EXPECT_EQUAL( 10, fixture._pGameMode->findLead()->_level );
    SW_EXPECT_EQUAL( 3, fixture._pGameMode->getStorage().getCaughtCount() ); // fernling · ambermite · amberwing
    SW_EXPECT_FALSE( fixture._pGameMode->submitTrade() );                    // 한 번뿐이고 원하는 종도 아니다
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 슬롯이 가득 차 못 배운 기술은 기다리고, 고른 슬롯을 잊고 배우며 한 번 배우면 끝난다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, ReplaceMoveForgetsTheChosenSlot )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "", "", kFullMovesXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_REQUIRE_EQUAL( 4, fixture._pGameMode->findLead()->countMoves() );
    SW_EXPECT_FALSE( fixture._pGameMode->hasPendingMove() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitReplaceMove( 2 ) ); // 기다리는 기술이 없다

    sw::test::ReflectedFieldRead::edit<vector<MonsterPendingMove>>( *fixture._pGameMode, "_listPendingMove" ).push_back( MonsterPendingMove{ hashed_string( "m5" ), 0 } );
    SW_EXPECT_TRUE( fixture._pGameMode->hasPendingMove() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitReplaceMove( MonsterInstance::kMoveSlotCount ) ); // 슬롯 밖은 거절하고 기다림은 그대로다
    SW_EXPECT_TRUE( fixture._pGameMode->hasPendingMove() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitReplaceMove( 2 ) );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_arrMove[2]._moveID == hashed_string( "m5" ) );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_arrMove[1]._moveID == hashed_string( "m2" ) );
    SW_EXPECT_FALSE( fixture._pGameMode->hasPendingMove() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitReplaceMove( 2 ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 결함: 한 레벨에 기술 둘이 막히면 앞의 것을 잃었다. 막힌 순서대로 둘 다 묻고, 앞의 것을 버리면 다음 것이 온다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, TwoBlockedMovesBothWait )
{
    // 레벨 10 에서 경험치 24 로는 오르지 않으므로 상대의 경험치를 키워 11 로 올린다(56 → 1000: 1000 × 3 / 7 = 428, 11³ = 1331).
    constexpr const utf8* kTwoBlockedXML = R"(<MonsterCollectorCatalog>
  <Move id="m1" name="M1" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m2" name="M2" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m3" name="M3" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m4" name="M4" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m5" name="M5" type="Moss" power="40" accuracy="0" pp="30"/>
  <Move id="m6" name="M6" type="Moss" power="40" accuracy="0" pp="30"/>
  <Species id="fernling" name="Fernling" types="Moss" stats="50 90 50 50 50 100"><Learn level="1" move="m1"/><Learn level="2" move="m2"/><Learn level="3" move="m3"/><Learn level="4" move="m4"/><Learn level="11" move="m5"/><Learn level="11" move="m6"/></Species>
  <Species id="glintbug" name="Glintbug" types="Spark" stats="40 30 30 30 30 30" catchRate="255" baseExp="1000"><Learn level="1" move="m1"/></Species>
  <Encounter id="glade" area="glade"><Slot species="glintbug" min="3" max="3" weight="1"/></Encounter>
</MonsterCollectorCatalog>)";

    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "", "", kTwoBlockedXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    fixture.walkToEncounter();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_REQUIRE_EQUAL( 11, fixture._pGameMode->findLead()->_level );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitReplaceMove( 0 ) );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_arrMove[0]._moveID == hashed_string( "m5" ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->hasPendingMove() );
    SW_EXPECT_TRUE( fixture._pGameMode->submitSkipMove() );
    SW_EXPECT_FALSE( fixture._pGameMode->hasPendingMove() );
    SW_EXPECT_FALSE( fixture._pGameMode->findLead()->findMoveSlot( hashed_string( "m6" ) ).has_value() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitSkipMove() );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 결함: 교환하면 지닌 물건이 사라졌다(가방도 떼는 명령도 없다). 받은 개체가 이어 든다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, TradeKeepsTheHeldItem )
{
    constexpr const utf8* kHeldItemXML = R"(<MonsterCollectorCatalog>
  <Move id="leafslap" name="Leaf Slap" type="Moss" power="40" accuracy="0" pp="30"/>
  <Trait id="berry" effect="LowHPHeal" value="4" item="true"/>
  <Species id="fernling" name="Fernling" types="Moss" stats="50 90 50 50 50 100"><Learn level="1" move="leafslap"/></Species>
  <Species id="glintbug" name="Glintbug" types="Spark" stats="40 30 30 30 30 30" catchRate="255" baseExp="56"><Learn level="1" move="leafslap"/></Species>
  <Encounter id="glade" area="glade"><Slot species="glintbug" min="3" max="3" weight="1"/></Encounter>
</MonsterCollectorCatalog>)";

    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_restPosition=\"0,0\" _useRadius=\"1\" _tradePosition=\"0,0\" _tradeWant=\"fernling\" _tradeGive=\"glintbug\" ",
                                         "<_listHeldItem><item>berry</item></_listHeldItem>", kHeldItemXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->submitGiveItem() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitTrade() );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_speciesID == hashed_string( "glintbug" ) );
    SW_EXPECT_TRUE( fixture._pGameMode->findLead()->_heldItemID == hashed_string( "berry" ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 결함: 쓰러진 자리를 채운 교체의 알림이 다음 라운드까지 밀렸다. 교체한 그 명령이 소리를 낸다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, FaintedSwitchReportsRightAway )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, "_trainerPosition=\"0,0\" _trainerLevel=\"60\" ", "<_listTrainerFoe><item>amberwing</item></_listTrainerFoe>" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    vector<MonsterInstance>& listParty = const_cast<MonsterStorage&>( fixture._pGameMode->getStorage() ).getParty();
    listParty.push_back( listParty.front() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitChallenge() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( 0 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->isAwaitingSwitch() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitSwitch( 1 ) );
    const vector<MonsterBattleEvent>& listEvent = test::ReflectedFieldRead::readReference<vector<MonsterBattleEvent>>( *fixture._pGameMode, "_listBattleEvent" );
    SW_REQUIRE_EQUAL( 1u, listEvent.size() );
    SW_EXPECT_EQUAL( MonsterBattleEvent::Type::Switched, listEvent.front()._type );
    fixture._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 전투 중의 상태를 새 디렉터에 복원하면 같은 상대 · 볼로 이어지고, 잘린 바이트는 거절해 판이 그대로다 */
SW_TEST_CASE( MonsterCollectorGameModeTest, BattleStateSurvivesARoundTrip )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    source.walkToEncounter();
    SW_REQUIRE_EQUAL( MonsterCollectorPhase::Battle, source._pGameMode->getPhase() );
    Archive state;
    source._pGameMode->writeState( state );
    vector<uint8> bytes( state.getData(), state.getData() + state.getSize() );

    MonsterCollectorGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    vector<uint8> truncated( bytes.begin(), bytes.end() - 4 );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( truncated ) );
    SW_EXPECT_EQUAL( MonsterCollectorPhase::Explore, restored._pGameMode->getPhase() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( MonsterCollectorPhase::Battle, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( MonsterCollectorGameModeComponentTestAccess::getFoeHP( *source._pGameMode ), MonsterCollectorGameModeComponentTestAccess::getFoeHP( *restored._pGameMode ) );
    SW_EXPECT_EQUAL( source._pGameMode->getPlayerX(), restored._pGameMode->getPlayerX() );
    SW_REQUIRE_TRUE( restored._pGameMode->submitBall() );
    SW_EXPECT_EQUAL( 1, restored._pGameMode->getCaptureCount() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [MonsterCollectorGameModeTest] 걸음 거리가 한 걸음을 넘는 위조 세이브는 거절해 판이 그대로다(받으면 걸음 세기가 끝나지 않던 값) */
SW_TEST_CASE( MonsterCollectorGameModeTest, ForgedStrideIsRefused )
{
    const test::ScopedScratchDomain domain;
    MonsterCollectorGameModeFixture source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    (void)source._pGameMode->submitMove( float2{ 1.0f, 0.0f } );
    source._manager.update( GameSeconds{ kCollectorFrame } );
    SW_REQUIRE_TRUE( source._pGameMode->getPlayerX() > 0.0f );
    sw::test::ReflectedFieldRead::edit<RateAccumulator>( *source._pGameMode, "_stride" )._fraction = 1.0e9f;
    Archive state;
    source._pGameMode->writeState( state );
    vector<uint8> bytes( state.getData(), state.getData() + state.getSize() );

    MonsterCollectorGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 0.0f, restored._pGameMode->getPlayerX() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

SW_TEST_FILE_END()
