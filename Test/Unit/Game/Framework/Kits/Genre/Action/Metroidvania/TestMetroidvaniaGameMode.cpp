// MetroidvaniaGameModeTest — 메트로배니아 디렉터: 명령은 판이 열린 동안만 받고, 카탈로그가 없거나 배치가 틀리면 열지 않으며, 쉬기 · 줍기 · 보스 격파로 이기고 통화를 결과 값으로 내며, 상태 바이트를 왕복하고, 죽으면 쉰 곳에서 되살아나며 죽음 상한에 닿으면 지고, 패턴 적은 걸어와 친다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestMetroidvaniaGameMode )

using namespace sw;

namespace
{
    /** @struct MetroidvaniaGameModeComponentTestAccess @brief `MetroidvaniaGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MetroidvaniaGameModeComponentTestAccess
    {
        static constexpr const utf8* kGetAbilityCount   = "getAbilityCount";
        static constexpr const utf8* kRun               = "_run";
        static constexpr const utf8* kSoul              = "_soul";
        static constexpr const utf8* kFocusCount        = "_focusCount";
        static constexpr const utf8* kPogoCount         = "_pogoCount";
        static constexpr const utf8* kParryCount        = "_parryCount";
        static constexpr const utf8* kChargedSwingCount = "_chargedSwingCount";
        static constexpr const utf8* kCarveCount        = "_carveCount";
        static constexpr const utf8* kToolHitCount      = "_toolHitCount";
        static constexpr const utf8* kThoughtCount      = "_thoughtCount";
        static constexpr const utf8* kRushRound         = "_rushRound";
        static constexpr const utf8* kRushClearCount    = "_rushClearCount";

        static int32 getAbilityCount( const MetroidvaniaGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetAbilityCount ); }
        static int32 readCount( const MetroidvaniaGameModeComponent& self, const utf8* pFieldName ) { return ReflectedFieldRead::read<int32>( self, pFieldName ); }
        /** @brief 부적 상태입니다. 열린 판에서만 읽는다. */
        static const MetroidvaniaCharmLoadout& getLoadout( const MetroidvaniaGameModeComponent& self )
        {
            return ReflectedFieldRead::readReference<optional<MetroidvaniaGameModeComponent::State>>( self, kRun )->_loadout;
        }
    };
    using DirectorAccess = MetroidvaniaGameModeComponentTestAccess;

    constexpr const utf8* kMetroidvaniaDirectorCatalogXML = R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Health maxHealth="10"/>
  <Defense><Parry><Window grade="Perfect" early="0.1" late="0.1"/></Parry><Cue type="Hit" sound="MetroidvaniaPlayerHit"/><Cue type="Parried" sound="MetroidvaniaParried"/></Defense>
  <Ability id="wings" name="Wings" flag="ability_wings"><Motor extraJumpCount="1" dash="1"/></Ability>
  <Site id="bench" area="hall" rest="true"/>
  <Pickup id="wings" area="hall" ability="wings"/>
  <Pickup id="vessel" area="hall" flaskChargeUpgrades="1"/>
  <Pickup id="notch" area="hall" notches="1"/>
  <Pickup id="draught" area="hall" flaskPotencyUpgrades="1"/>
  <Pickup id="edgeCharm" area="hall" charm="edge"/>
  <Enemy id="warden" boss="true" flag="boss_warden" currency="60"/>
</Metroidvania>)";

    // 시작 자리에 쉬는 곳 · 날개가 있고 보스가 사거리 안 오른쪽에 선다. 보스는 준비 동작이 길어 한 방 전에 쓰러진다.
    constexpr const utf8* kMetroidvaniaDirectorXML = R"(<MetroidvaniaGameModeComponent _areaDataPath="game/definitions/metroidvania/caverns.areas.xml" _startPosition="2.5,1.5" _goalFlag="boss_warden" _playerDamage="10" _playerReach="2" _bossDamageTakenScale="1" _enemyStartup="100" _swingSound="MetroidvaniaSwing" _enemyHitSound="MetroidvaniaEnemyHit" _pickupSound="MetroidvaniaPickup" _fastTravelSound="MetroidvaniaFastTravel" _wonSound="MetroidvaniaWon">
  <_arrEventSound>
    <entry key="Rested">MetroidvaniaRested</entry>
    <entry key="Died">MetroidvaniaDied</entry>
    <entry key="CorpseDropped"></entry>
    <entry key="CorpseRecovered">MetroidvaniaCorpseRecovered</entry>
    <entry key="CurrencyLost">MetroidvaniaCurrencyLost</entry>
    <entry key="FlaskUsed">MetroidvaniaFlask</entry>
    <entry key="EnemyKilled">MetroidvaniaEnemyKilled</entry>
    <entry key="BossDefeated">MetroidvaniaBossDefeated</entry>
  </_arrEventSound>
  <_listTerrainRow><item>##########</item><item>#........#</item><item>#........#</item><item>##########</item></_listTerrainRow>
  <_listEnemyPlacement><MetroidvaniaEnemyPlacement _enemyID="warden" _position="4,1.5" /></_listEnemyPlacement>
  <_listPickupPlacement><MetroidvaniaPickupPlacement _pickupID="wings" _position="2.5,1.5" /><MetroidvaniaPickupPlacement _pickupID="vessel" _position="2.5,1.5" /><MetroidvaniaPickupPlacement _pickupID="notch" _position="2.5,1.5" /><MetroidvaniaPickupPlacement _pickupID="draught" _position="2.5,1.5" /><MetroidvaniaPickupPlacement _pickupID="edgeCharm" _position="2.5,1.5" /></_listPickupPlacement>
  <_listSitePlacement><MetroidvaniaSitePlacement _siteID="bench" _position="2.5,1.5" /></_listSitePlacement>
</MetroidvaniaGameModeComponent>)";

    // 갈무리 부위가 있는 보스(brute)가 손 닿는 곁에 서고, 이길 깃발의 보스(warden)는 칼이 닿지 않는 곳에 선다 — brute 를 쓰러뜨려도 판이 끝나지 않는다.
    constexpr const utf8* kMetroidvaniaCarveCatalogXML = R"(<Enemy id="brute" boss="true" flag="boss_brute" currency="5">
    <Strike backDamageScale="1.5" backPoiseScale="2" brokenDamageScale="1.5" counterWindow="0.2" counterPoiseScale="4" hitstop="0.08" executionMarks="1" breakNeedsHeavy="true">
      <Part name="tail" zone="Back" severHealth="30" carveTable="husk_tail" carveCount="1"/>
    </Strike>
  </Enemy>)";
    constexpr const utf8* kMetroidvaniaCarveDirectorXML = R"(<MetroidvaniaGameModeComponent _areaDataPath="game/definitions/metroidvania/caverns.areas.xml" _lootDataPath="game/definitions/metroidvania/caverns.loot.xml" _startPosition="2.5,1.5" _goalFlag="boss_warden" _playerDamage="10" _playerReach="2" _bossDamageTakenScale="1" _enemyStartup="100" _swingSound="MetroidvaniaSwing" _enemyHitSound="MetroidvaniaEnemyHit" _pickupSound="MetroidvaniaPickup" _fastTravelSound="MetroidvaniaFastTravel" _wonSound="MetroidvaniaWon">
  <_arrEventSound>
    <entry key="Rested">MetroidvaniaRested</entry>
    <entry key="Died">MetroidvaniaDied</entry>
    <entry key="CorpseDropped"></entry>
    <entry key="CorpseRecovered">MetroidvaniaCorpseRecovered</entry>
    <entry key="CurrencyLost">MetroidvaniaCurrencyLost</entry>
    <entry key="FlaskUsed">MetroidvaniaFlask</entry>
    <entry key="EnemyKilled">MetroidvaniaEnemyKilled</entry>
    <entry key="BossDefeated">MetroidvaniaBossDefeated</entry>
  </_arrEventSound>
  <_listTerrainRow><item>##########</item><item>#........#</item><item>#........#</item><item>##########</item></_listTerrainRow>
  <_listEnemyPlacement><MetroidvaniaEnemyPlacement _enemyID="brute" _position="3.3,1.5" /><MetroidvaniaEnemyPlacement _enemyID="warden" _position="8,1.5" /></_listEnemyPlacement>
  <_listSitePlacement><MetroidvaniaSitePlacement _siteID="bench" _position="2.5,1.5" /></_listSitePlacement>
</MetroidvaniaGameModeComponent>)";

    // 플레이어(2.5)와 보스(6) 사이에 한 칸 두께의 벽(3..4)이 선다.
    constexpr const utf8* kMetroidvaniaThinWallDirectorXML = R"(<MetroidvaniaGameModeComponent _areaDataPath="game/definitions/metroidvania/caverns.areas.xml" _startPosition="2.5,1.5" _goalFlag="boss_warden" _playerDamage="10" _playerReach="2" _bossDamageTakenScale="1" _enemyReach="0.1" _enemyStartup="100" _swingSound="MetroidvaniaSwing" _enemyHitSound="MetroidvaniaEnemyHit" _pickupSound="MetroidvaniaPickup" _fastTravelSound="MetroidvaniaFastTravel" _wonSound="MetroidvaniaWon">
  <_arrEventSound>
    <entry key="Rested">MetroidvaniaRested</entry>
    <entry key="Died">MetroidvaniaDied</entry>
    <entry key="CorpseDropped"></entry>
    <entry key="CorpseRecovered">MetroidvaniaCorpseRecovered</entry>
    <entry key="CurrencyLost">MetroidvaniaCurrencyLost</entry>
    <entry key="FlaskUsed">MetroidvaniaFlask</entry>
    <entry key="EnemyKilled">MetroidvaniaEnemyKilled</entry>
    <entry key="BossDefeated">MetroidvaniaBossDefeated</entry>
  </_arrEventSound>
  <_listTerrainRow><item>##########</item><item>#..#.....#</item><item>#..#.....#</item><item>##########</item></_listTerrainRow>
  <_listEnemyPlacement><MetroidvaniaEnemyPlacement _enemyID="warden" _position="6,1.5" /></_listEnemyPlacement>
  <_listSitePlacement><MetroidvaniaSitePlacement _siteID="bench" _position="2.5,1.5" /></_listSitePlacement>
</MetroidvaniaGameModeComponent>)";

    constexpr float32 kMetroidvaniaGameModeFrame = 1.0f / 60.0f;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct MetroidvaniaDirectorTest
    {
        MetroidvaniaCatalog            _catalog{};
        ItemCatalog                    _items{}; ///< 부적 아이템(`MetroidvaniaCharm` 조각)
        RecordingSoundPlayer           _soundPlayer{};
        SubsystemCollection            _scope{};
        GameObjectManager              _manager{};
        MetroidvaniaGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool open( const utf8* pDirectorXML )
        {
            const bool bCatalogBound = _catalog.loadFromDetachedText( kMetroidvaniaDirectorCatalogXML, "MetroidvaniaGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const MetroidvaniaCatalog>( &_catalog );
            if ( bCatalogBound == false )
                return false;
            if ( _items.loadFromDetachedText( R"(<ItemCatalog><Item id="edge" name="Edge"><MetroidvaniaCharm cost="1"/></Item></ItemCatalog>)", "MetroidvaniaGameModeTest" ) == false || _scope.registerBorrowed<const ItemCatalog>( &_items ) == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<MetroidvaniaGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *MetroidvaniaGameModeComponent::StaticType(), pDirectorXML ).isRead();
        }

        void run( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kMetroidvaniaGameModeFrame } );
            }
        }
    };
} // namespace

/** @brief [MetroidvaniaGameModeTest] 판이 열리기 전의 입력 명령은 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, InputBeforeTheGameOpensIsRefused )
{
    GameObjectManager              manager;
    MetroidvaniaGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MetroidvaniaGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( MetroidvaniaPlayerCommand{} ) );
    SW_EXPECT_FALSE( pGameMode->findCurrency().has_value() ); // 열리기 전의 감시 값은 비어 있다(0 이 아니다)
}

/** @brief [MetroidvaniaGameModeTest] 판이 열리기 전의 상태 쓰기는 빈 규칙 상태를 역참조하지 않고 아무것도 싣지 않는다(기반 `GameModeComponent::serializeState` 가 막는다) */
SW_TEST_CASE( MetroidvaniaGameModeTest, WriteBeforeTheGameOpensStoresNothing )
{
    GameObjectManager              manager;
    MetroidvaniaGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MetroidvaniaGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    Archive written;
    pGameMode->writeState( written );
    SW_EXPECT_TRUE( written.isOk() );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( written.getSize() ) );
}

/** @brief [MetroidvaniaGameModeTest] 규칙 카탈로그가 범위에 없으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, GameWithoutTheCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.BoundCatalogMissing" );
    GameObjectManager              manager;
    MetroidvaniaGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MetroidvaniaGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pGameMode, *MetroidvaniaGameModeComponent::StaticType(), kMetroidvaniaDirectorXML ).isRead() ); // 카탈로그만 빠진 디렉터
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 이길 깃발이 빈 씬은 판을 열지 않는다(배치는 종과 자리가 한 줄이라 길이가 어긋날 수 없다) */
SW_TEST_CASE( MetroidvaniaGameModeTest, EmptyGoalFlagDoesNotOpen )
{
    SW_EXPECT_LOG( "Metroidvania.GoalFlagMissing" );
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( R"(<MetroidvaniaGameModeComponent _areaDataPath="game/definitions/metroidvania/caverns.areas.xml" _goalFlag="" _swingSound="MetroidvaniaSwing" _enemyHitSound="MetroidvaniaEnemyHit" _pickupSound="MetroidvaniaPickup" _fastTravelSound="MetroidvaniaFastTravel" _wonSound="MetroidvaniaWon">
  <_arrEventSound>
    <entry key="Rested">MetroidvaniaRested</entry>
    <entry key="Died">MetroidvaniaDied</entry>
    <entry key="CorpseDropped"></entry>
    <entry key="CorpseRecovered">MetroidvaniaCorpseRecovered</entry>
    <entry key="CurrencyLost">MetroidvaniaCurrencyLost</entry>
    <entry key="FlaskUsed">MetroidvaniaFlask</entry>
    <entry key="EnemyKilled">MetroidvaniaEnemyKilled</entry>
    <entry key="BossDefeated">MetroidvaniaBossDefeated</entry>
  </_arrEventSound>
</MetroidvaniaGameModeComponent>)" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_EXPECT_FALSE( test._pGameMode->isStarted() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 시작 자리의 날개를 줍고, 쉬고, 앞의 보스를 한 번 베어 이기면 통화가 결과 값이 된다. 이기기 전의 상태 바이트는 같은 판으로 되살아난다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, RestPickupAndBossWinTheGame )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, MetroidvaniaGameModeComponentTestAccess::getAbilityCount( *test._pGameMode ) ); // 시작 자리의 날개
    SW_EXPECT_EQUAL( 1, test._pGameMode->getAreaGraph().getVisitedCount() );
    SW_EXPECT_FALSE( test._pGameMode->isPickupLeft( 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 0 ) );

    MetroidvaniaPlayerCommand use;
    use.press( MetroidvaniaPress::Use );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) );
    test.run( 3 );
    SW_EXPECT_TRUE( test._pGameMode->getRespawnState().getRespawnSite() == hashed_string( "bench" ) );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, MetroidvaniaGameModeComponentTestAccess::getAbilityCount( *test._pGameMode ) );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getAreaGraph().getVisitedCount() );
    SW_EXPECT_TRUE( test._pGameMode->getRespawnState().getRespawnSite() == hashed_string( "bench" ) );
    Archive rewritten;
    test._pGameMode->writeState( rewritten );
    SW_EXPECT_EQUAL( written.getSize(), rewritten.getSize() );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_EXPECT_FALSE( test._pGameMode->isEnemyAlive( 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Win );
    SW_EXPECT_FALSE( test._pGameMode->isAcceptingInput() );
    vector<MinigameResultValue> listValue;
    test._pGameMode->getOwner().findInterface<IMinigameResultSource>()->collectMinigameResult( listValue ); // 판 결과는 디렉터의 포트를 거쳐 모은다
    SW_REQUIRE_EQUAL( size_t( 1 ), listValue.size() );
    SW_EXPECT_EQUAL( int64{ 60 }, listValue[0]._amount );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 줍는 것이 물약 충전 · 회복량 · 슬롯을 올리고 부적을 끼며, 부적은 쉬는 곳 곁에서만 한 키로 벗고 낀다. 능력은 상태를 되살려도 플래그에서 돌아온다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, PickupsUpgradeTheRunAndCharmsToggleAtTheBench )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    const MetroidvaniaRules& rules = test._catalog.getRules();
    SW_EXPECT_EQUAL( rules._flaskCharges + 1, test._pGameMode->getRespawnState().getFlaskMaxCharges() );
    SW_EXPECT_NEAR( rules._flaskHeal + rules._flaskHealPerUpgrade, test._pGameMode->getRespawnState().computeFlaskHeal(), 0.01f );
    SW_EXPECT_EQUAL( rules._charmNotches + 1, DirectorAccess::getLoadout( *test._pGameMode ).getNotchCount() );
    SW_EXPECT_EQUAL( size_t( 1 ), DirectorAccess::getLoadout( *test._pGameMode ).getEquipped().size() );
    SW_EXPECT_NEAR( 1.0f, test._pGameMode->getMapState().computeCollectionRatio(), 0.01f ); // 다섯 줍는 것이 모두 시작 자리다

    MetroidvaniaPlayerCommand charm;
    charm.press( MetroidvaniaPress::Charm );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( charm ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( size_t( 0 ), DirectorAccess::getLoadout( *test._pGameMode ).getEquipped().size() );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( charm ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( size_t( 1 ), DirectorAccess::getLoadout( *test._pGameMode ).getEquipped().size() );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, MetroidvaniaGameModeComponentTestAccess::getAbilityCount( *test._pGameMode ) ); // 날개는 플래그에서 되살아난다
    SW_EXPECT_EQUAL( rules._charmNotches + 1, DirectorAccess::getLoadout( *test._pGameMode ).getNotchCount() );
    SW_EXPECT_EQUAL( size_t( 1 ), DirectorAccess::getLoadout( *test._pGameMode ).getEquipped().size() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 공중에서 아래를 누르고 치면 발밑의 적을 치고 튀어 오르며 영혼이 찬다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, DownSlashBouncesOffTheEnemy )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 3 ); // 바닥에 선다

    MetroidvaniaPlayerCommand jump;
    jump.press( MetroidvaniaPress::Jump );
    jump._bJumpHeld    = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( jump ) );
    test.run( 10 );
    SW_REQUIRE_TRUE( test._pGameMode->getMotor().isGrounded() == false );

    MetroidvaniaPlayerCommand slash;
    slash._move           = float2{ 0.0f, -1.0f };
    slash.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( slash ) );
    // 튀어 오른 걸음에서 멈춘다 — 방이 낮아 다음 걸음은 천장에 닿아 위 속도가 0 이 된다.
    for ( int32 frame = 0; frame < 3 && DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kPogoCount ) == 0; ++frame )
    {
        test.run( 1 );
    }
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kPogoCount ) );
    SW_EXPECT_TRUE( test._pGameMode->getMotor().getVelocity()._y > 0.0f );
    SW_EXPECT_EQUAL( test._catalog.getRules()._soulPerHit, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kSoul ) );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 문장의 도구는 바라보는 쪽 적을 맞히고 수가 줄며, 속마음은 곁의 적에게서 듣고 잠시 뒤 지워진다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, CrestToolHitsAheadAndListeningReadsAThought )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "boss=\"true\"" ), "thought=\"the bell\" " );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), "<Crest id=\"wanderer\" tool=\"needle\"/><Tool id=\"needle\" damage=\"1\" range=\"30\" ammo=\"2\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 2, test._pGameMode->getToolAmmo() );
    test.run( 2 );

    MetroidvaniaPlayerCommand command;
    command.press( MetroidvaniaPress::Tool );
    command.press( MetroidvaniaPress::Listen );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( command ) );
    test.run( 10 ); // 1.5 m 를 14 m/s 로 날아간다
    SW_EXPECT_EQUAL( 1, test._pGameMode->getToolAmmo() );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getInk()._count );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kThoughtCount ) );
    SW_EXPECT_TRUE( test._pGameMode->getThought() == "the bell" );
    test.run( 200 ); // 3 초가 지나면 글이 지워진다
    SW_EXPECT_TRUE( test._pGameMode->getThought().empty() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 던진 도구는 날아가는 중에 상태를 되살려도 마저 날아가 맞히고, 반대쪽으로 던지면 벽에서 사라진다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, ThrownToolFliesSurvivesRestoreAndStopsAtWalls )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), "<Crest id=\"wanderer\" tool=\"needle\"/><Tool id=\"needle\" damage=\"1\" range=\"30\" ammo=\"2\" speed=\"6\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand throwCommand;
    throwCommand.press( MetroidvaniaPress::Tool );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( throwCommand ) );
    test.run( 2 );
    SW_EXPECT_EQUAL( size_t( 1 ), test._pGameMode->getTools().size() );
    SW_EXPECT_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( size_t( 1 ), test._pGameMode->getTools().size() );
    test.run( 30 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) );
    SW_EXPECT_EQUAL( size_t( 0 ), test._pGameMode->getTools().size() );

    throwCommand._move = float2{ -1.0f, 0.0f }; // 왼쪽을 보고 던진다
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( throwCommand ) );
    test.run( 1 );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( MetroidvaniaPlayerCommand{} ) );
    test.run( 40 ); // 사거리(30 m)보다 훨씬 앞에서 벽에 닿는다
    SW_EXPECT_EQUAL( size_t( 0 ), test._pGameMode->getTools().size() );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 한 걸음에 칸보다 멀리 가는 도구도 사이의 얇은 벽에서 멈춘다. 결함: 걸음 끝 칸만 보아 벽을 건너뛰고 너머의 적을 맞혔다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, FastToolStopsAtTheThinWall )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaThinWallDirectorXML ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), "<Crest id=\"wanderer\" tool=\"bolt\"/><Tool id=\"bolt\" damage=\"1\" range=\"30\" ammo=\"1\" speed=\"120\"/>" ); // 걸음마다 2 m
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand throwCommand;
    throwCommand.press( MetroidvaniaPress::Tool );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( throwCommand ) );
    test.run( 10 );
    SW_EXPECT_EQUAL( size_t( 0 ), test._pGameMode->getTools().size() );
    SW_EXPECT_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) ); // 벽 너머의 적에 닿지 않았다
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 돌아오는 원반은 가는 길과 오는 길에 한 번씩 벤다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, ReturningToolHitsTheSameEnemyTwice )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ),
                       "<Crest id=\"wanderer\" tool=\"disc\"/><Tool id=\"disc\" damage=\"1\" range=\"3\" ammo=\"1\" speed=\"10\" returns=\"true\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand throwCommand;
    throwCommand.press( MetroidvaniaPress::Tool );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( throwCommand ) );
    test.run( 60 );
    SW_EXPECT_EQUAL( 2, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kToolHitCount ) );
    SW_EXPECT_EQUAL( size_t( 0 ), test._pGameMode->getTools().size() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 연속 도전은 놓인 적을 빼고 판마다 상대를 세우며, 도는 중의 상태를 되살릴 수 있고, 상대를 쓰러뜨려도 보스 플래그 · 통화가 생기지 않고 보상만 받는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, BossRushRunsRoundsWithoutWinningTheGame )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.replace( directorXML.find( "_siteID=\"bench\"" ), string( "_siteID=\"bench\"" ).size(), "_siteID=\"altar\"" );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ),
                       "<Site id=\"altar\" area=\"hall\" rush=\"trial\"/><Rush id=\"trial\" reward=\"20\"><Round enemy=\"warden\"/><Round enemy=\"warden\" heal=\"true\"/></Rush>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand use;
    use.press( MetroidvaniaPress::Use );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) );
    test.run( 3 );
    SW_REQUIRE_EQUAL( size_t( 2 ), test._pGameMode->getEnemies().size() );
    SW_EXPECT_FALSE( test._pGameMode->isEnemyAlive( 0 ) ); // 놓인 적은 빠진다
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 1 ) );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), test._pGameMode->getEnemies().size() );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 1 ) );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 30 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kRushRound ) );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 1 ) ); // 둘째 판의 상대
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kRushClearCount ) );
    SW_EXPECT_EQUAL( 20, test._pGameMode->getCurrency() ); // 상대의 통화(60)는 없고 보상만
    SW_EXPECT_EQUAL( size_t( 1 ), test._pGameMode->getEnemies().size() );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() != MatchResult::Win );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 문장의 배율(피해 · 간격)이 칼에 붙고, 공중 집중을 허락하는 문장은 떠 있는 채로 회복한다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, CrestScalesTheSwingAndAllowsAirFocus )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ),
                       "<Rules soulPerHit=\"50\" focusCost=\"33\" focusTime=\"0.1\"/><Crest id=\"reaper\" damageScale=\"0.5\" intervalScale=\"10\" airFocus=\"true\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 3 );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 30 );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) ); // 간격 10 배라 아직 칠 수 없다
    test.run( 3 );
    SW_EXPECT_NEAR( 5.0f, test._pGameMode->getEnemies()[0]._duelist.getHealthStateMachine().getHealth(), 0.01f );

    MetroidvaniaPlayerCommand jump;
    jump.press( MetroidvaniaPress::Jump );
    jump._bJumpHeld    = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( jump ) );
    test.run( 3 );
    SW_REQUIRE_TRUE( test._pGameMode->getMotor().isGrounded() == false );
    MetroidvaniaPlayerCommand focus;
    focus._bFocusHeld = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( focus ) );
    test.run( 12 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 보스에게 맞아 죽으면 기다린 뒤 쉰 곳에서 되살아나고 보스는 그대로 서 있다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, DeathReturnsToTheRestedSite )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( test._pGameMode, *MetroidvaniaGameModeComponent::StaticType(), R"(<MetroidvaniaGameModeComponent _enemyStartup="0.1" _bossDamage="1000" _respawnDelayDuration="0.2" _swingSound="MetroidvaniaSwing" _enemyHitSound="MetroidvaniaEnemyHit" _pickupSound="MetroidvaniaPickup" _fastTravelSound="MetroidvaniaFastTravel" _wonSound="MetroidvaniaWon">
  <_arrEventSound>
    <entry key="Rested">MetroidvaniaRested</entry>
    <entry key="Died">MetroidvaniaDied</entry>
    <entry key="CorpseDropped"></entry>
    <entry key="CorpseRecovered">MetroidvaniaCorpseRecovered</entry>
    <entry key="CurrencyLost">MetroidvaniaCurrencyLost</entry>
    <entry key="FlaskUsed">MetroidvaniaFlask</entry>
    <entry key="EnemyKilled">MetroidvaniaEnemyKilled</entry>
    <entry key="BossDefeated">MetroidvaniaBossDefeated</entry>
  </_arrEventSound>
</MetroidvaniaGameModeComponent>)" )
                         .isRead() );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    MetroidvaniaPlayerCommand use;
    use.press( MetroidvaniaPress::Use );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) );
    test.run( 2 );
    for ( int32 frame = 0; frame < 60 && test._pGameMode->getPhase() != MetroidvaniaPhase::Dead; ++frame )
    {
        test.run( 1 );
    }
    SW_REQUIRE_TRUE( test._pGameMode->getPhase() == MetroidvaniaPhase::Dead );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 0 ) );
    SW_EXPECT_FALSE( test._pGameMode->findDeathsLeft().has_value() ); // 상한이 없는 규칙이다
    for ( int32 frame = 0; frame < 60 && test._pGameMode->getPhase() == MetroidvaniaPhase::Dead; ++frame )
    {
        test.run( 1 );
    }
    SW_EXPECT_TRUE( test._pGameMode->getPhase() == MetroidvaniaPhase::Explore );
    SW_EXPECT_NEAR( 2.5f, test._pGameMode->getMotor().getPosition()._x, 0.05f );
    SW_EXPECT_EQUAL( 10.0f, test._pGameMode->getPlayer().getHealthStateMachine().getHealth() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 규칙의 죽음 상한(`deathLimit`)에 닿기 전에는 되살아나고, 닿으면 기다린 뒤 판을 진다. 센 수는 상태를 되살려도 남는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, DeathLimitLosesTheGame )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_respawnDelayDuration=\"0.2\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), "<Rules deathLimit=\"2\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 2, test._pGameMode->findDeathsLeft().value_or( -1 ) );

    SW_REQUIRE_TRUE( test._pGameMode->killPlayer() );
    test.run( 20 );
    SW_REQUIRE_TRUE( test._pGameMode->getPhase() == MetroidvaniaPhase::Explore );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Ongoing );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, test._pGameMode->findDeathsLeft().value_or( -1 ) );

    SW_REQUIRE_TRUE( test._pGameMode->killPlayer() );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Ongoing ); // 죽음 알림이 먼저다
    test.run( 20 );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Lose );
    SW_EXPECT_EQUAL( 0, test._pGameMode->findDeathsLeft().value_or( -1 ) );
    SW_EXPECT_FALSE( test._pGameMode->isAcceptingInput() );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 패턴 적은 걸어와 닿는 거리에서 준비 동작을 시작하고, 걷던 자리와 단계는 상태를 되살려도 남으며, 체력이 반 아래면 다음 단계로 간다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, PatternEnemyWalksInAttacksAndChangesPhase )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.replace( directorXML.find( "_position=\"4,1.5\"" ), string( "_position=\"4,1.5\"" ).size(), "_position=\"7.5,1.5\"" );
    directorXML.replace( directorXML.find( "_playerDamage=\"10\"" ), string( "_playerDamage=\"10\"" ).size(), "_playerDamage=\"6\" _bossDamage=\"1\"" );
    directorXML.replace( directorXML.find( "_enemyStartup=\"100\"" ), string( "_enemyStartup=\"100\"" ).size(), "_enemyStartup=\"0.2\"" );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "boss=\"true\"" ), "pattern=\"keeper\" moveSpeed=\"3\" " );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), R"(<Pattern id="keeper" start="stride"><State id="stride" moveX="1" near="1.5" onNear="cut"/><State id="cut" attack="true" frames="30" next="stride"/><State id="retreat" moveX="-1"/><Phase below="0.5" start="retreat"/></Pattern>)" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 30 );
    const float32 walkedX = test._pGameMode->getEnemies()[0]._position._x;
    SW_EXPECT_TRUE( walkedX < 6.5f ); // 0.5 초에 1.5 m
    SW_EXPECT_FALSE( test._pGameMode->getEnemies()[0]._startup.isActive() );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_NEAR( walkedX, test._pGameMode->getEnemies()[0]._position._x, 0.001f );

    for ( int32 frame = 0; frame < 120 && test._pGameMode->getEnemies()[0]._startup.isActive() == false; ++frame )
    {
        test.run( 1 );
    }
    SW_REQUIRE_TRUE( test._pGameMode->getEnemies()[0]._startup.isActive() );
    const float32 cutX = test._pGameMode->getEnemies()[0]._position._x;
    SW_EXPECT_TRUE( cutX - test._pGameMode->getMotor().getPosition()._x <= 1.5f );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getEnemyCue()._count ); // 예고 효과는 준비 동작마다 한 번, 그 적의 자리다
    SW_EXPECT_NEAR( cutX, test._pGameMode->getEnemyCue()._position._x, 0.001f );
    test.run( 20 );
    SW_EXPECT_NEAR( 9.0f, test._pGameMode->getPlayer().getHealthStateMachine().getHealth(), 0.01f );
    SW_EXPECT_EQUAL( 0, test._pGameMode->getEnemies()[0]._brain->getPhaseCount() );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 10 );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getEnemies()[0]._brain->getPhaseCount() );
    test.run( 200 ); // 벽(x 9)까지 물러나 멈춘다
    const float32 backX = test._pGameMode->getEnemies()[0]._position._x;
    SW_EXPECT_TRUE( backX > cutX + 2.0f );
    SW_EXPECT_TRUE( backX < 9.0f );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 다가가는 패턴 적은 플레이어와 x 가 같아지면(머리 위에 서도 같다) 그 자리에 선다. 결함: 한 걸음 지나쳤다가 돌아서기를 되풀이해 떨었다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, PatternEnemyStandsStillUnderThePlayer )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.replace( directorXML.find( "_position=\"4,1.5\"" ), string( "_position=\"4,1.5\"" ).size(), "_position=\"7.5,1.5\"" );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "boss=\"true\"" ), "pattern=\"walker\" moveSpeed=\"3\" " );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), R"(<Pattern id="walker" start="walk"><State id="walk" moveX="1"/></Pattern>)" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 150 ); // 5 m 를 3 m/s 로 — 100 걸음이면 닿는다
    const float32 reachedX      = test._pGameMode->getEnemies()[0]._position._x;
    const float32 reachedFacing = test._pGameMode->getEnemies()[0]._facing;
    SW_EXPECT_NEAR( test._pGameMode->getMotor().getPosition()._x, reachedX, 0.001f );
    for ( int32 frame = 0; frame < 2; ++frame )
    {
        test.run( 1 );
        SW_EXPECT_NEAR( reachedX, test._pGameMode->getEnemies()[0]._position._x, 0.001f );
        SW_EXPECT_EQUAL( reachedFacing, test._pGameMode->getEnemies()[0]._facing );
    }
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 죽으면 모으던 집중이 끊긴다. 결함: 집중을 누른 채 죽으면 모은 시간이 남아 되살아난 뒤 이어서 채웠다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, DeathCutsTheFocusInProgress )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_respawnDelayDuration=\"0.2\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), "<Rules soulPerHit=\"50\" focusCost=\"33\" focusTime=\"1\"/><Crest id=\"reaper\" damageScale=\"0.5\" intervalScale=\"10\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 3 );

    MetroidvaniaPlayerCommand attack; // 한 번 베어 영혼을 모은다(문장의 반 피해라 보스는 선다)
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    MetroidvaniaPlayerCommand focus;
    focus._bFocusHeld = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( focus ) );
    test.run( 30 ); // 1 초 가운데 반
    SW_REQUIRE_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );

    SW_REQUIRE_TRUE( test._pGameMode->killPlayer() );
    for ( int32 frame = 0; frame < 60 && test._pGameMode->getPhase() == MetroidvaniaPhase::Dead; ++frame )
    {
        test.run( 1 );
    }
    SW_REQUIRE_TRUE( test._pGameMode->getPhase() == MetroidvaniaPhase::Explore );
    test.run( 40 ); // 누른 채 0.67 초 — 죽기 전의 반이 남았으면 여기서 찬다
    SW_EXPECT_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );
    test.run( 45 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );
    test._manager.endPlay();
}

/**
 * @brief [MetroidvaniaGameModeTest] 쓰러뜨린 보스의 주검에서 갈무리한 부위는 쉬어도 돌아오지 않는다.
 *        결함: 쉬거나 죽을 때 적을 모두 새로 세워 처치 기록이 남는 보스의 갈무리 횟수까지 처음 값이 됐고, 쉴 때마다 다시 갈무리했다
 */
SW_TEST_CASE( MetroidvaniaGameModeTest, CarvedBossStaysCarvedAfterRest )
{
    sw::test::TestRunner::declareTestFlags( { "boss_brute" } );
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaCarveDirectorXML ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ), kMetroidvaniaCarveCatalogXML );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_REQUIRE_TRUE( test._pGameMode->isEnemyAlive( 0 ) == false );
    SW_REQUIRE_TRUE( test._pGameMode->getMatchResult() == MatchResult::Ongoing );

    // 쓰기: 갈무리할 것이 있으면 갈무리하고, 없으면 곁의 쉬는 곳에서 쉰다.
    MetroidvaniaPlayerCommand use;
    use.press( MetroidvaniaPress::Use );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) );
    test.run( 3 );
    SW_REQUIRE_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kCarveCount ) );
    SW_EXPECT_TRUE( test._pGameMode->getRespawnState().getRespawnSite().empty() ); // 갈무리한 걸음은 쉬지 않는다

    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) );
    test.run( 3 );
    SW_REQUIRE_TRUE( test._pGameMode->getRespawnState().getRespawnSite() == hashed_string( "bench" ) );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kCarveCount ) );

    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( use ) ); // 쉰 뒤의 주검
    test.run( 3 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kCarveCount ) );
    SW_EXPECT_FALSE( test._pGameMode->isEnemyAlive( 0 ) );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 대시 쿨다운 중에 다시 누른 대시는 몸이 거절하므로 스태미나도 쓰지 않는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, RefusedDashKeepsStamina )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 ); // 시작 자리의 픽업(대시 능력)을 먼저 줍는다
    const float32 full = test._pGameMode->getPlayer().getStamina().getValue();

    MetroidvaniaPlayerCommand dash;
    dash.press( MetroidvaniaPress::Dash );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( dash ) );
    test.run( 3 );
    const float32 afterFirst = test._pGameMode->getPlayer().getStamina().getValue();
    SW_REQUIRE_TRUE( afterFirst < full - 1.0f ); // 첫 대시는 스태미나를 쓴다

    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( dash ) ); // 쿨다운(지속 0.15 + 0.3 초) 안
    test.run( 3 );
    SW_EXPECT_TRUE( test._pGameMode->getPlayer().getStamina().getValue() > afterFirst - 1.0f );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 강공은 누르는 동안 모으고 떼는 순간 치며, 다 모았을 때만 차지 수를 센다. 약공이 못 무너뜨리는 자세를 강공이 무너뜨린다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, ChargedHeavyAttackSwingsOnReleaseAndBreaksPosture )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.replace( directorXML.find( "_playerDamage=\"10\"" ), string( "_playerDamage=\"10\"" ).size(), "_playerDamage=\"1\" _playerPoiseDamage=\"100\"" );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.replace( catalogXML.find( "maxHealth=\"10\"" ), string( "maxHealth=\"10\"" ).size(), "maxHealth=\"10\" poiseMax=\"40\" poiseBreakDuration=\"5\"" );
    const size_t enemyEnd = catalogXML.find( "/>", catalogXML.find( "boss=\"true\"" ) );
    catalogXML.replace( enemyEnd, 2, "><Strike breakNeedsHeavy=\"true\" executionMarks=\"1\"/></Enemy>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand light;
    light.press( MetroidvaniaPress::Attack );
    for ( int32 swing = 0; swing < 2; ++swing )
    {
        SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( light ) );
        test.run( 30 );
    }
    SW_EXPECT_FALSE( test._pGameMode->getEnemies()[0]._duelist.getHealthStateMachine().isPoiseBroken() );

    MetroidvaniaPlayerCommand heavy;
    heavy._bHeavyHeld = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( heavy ) );
    test.run( 60 );
    SW_EXPECT_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kChargedSwingCount ) ); // 아직 쥐고 있다
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( MetroidvaniaPlayerCommand{} ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kChargedSwingCount ) );
    SW_EXPECT_TRUE( test._pGameMode->getEnemies()[0]._duelist.getHealthStateMachine().isPoiseBroken() );

    // 무너진 적을 다시 치면 일격 처치이고, 처치 효과의 자리는 그 적이다
    SW_EXPECT_EQUAL( 0, test._pGameMode->getExecution()._count );
    const float32 enemyX = test._pGameMode->getEnemies()[0]._position._x;
    test.run( 30 );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( light ) );
    test.run( 10 );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getExecution()._count );
    SW_EXPECT_NEAR( enemyX, test._pGameMode->getExecution()._position._x, 0.001f );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 가드하는 적(`guard`)은 준비 동작이 없는 동안 막아 한 방에 쓰러지지 않는다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, GuardingEnemyBlocksTheSwing )
{
    MetroidvaniaDirectorTest test;
    string directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " ); // 닿지 않아 준비 동작이 없다
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string guardCatalogXML( kMetroidvaniaDirectorCatalogXML );
    guardCatalogXML.insert( guardCatalogXML.find( "boss=\"true\"" ), "guard=\"true\" " );
    guardCatalogXML.insert( guardCatalogXML.find( "<Cue " ), "<Cue type=\"Blocked\" sound=\"MetroidvaniaBlocked\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( guardCatalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_EXPECT_TRUE( test._pGameMode->isEnemyAlive( 0 ) );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "MetroidvaniaBlocked" ) ); // 빗나간 것이 아니라 막았다
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 패리당한 가드 적은 경직 동안 막지 않아 다음 타격이 들어간다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, ParriedGuardingEnemyIsStaggeredAndCannotBlock )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.replace( directorXML.find( "_enemyStartup=\"100\"" ), string( "_enemyStartup=\"100\"" ).size(), "_enemyStartup=\"0.5\"" );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "boss=\"true\"" ), "guard=\"true\" " );
    catalogXML.insert( catalogXML.find( "><Parry>" ), " parryStagger=\"1.6\"" );
    catalogXML.insert( catalogXML.find( "<Cue " ), "<Cue type=\"Blocked\" sound=\"MetroidvaniaBlocked\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );

    const auto isAboutToHit = [&test]()
    {
        const Countdown& startup = test._pGameMode->getEnemies()[0]._startup;
        return startup.isActive() && startup.getRemaining() <= 0.05f;
    };
    for ( int32 frame = 0; frame < 120 && isAboutToHit() == false; ++frame )
    {
        test.run( 1 );
    }
    SW_REQUIRE_TRUE( isAboutToHit() );
    MetroidvaniaPlayerCommand parry;
    parry.press( MetroidvaniaPress::Parry );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( parry ) );
    for ( int32 frame = 0; frame < 30 && DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kParryCount ) == 0; ++frame )
    {
        test.run( 1 );
    }
    SW_REQUIRE_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kParryCount ) );
    test.run( 10 ); // 바로 다음 걸음은 준비 동작 때 내린 가드가 남아 있어 옛 코드도 맞는다

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( 0, test._soundPlayer.countPosted( "MetroidvaniaBlocked" ) );
    SW_EXPECT_FALSE( test._pGameMode->isEnemyAlive( 0 ) );
    test._manager.endPlay();
}

/** @brief [MetroidvaniaGameModeTest] 적의 가드가 깨질 때는 플레이어 피격음이 아니라 적 피격음을 낸다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, EnemyGuardBreakPlaysTheEnemyHitSound )
{
    MetroidvaniaDirectorTest test;
    string                   directorXML( kMetroidvaniaDirectorXML );
    directorXML.insert( directorXML.find( "_enemyStartup=" ), "_enemyReach=\"0.1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "boss=\"true\"" ), "guard=\"true\" " );
    catalogXML.insert( catalogXML.find( "><Parry>" ), " guardCost=\"1000\"" );
    catalogXML.insert( catalogXML.find( "<Cue " ), "<Cue type=\"GuardBroken\" sound=\"MetroidvaniaPlayerHit\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 2 );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 3 );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "MetroidvaniaEnemyHit" ) );
    SW_EXPECT_EQUAL( 0, test._soundPlayer.countPosted( "MetroidvaniaPlayerHit" ) );
    test._manager.endPlay();
}

/**
 * @brief [MetroidvaniaGameModeTest] 누름은 칸 하나(`_presses`)에 모인다 — 앞 입력의 쓰이지 않은 누름은 새 입력에 합쳐지고, 비우면 누름만 사라지고 든 상태는 남는다
 * @details 앞에는 누름 11 개가 칸 하나씩이라 누름을 더할 때 칸 · 합치기 줄 · 걸음 뒤의 든 상태 복사를 따로 고쳤다. 합치기 줄을 빠뜨린 누름은 걸음 사이에서 사라진다.
 */
SW_TEST_CASE( MetroidvaniaGameModeTest, PressesMergeAndClearAsOneField )
{
    MetroidvaniaPlayerCommand queued;
    queued.press( MetroidvaniaPress::Attack );
    queued._bJumpHeld = SW_TRUE;
    MetroidvaniaPlayerCommand latest;
    latest.press( MetroidvaniaPress::Listen );
    latest._bFocusHeld = SW_TRUE;
    latest.mergeQueuedPresses( queued );
    SW_EXPECT_TRUE( latest.hasPress( MetroidvaniaPress::Attack ) );
    SW_EXPECT_TRUE( latest.hasPress( MetroidvaniaPress::Listen ) );
    SW_EXPECT_FALSE( latest.hasPress( MetroidvaniaPress::Dash ) );
    SW_EXPECT_TRUE( latest._bJumpHeld == SW_FALSE ); // 든 상태는 새 입력이 이긴다

    latest.clearPresses();
    SW_EXPECT_EQUAL( MetroidvaniaPress::None, latest._presses );
    SW_EXPECT_TRUE( latest._bFocusHeld == SW_TRUE );
}
/** @brief [MetroidvaniaGameModeTest] 공중 집중을 허락하지 않는 문장은 떠 있는 동안 회복하지 않고, 누른 채 땅에 내려서야 회복한다 */
SW_TEST_CASE( MetroidvaniaGameModeTest, FocusWithoutAirFocusWaitsForTheGround )
{
    MetroidvaniaDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMetroidvaniaDirectorXML ) );
    string catalogXML( kMetroidvaniaDirectorCatalogXML );
    catalogXML.insert( catalogXML.find( "</Metroidvania>" ),
                       "<Rules soulPerHit=\"50\" focusCost=\"33\" focusTime=\"0.1\"/><Crest id=\"wanderer\" damageScale=\"0.5\"/>" );
    SW_REQUIRE_TRUE( test._catalog.loadFromDetachedText( catalogXML, "MetroidvaniaGameModeTest" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test.run( 3 );

    MetroidvaniaPlayerCommand attack;
    attack.press( MetroidvaniaPress::Attack );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( attack ) );
    test.run( 30 );
    MetroidvaniaPlayerCommand jump;
    jump.press( MetroidvaniaPress::Jump );
    jump._bJumpHeld = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( jump ) );
    test.run( 3 );
    MetroidvaniaPlayerCommand focus;
    focus._bFocusHeld = SW_TRUE;
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( focus ) );
    for ( int32 frame = 0; frame < 60 && test._pGameMode->getMotor().isGrounded() == false; ++frame )
    {
        test.run( 1 );
    }
    SW_EXPECT_EQUAL( 0, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );
    SW_REQUIRE_TRUE( test._pGameMode->getMotor().isGrounded() );
    test.run( 12 );
    SW_EXPECT_EQUAL( 1, DirectorAccess::readCount( *test._pGameMode, DirectorAccess::kFocusCount ) );
    test._manager.endPlay();
}

SW_TEST_FILE_END()
