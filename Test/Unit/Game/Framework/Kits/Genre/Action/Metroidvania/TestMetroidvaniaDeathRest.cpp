#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCombatant.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaRespawnState.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMetroidvaniaDeathRest )

// MetroidvaniaDeathRestTest — 죽음과 휴식: 쉬기, 시체 떨어뜨리기 · 되찾기 · 영구 손실, 물약, 처치와 보스, 왕복. 결함: NaN 시체 위치(어디서든 되찾음) · 쉬는 곳이 아닌 되살아날 지점 · 겹친 처치 위치를 받았다.
// MetroidvaniaDuelistTest — 맞붙기: 패리 창 경계, 막기 · 가드 붕괴, 강인도, 반격 배율, 왕복. 결함: 음수 피해가 가드를 깨고 NaN 피해가 스태미나를 NaN 으로 만들었다 · NaN 표지 값의 상태를 받았다. 키트 Game_Metroidvania(nogpu).

namespace
{
    constexpr const utf8* kKillListField     = "_listKill"; ///< `MetroidvaniaRespawnState` 의 `PROPERTY( RuntimeState )` 칸
    constexpr const utf8* kLostCurrencyField = "_lostCurrency";

    size_t countKills( const sw::MetroidvaniaRespawnState& state )
    { return sw::test::ReflectedFieldRead::readReference<sw::vector<sw::MetroidvaniaKillRecord>>( state, kKillListField ).size(); }
    int32 getLostCurrency( const sw::MetroidvaniaRespawnState& state )
    { return sw::test::ReflectedFieldRead::read<int32>( state, kLostCurrencyField ); }
    bool isRiposteReady( const sw::MetroidvaniaCombatant& duelist )
    { return duelist.getDefense().isRiposteReady(); }
    bool isGuarding( const sw::MetroidvaniaCombatant& duelist )
    { return duelist.getDefense().getStance() == sw::DefenseStance::Standing; }

    // 시간은 2 의 거듭제곱 분수라 float 오차가 없다.
    constexpr const utf8* kDuelXML = R"(<Metroidvania currency="geo"><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Rules flaskCharges="2" flaskMaxCharges="3" flaskHeal="30" flaskHealPerUpgrade="10" attackStamina="15" dodgeStamina="20" corpseRadius="2"/>
  <Health maxHealth="100" poiseMax="30" poiseBreakDuration="1"/>
  <Stamina max="100" regenRate="0" regenDelay="0"/>
  <Defense guardCost="1" guardChip="0.25" guardPoise="0.5" riposteMultiplier="3" riposteTime="1"><Parry><Window grade="Perfect" early="0.25" late="0.25"/></Parry></Defense>
  <Site id="bench" area="hall" rest="true"/>
  <Site id="second" area="cave" rest="true"/>
  <Site id="sign" area="hall"/>
  <Enemy id="husk" currency="5" loot="husk"/>
  <Enemy id="poor"/>
  <Enemy id="hornet" boss="true" flag="boss.hornet" currency="300"/>
</Metroidvania>)";

    constexpr const utf8* kDuelLootXML = R"(<LootCatalog><Table id="husk"><Entry item="scrap" min="2"/></Table></LootCatalog>)";

    /** @brief `kDuelXML` 을 읽습니다. 보스의 플래그 칸이 읽는 플래그를 먼저 선언한다. */
    bool loadDuelCatalog( sw::MetroidvaniaCatalog& catalog, const utf8* pSourceName )
    {
        sw::test::TestRunner::declareTestFlags( { "boss.hornet" } );
        return catalog.loadFromDetachedText( kDuelXML, pSourceName );
    }

    const sw::hashed_string kGeo{ "geo" };
    const sw::hashed_string kBench{ "bench" };
    const sw::hashed_string kHall{ "hall" };
    const sw::hashed_string kCave{ "cave" };
    const sw::hashed_string kHusk{ "husk" };
    const sw::hashed_string kHornet{ "hornet" };
    const sw::hashed_string kSpawnA{ "spawnA" };
    const sw::hashed_string kSpawnB{ "spawnB" };

    constexpr float32 kDuelTolerance = sw::MathUtil::kCoarseEpsilon;

    /** @brief 카탈로그, 지갑, 체력, 상태를 묶은 한 판입니다. */
    struct DeathRestFixture
    {
        sw::MetroidvaniaCatalog                    _catalog;
        sw::Wallet                                 _wallet;
        sw::HealthStateMachine                     _healthStateMachine;
        sw::optional<sw::MetroidvaniaRespawnState> _state; ///< `setUp` 가 카탈로그 · 지갑 · 전리품으로 만든다(기본 생성이 없다)
        sw::GameFlags                              _flags;
        sw::LootCatalog                            _loot;
        sw::DeterministicRandom32                  _random{ 7u };
        sw::ItemStackList                          _drops;

        [[nodiscard]] bool setUp()
        {
            if ( loadDuelCatalog( _catalog, "MetroidvaniaDeathRestTest" ) == false || _loot.loadFromDetachedText( kDuelLootXML, "loot" ) == false )
                return false;
            _state = sw::MetroidvaniaRespawnState::make( _catalog, _wallet, &_loot );
            return _state.has_value() && _healthStateMachine.initialize( _catalog.getRules()._health );
        }

        int32 kill( const sw::hashed_string& spawnID, const sw::hashed_string& enemyID ) { return _state->recordKill( spawnID, enemyID, _flags, _random, _drops ); }

        int32 countEvents( sw::MetroidvaniaDeathRestEventType type )
        {
            sw::vector<sw::MetroidvaniaDeathRestEvent> listEvent;
            _state->pollEvents( listEvent );
            int32 count = 0;
            for ( const sw::MetroidvaniaDeathRestEvent& event : listEvent )
            {
                if ( event._type == type )
                    ++count;
            }
            return count;
        }
    };

    /** @brief 전투원 하나를 `make` 로 만들어 쥡니다(기본 생성이 없다). */
    struct MetroidvaniaDuelistFixture
    {
        sw::optional<sw::MetroidvaniaCombatant> _duelist;

        explicit MetroidvaniaDuelistFixture( const sw::MetroidvaniaCatalog& catalog )
            : _duelist{ sw::MetroidvaniaCombatant::make( catalog ) }
        {
        }

        [[nodiscard]] bool isReady() const { return _duelist.has_value(); }
        /** @brief `isReady` 가 참일 때만 부른다. */
        sw::MetroidvaniaCombatant& get() { return *_duelist; }
    };

    // 카탈로그 없는 상태는 만들 수 없다(그래서 "열기 전" 케이스가 없다).
    static_assert( std::is_default_constructible_v<sw::MetroidvaniaCombatant> == false, "MetroidvaniaCombatant 는 `make` 로만 만든다" );
    static_assert( std::is_default_constructible_v<sw::MetroidvaniaRespawnState> == false, "MetroidvaniaRespawnState 는 `make` 로만 만든다" );

    struct MetroidvaniaDeathRestTestUtil
    {
        /**
         * @brief 쉰 지점 기록(`CheckpointState`, 안쪽 반사 구조체 — 머리 없이 칸만)을 씁니다. 빈 이름이면 쉰 적이 없고, 아니면 그 지점 하나입니다.
         * @details 바이트 모양은 정상 `writeState` 에서 머리만 떼어 가져온다. 되살아날 지점이 이름 하나였을 때의 손 바이트 자리다.
         */
        static void writeCheckpointBytes( sw::Archive& outArchive, const sw::hashed_string& respawnSite )
        {
            sw::CheckpointState checkpoints;
            if ( respawnSite.empty() == false )
            {
                sw::CheckpointDef def;
                def._id        = respawnSite;
                def._bReusable = true;
                (void)checkpoints.activate( def, sw::float3{}, 0.0f );
            }
            sw::StateBytesTestUtil::appendBody( outArchive, checkpoints );
        }

        /** @brief `MetroidvaniaRespawnState::writeState` 와 같은 모양의 바이트입니다. 리플렉션 머리는 @p state 의 정상 `writeState` 바이트에서 가져온다 — 손으로 짜면 다른 이유로 거절되어 거짓 통과한다(머리는 형식에만 달려 있다). */
        static void writeStateBytes( sw::Archive& outArchive, const sw::MetroidvaniaRespawnState& state, const sw::vector<sw::hashed_string>& listSpawn, float32 corpseX, const sw::hashed_string& respawnSite, int32 flaskCharges, int32 flaskMaxCharges )
        {
            sw::StateBytesTestUtil::appendHeader( outArchive, state );
            outArchive << static_cast<uint32>( listSpawn.size() );
            for ( const sw::hashed_string& spawn : listSpawn )
            {
                sw::StateIO::writeName( outArchive, spawn );
                outArchive << static_cast<uint8>( SW_FALSE );
            }
            sw::StateIO::writeName( outArchive, sw::hashed_string{} );
            outArchive << sw::float2{ corpseX, 0.0f };
            outArchive << static_cast<int32>( 0 );
            outArchive << static_cast<uint8>( SW_FALSE );
            writeCheckpointBytes( outArchive, respawnSite );
            outArchive << static_cast<int32>( 0 );
            outArchive << flaskCharges;
            outArchive << flaskMaxCharges;
            outArchive << static_cast<int32>( 0 );
        }
    };
} // namespace

/**
 * @brief [MetroidvaniaDeathRestTest] 쉬는 지점에서만 쉬고, 쉬면 체력 · 물약이 차고 되살아날 곳이 바뀌며, 보통 적만 다시 나온다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, RestingRefreshesTheWorld )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_FALSE( fixture._state->rest( sw::hashed_string( "sign" ), fixture._healthStateMachine ) );
    SW_EXPECT_FALSE( fixture._state->rest( sw::hashed_string( "ghost" ), fixture._healthStateMachine ) );
    SW_EXPECT_TRUE( fixture._state->getRespawnSite().empty() );

    (void)fixture._healthStateMachine.applyDamage( 60.0f );
    SW_REQUIRE_TRUE( fixture._state->drinkFlask( fixture._healthStateMachine ) );
    SW_EXPECT_EQUAL( 5, fixture.kill( kSpawnA, kHusk ) );
    SW_EXPECT_EQUAL( 300, fixture.kill( kSpawnB, kHornet ) );
    SW_EXPECT_FALSE( fixture._state->isSpawnAlive( kSpawnA ) );
    (void)fixture.countEvents( sw::MetroidvaniaDeathRestEventType::Rested );

    SW_EXPECT_TRUE( fixture._state->rest( kBench, fixture._healthStateMachine ) );
    SW_EXPECT_NEAR( 100.0f, fixture._healthStateMachine.getHealth(), kDuelTolerance );
    SW_EXPECT_EQUAL( 2, fixture._state->getFlaskCharges() );
    SW_EXPECT_EQUAL( kBench, fixture._state->getRespawnSite() );
    SW_EXPECT_TRUE( fixture._state->isSpawnAlive( kSpawnA ) );
    SW_EXPECT_FALSE( fixture._state->isSpawnAlive( kSpawnB ) ); // 보스는 다시 나오지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), countKills( *fixture._state ) );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 죽으면 가진 통화가 그 자리의 시체가 되고 쉰 곳에서 되살아난다. 통화가 없으면 시체도 없다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, DeathDropsACorpse )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_REQUIRE_TRUE( fixture._state->rest( kBench, fixture._healthStateMachine ) );
    fixture._healthStateMachine.kill( sw::nullopt );

    SW_EXPECT_EQUAL( kBench, fixture._state->die( kCave, sw::float2{ 1.0f, 2.0f }, fixture._healthStateMachine ) ); // 빈손
    SW_EXPECT_TRUE( fixture._state->getCorpse()._bActive == SW_FALSE );
    SW_EXPECT_TRUE( fixture._healthStateMachine.isAlive() );

    fixture._wallet.add( kGeo, 120 );
    (void)fixture.kill( kSpawnA, kHusk );
    SW_EXPECT_EQUAL( kBench, fixture._state->die( kCave, sw::float2{ 3.0f, 4.0f }, fixture._healthStateMachine ) );
    const sw::DeathDrop& corpse = fixture._state->getCorpse();
    SW_EXPECT_TRUE( corpse._bActive == SW_TRUE );
    SW_EXPECT_EQUAL( 125, corpse._amount );
    SW_EXPECT_EQUAL( kCave, corpse._area );
    SW_EXPECT_NEAR( 3.0f, corpse._position._x, kDuelTolerance );
    SW_EXPECT_EQUAL( int64( 0 ), fixture._wallet.getBalance( kGeo ) );
    SW_EXPECT_TRUE( fixture._state->isSpawnAlive( kSpawnA ) ); // 죽어도 적이 다시 나온다
    SW_EXPECT_EQUAL( 1, fixture.countEvents( sw::MetroidvaniaDeathRestEventType::CorpseDropped ) );
}

/** @brief [MetroidvaniaDeathRestTest] 사망 벌칙을 끄면 통화는 지갑에 남고 앞 시체도 그대로다 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, DeathWithoutPenaltyKeepsCurrencyAndCorpse )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._wallet.add( kGeo, 40 );
    fixture._healthStateMachine.kill( sw::nullopt );
    (void)fixture._state->die( kCave, sw::float2{ 1.0f, 2.0f }, fixture._healthStateMachine );
    fixture._wallet.add( kGeo, 7 );
    fixture._healthStateMachine.kill( sw::nullopt );

    (void)fixture._state->die( kHall, sw::float2{}, fixture._healthStateMachine, false );
    SW_EXPECT_EQUAL( int64( 7 ), fixture._wallet.getBalance( kGeo ) );
    SW_EXPECT_EQUAL( 40, fixture._state->getCorpse()._amount );
    SW_EXPECT_EQUAL( kCave, fixture._state->getCorpse()._area );
    SW_EXPECT_TRUE( fixture._healthStateMachine.isAlive() );
}

/** @brief [MetroidvaniaDeathRestTest] 콘텐츠 규칙 difficulty 값이 받는 피해 배율 표의 줄을 고른다. 선언이 없으면 1 이다 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, DifficultyRuleSelectsTheDamageScale )
{
    sw::GameObjectManager     manager;
    const sw::vector<float32> listScale{ 0.5f, 1.0f, 1.5f };
    SW_EXPECT_NEAR( 1.0f, sw::ContentRulesComponent::computeDifficultyScale( &manager, listScale ), kDuelTolerance );

    sw::ContentRulesComponent* const pRules = manager.createGameObject( sw::hashed_string( "Rules" ) )->addComponent<sw::ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    sw::ContentRuleDef rule;
    rule._id           = sw::hashed_string( "difficulty" );
    rule._maxValue     = 2;
    rule._defaultValue = 2;
    sw::test::ReflectedFieldRead::edit<sw::vector<sw::ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );
    SW_EXPECT_NEAR( 1.5f, sw::ContentRulesComponent::computeDifficultyScale( &manager, listScale ), kDuelTolerance );

    // 고른 값을 되돌리면 다시 선언 기본값이다
    SW_EXPECT_TRUE( pRules->setRule( rule._id, 0 ) );
    SW_EXPECT_NEAR( 0.5f, sw::ContentRulesComponent::computeDifficultyScale( &manager, listScale ), kDuelTolerance );
    pRules->resetRules();
    SW_EXPECT_NEAR( 1.5f, sw::ContentRulesComponent::computeDifficultyScale( &manager, listScale ), kDuelTolerance );

    // 방 설정 초안은 이 세계의 규칙이 아니다
    sw::test::ReflectedFieldRead::write( *pRules, "_bRoomDraft", true );
    SW_EXPECT_NEAR( 1.0f, sw::ContentRulesComponent::computeDifficultyScale( &manager, listScale ), kDuelTolerance );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 쉰 적이 없으면 되살아날 곳이 빈 이름이다. 되찾기 전에 또 죽으면 앞 시체의 통화는 영영 사라진다(빈손으로 죽어도)
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, SecondDeathLosesTheFirstCorpse )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._wallet.add( kGeo, 100 );
    SW_EXPECT_TRUE( fixture._state->die( kHall, sw::float2{}, fixture._healthStateMachine ).empty() );

    fixture._wallet.add( kGeo, 30 );
    (void)fixture._state->die( kCave, sw::float2{}, fixture._healthStateMachine );
    SW_EXPECT_EQUAL( 100, getLostCurrency( *fixture._state ) );
    SW_EXPECT_EQUAL( 30, fixture._state->getCorpse()._amount );
    SW_EXPECT_EQUAL( kCave, fixture._state->getCorpse()._area );
    SW_EXPECT_EQUAL( 1, fixture.countEvents( sw::MetroidvaniaDeathRestEventType::CurrencyLost ) );

    (void)fixture._state->die( kCave, sw::float2{}, fixture._healthStateMachine );
    SW_EXPECT_EQUAL( 130, getLostCurrency( *fixture._state ) );
    SW_EXPECT_TRUE( fixture._state->getCorpse()._bActive == SW_FALSE );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 시체는 같은 방이고 반경 경계(포함) 안이어야 되찾고, 되찾으면 통화가 돌아오며 한 번뿐이다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, CorpseRecoveryNeedsSameAreaAndRadius )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_FALSE( fixture._state->tryRecoverCorpse( kCave, sw::float2{} ) ); // 시체 없음
    fixture._wallet.add( kGeo, 50 );
    (void)fixture._state->die( kCave, sw::float2{ 10.0f, 0.0f }, fixture._healthStateMachine );

    SW_EXPECT_FALSE( fixture._state->tryRecoverCorpse( kHall, sw::float2{ 10.0f, 0.0f } ) );
    SW_EXPECT_FALSE( fixture._state->tryRecoverCorpse( kCave, sw::float2{ 12.5f, 0.0f } ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture._wallet.getBalance( kGeo ) );
    SW_EXPECT_TRUE( fixture._state->tryRecoverCorpse( kCave, sw::float2{ 12.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( int64( 50 ), fixture._wallet.getBalance( kGeo ) );
    SW_EXPECT_TRUE( fixture._state->getCorpse()._bActive == SW_FALSE );
    SW_EXPECT_FALSE( fixture._state->tryRecoverCorpse( kCave, sw::float2{ 12.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 0, getLostCurrency( *fixture._state ) );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 물약은 충전만큼, 살아 있을 때만 마시고, 충전 수는 상한까지 늘며 바로 차고, 강화하면 회복량이 는다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, FlaskChargesAndUpgrades )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    (void)fixture._healthStateMachine.applyDamage( 90.0f );
    SW_EXPECT_TRUE( fixture._state->drinkFlask( fixture._healthStateMachine ) );
    SW_EXPECT_NEAR( 40.0f, fixture._healthStateMachine.getHealth(), kDuelTolerance );
    SW_EXPECT_TRUE( fixture._state->drinkFlask( fixture._healthStateMachine ) );
    SW_EXPECT_FALSE( fixture._state->drinkFlask( fixture._healthStateMachine ) );
    SW_EXPECT_EQUAL( 0, fixture._state->getFlaskCharges() );
    SW_EXPECT_NEAR( 70.0f, fixture._healthStateMachine.getHealth(), kDuelTolerance );

    SW_EXPECT_TRUE( fixture._state->upgradeFlaskCharges() );
    SW_EXPECT_EQUAL( 1, fixture._state->getFlaskCharges() );
    SW_EXPECT_EQUAL( 3, fixture._state->getFlaskMaxCharges() );
    SW_EXPECT_FALSE( fixture._state->upgradeFlaskCharges() );

    fixture._state->upgradeFlaskPotency();
    SW_EXPECT_NEAR( 40.0f, fixture._state->computeFlaskHeal(), kDuelTolerance );

    fixture._healthStateMachine.kill( sw::nullopt );
    SW_EXPECT_FALSE( fixture._state->drinkFlask( fixture._healthStateMachine ) );
    SW_EXPECT_EQUAL( 1, fixture._state->getFlaskCharges() ); // 죽어서 못 마신 충전은 그대로다
}

/**
 * @brief [MetroidvaniaDeathRestTest] 처치는 통화 · 전리품을 주고 위치마다 한 번이다. 모르는 적은 기록도 남기지 않는다. 보스는 플래그를 켠다. 통화가 0 이어도 처치다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, KillsRewardOncePerSpawn )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_EQUAL( -1, fixture.kill( kSpawnA, sw::hashed_string( "ghost" ) ) );
    SW_EXPECT_TRUE( fixture._state->isSpawnAlive( kSpawnA ) );

    SW_EXPECT_EQUAL( 5, fixture.kill( kSpawnA, kHusk ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._wallet.getBalance( kGeo ) );
    SW_EXPECT_EQUAL( 2, fixture._drops.getItemCount( sw::hashed_string( "scrap" ) ) );
    SW_EXPECT_EQUAL( -1, fixture.kill( kSpawnA, kHusk ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._wallet.getBalance( kGeo ) );

    SW_EXPECT_EQUAL( 0, fixture.kill( sw::hashed_string( "spawnC" ), sw::hashed_string( "poor" ) ) );
    SW_EXPECT_FALSE( fixture._state->isSpawnAlive( sw::hashed_string( "spawnC" ) ) );

    SW_EXPECT_FALSE( fixture._flags.hasFlag( sw::test::TestRunner::declareTestFlag( "boss.hornet" ) ) );
    SW_EXPECT_EQUAL( 300, fixture.kill( kSpawnB, kHornet ) );
    SW_EXPECT_TRUE( fixture._flags.hasFlag( sw::test::TestRunner::declareTestFlag( "boss.hornet" ) ) );
    SW_EXPECT_EQUAL( 1, fixture.countEvents( sw::MetroidvaniaDeathRestEventType::BossDefeated ) );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 적이 전리품 표를 적었는데 전리품 카탈로그를 주지 않거나 그 표가 없으면 만들지 않고(빈 값), 아무 적도 적지 않은 카탈로그는 전리품 없이 만든다. 카탈로그 없는 상태는 형식으로 없다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, LootTablesNeedALootCatalog )
{
    SW_EXPECT_LOG( "MetroidvaniaDeathRest.EnemyNoLootTable" );
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_FALSE( sw::MetroidvaniaRespawnState::make( fixture._catalog, fixture._wallet, nullptr ).has_value() );
    const sw::LootCatalog empty{};
    SW_EXPECT_FALSE( sw::MetroidvaniaRespawnState::make( fixture._catalog, fixture._wallet, &empty ).has_value() );

    const sw::MetroidvaniaCatalog plain{}; // 적이 없다
    SW_EXPECT_TRUE( sw::MetroidvaniaRespawnState::make( plain, fixture._wallet, nullptr ).has_value() );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 쓰고 읽으면 처치 · 시체 · 되살아날 곳 · 물약이 이어지고, 알림은 비운다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, StateRoundTripResumes )
{
    DeathRestFixture original;
    SW_REQUIRE_TRUE( original.setUp() );
    original._wallet.add( kGeo, 40 );
    SW_REQUIRE_TRUE( original._state->rest( sw::hashed_string( "second" ), original._healthStateMachine ) );
    (void)original._state->die( kCave, sw::float2{ 5.0f, 6.0f }, original._healthStateMachine );
    (void)original.kill( kSpawnB, kHornet );
    (void)original.kill( kSpawnA, kHusk );
    original._state->upgradeFlaskPotency();
    SW_REQUIRE_TRUE( original._state->upgradeFlaskCharges() );
    sw::Archive written;
    original._state->writeState( written );

    DeathRestFixture restored;
    SW_REQUIRE_TRUE( restored.setUp() );
    (void)restored.kill( sw::hashed_string( "other" ), kHusk );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored._state->readState( reading ) );
    SW_EXPECT_EQUAL( 0, restored.countEvents( sw::MetroidvaniaDeathRestEventType::EnemyKilled ) );
    SW_EXPECT_TRUE( restored._state->isSpawnAlive( sw::hashed_string( "other" ) ) );
    SW_EXPECT_FALSE( restored._state->isSpawnAlive( kSpawnA ) );
    SW_EXPECT_EQUAL( 40, restored._state->getCorpse()._amount );
    SW_EXPECT_EQUAL( sw::hashed_string( "second" ), restored._state->getRespawnSite() );
    SW_EXPECT_EQUAL( 3, restored._state->getFlaskMaxCharges() );
    SW_EXPECT_NEAR( 40.0f, restored._state->computeFlaskHeal(), kDuelTolerance );

    SW_REQUIRE_TRUE( restored._state->rest( kBench, restored._healthStateMachine ) ); // 보스 표시도 이어졌다
    SW_EXPECT_TRUE( restored._state->isSpawnAlive( kSpawnA ) );
    SW_EXPECT_FALSE( restored._state->isSpawnAlive( kSpawnB ) );
}

/**
 * @brief [MetroidvaniaDeathRestTest] 결함: NaN 시체 위치(거리 비교가 거짓이라 어디서든 되찾는다) · 쉬는 곳이 아닌 되살아날 지점 · 겹친 처치 위치를 받았다. 모르는 지점 · 물약 범위 · 잘린 바이트까지 거절하고 그대로 둔다
 */
SW_TEST_CASE( MetroidvaniaDeathRestTest, ReadRejectsBrokenBytes )
{
    DeathRestFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_REQUIRE_TRUE( fixture._state->rest( kBench, fixture._healthStateMachine ) );

    const auto expectRejected = [&fixture]( const sw::Archive& bytes )
    {
        sw::Archive reading( bytes.getData(), bytes.getSize() );
        SW_EXPECT_FALSE( fixture._state->readState( reading ) );
        SW_EXPECT_EQUAL( kBench, fixture._state->getRespawnSite() );
        SW_EXPECT_EQUAL( size_t( 0 ), countKills( *fixture._state ) );
    };
    const sw::hashed_string none{};
    sw::Archive             nanCorpse;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( nanCorpse, *fixture._state, {}, std::numeric_limits<float32>::quiet_NaN(), none, 1, 2 );
    expectRejected( nanCorpse );
    sw::Archive notRestSite;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( notRestSite, *fixture._state, {}, 0.0f, sw::hashed_string( "sign" ), 1, 2 );
    expectRejected( notRestSite );
    sw::Archive unknownSite;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( unknownSite, *fixture._state, {}, 0.0f, sw::hashed_string( "ghost" ), 1, 2 );
    expectRejected( unknownSite );
    sw::Archive twiceKilled;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( twiceKilled, *fixture._state, { kSpawnA, kSpawnA }, 0.0f, none, 1, 2 );
    expectRejected( twiceKilled );
    sw::Archive overFull;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( overFull, *fixture._state, {}, 0.0f, none, 3, 2 );
    expectRejected( overFull );
    sw::Archive negative;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( negative, *fixture._state, {}, 0.0f, none, -1, 2 );
    expectRejected( negative );

    sw::Archive valid;
    MetroidvaniaDeathRestTestUtil::writeStateBytes( valid, *fixture._state, { kSpawnA }, 0.0f, sw::hashed_string( "second" ), 1, 2 );
    sw::Archive truncated( valid.getData(), valid.getSize() - 1 );
    SW_EXPECT_FALSE( fixture._state->readState( truncated ) );
    sw::Archive whole( valid.getData(), valid.getSize() );
    SW_EXPECT_TRUE( fixture._state->readState( whole ) );
    SW_EXPECT_EQUAL( 1, fixture._state->getFlaskCharges() );
}

/**
 * @brief [MetroidvaniaDuelistTest] 공격 · 구르기는 스태미나를 쓰고 모자라면 못 한다. 죽으면 못 한다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, ActionsSpendStamina )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture fixture{ catalog };
    SW_REQUIRE_TRUE( fixture.isReady() );
    sw::MetroidvaniaCombatant& duelist = fixture.get();
    SW_EXPECT_TRUE( duelist.tryAttack() );
    SW_EXPECT_NEAR( 85.0f, duelist.getStamina().getValue(), kDuelTolerance );
    SW_EXPECT_TRUE( duelist.tryDodge() );
    SW_EXPECT_NEAR( 65.0f, duelist.getStamina().getValue(), kDuelTolerance );
    SW_REQUIRE_TRUE( duelist.getStamina().trySpend( 55.0f ) ); // 10 남음
    SW_EXPECT_FALSE( duelist.tryAttack() );
    SW_EXPECT_FALSE( duelist.tryDodge() );
    SW_EXPECT_NEAR( 10.0f, duelist.getStamina().getValue(), kDuelTolerance );

    MetroidvaniaDuelistFixture deadBench{ catalog };
    SW_REQUIRE_TRUE( deadBench.isReady() );
    sw::MetroidvaniaCombatant& dead = deadBench.get();
    dead.getHealthStateMachine().kill( sw::nullopt );
    SW_EXPECT_FALSE( dead.tryAttack() );
    SW_EXPECT_FALSE( dead.tryDodge() );
}

/**
 * @brief [MetroidvaniaDuelistTest] 패리는 공격 전 창 경계(포함) 안에 누르면 피해 없이 반격 창을 열고, 누름은 한 번만 쓴다. 너무 이르면 그냥 맞고, 누른 적이 없어도 그냥 맞는다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, ParryWindowBoundaries )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture fixture{ catalog };
    SW_REQUIRE_TRUE( fixture.isReady() );
    sw::MetroidvaniaCombatant& duelist = fixture.get();

    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 0.0f )._defense._type == sw::DefenseType::Hit );
    duelist.pressGuard();
    duelist.update( sw::GameSeconds{ 0.25f } );
    sw::MetroidvaniaCombatant::HitResult result = duelist.receiveAttack( 10.0f, 5.0f );
    SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::Parried );
    SW_EXPECT_EQUAL( sw::hashed_string( "Perfect" ), result._defense._grade );
    SW_EXPECT_NEAR( 0.0f, result._healthDamage, kDuelTolerance );
    SW_EXPECT_NEAR( 90.0f, duelist.getHealthStateMachine().getHealth(), kDuelTolerance );
    SW_EXPECT_NEAR( 30.0f, duelist.getHealthStateMachine().getPoise(), kDuelTolerance ); // 패리는 강인도 피해도 없다
    SW_EXPECT_TRUE( isRiposteReady( duelist ) );
    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 0.0f )._defense._type == sw::DefenseType::Hit ); // 한 번만 쓴다

    duelist.pressGuard();
    duelist.update( sw::GameSeconds{ 0.5f } ); // 창 0.25 초를 넘겼다
    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 0.0f )._defense._type == sw::DefenseType::Hit );

    duelist.update( sw::GameSeconds{ 0.25f } );
    duelist.pressGuard();
    duelist.setGuarding( true );
    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 0.0f )._defense._type == sw::DefenseType::Parried ); // 패리가 막기보다 먼저다
    SW_EXPECT_NEAR( 100.0f, duelist.getStamina().getValue(), kDuelTolerance );
}

/**
 * @brief [MetroidvaniaDuelistTest] 맞으면 받는 피해 배율이 들어가고, 막으면 스태미나를 쓰고 일부 체력 · 절반 강인도만 깎인다. 스태미나가 모자라면 가드가 깨져 다 잃고 그대로 맞는다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, GuardSpendsStaminaAndCanBreak )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture fixture{ catalog };
    SW_REQUIRE_TRUE( fixture.isReady() );
    sw::MetroidvaniaCombatant& duelist = fixture.get();

    duelist.setDamageTakenScale( 2.0f );
    sw::MetroidvaniaCombatant::HitResult result = duelist.receiveAttack( 5.0f, 4.0f );
    SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::Hit );
    SW_EXPECT_NEAR( 10.0f, result._healthDamage, kDuelTolerance );
    SW_EXPECT_NEAR( 26.0f, duelist.getHealthStateMachine().getPoise(), kDuelTolerance );
    duelist.setDamageTakenScale( 0.0f ); // 0 이하는 배율 없음
    duelist.setDamageTakenScale( -3.0f );
    SW_EXPECT_NEAR( 5.0f, duelist.receiveAttack( 5.0f, 0.0f )._healthDamage, kDuelTolerance );

    duelist.setGuarding( true );
    SW_EXPECT_TRUE( isGuarding( duelist ) );
    const float32 healthBefore = duelist.getHealthStateMachine().getHealth();
    result                     = duelist.receiveAttack( 40.0f, 8.0f );
    SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::Blocked );
    SW_EXPECT_NEAR( 10.0f, result._healthDamage, kDuelTolerance ); // 40 × 0.25
    SW_EXPECT_NEAR( healthBefore - 10.0f, duelist.getHealthStateMachine().getHealth(), kDuelTolerance );
    SW_EXPECT_NEAR( 60.0f, duelist.getStamina().getValue(), kDuelTolerance );
    SW_EXPECT_NEAR( 22.0f, duelist.getHealthStateMachine().getPoise(), kDuelTolerance ); // 8 의 절반

    result = duelist.receiveAttack( 60.0f, 0.0f ); // 스태미나 정확히 60 — 막는다
    SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::Blocked );
    SW_EXPECT_NEAR( 0.0f, duelist.getStamina().getValue(), kDuelTolerance );

    SW_REQUIRE_TRUE( duelist.getStamina().trySpend( 0.0f ) );
    duelist.getStamina().restore( 10.0f );
    result = duelist.receiveAttack( 20.0f, 2.0f ); // 스태미나 10 < 20
    SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::GuardBroken );
    SW_EXPECT_NEAR( 20.0f, result._healthDamage, kDuelTolerance ); // 다 맞는다(health 는 남아 있다)
    SW_EXPECT_NEAR( 0.0f, duelist.getStamina().getValue(), kDuelTolerance );
    SW_EXPECT_NEAR( 20.0f, duelist.getHealthStateMachine().getPoise(), kDuelTolerance ); // 강인도도 그대로 깎인다
}

/**
 * @brief [MetroidvaniaDuelistTest] 결함: 음수 피해는 막기 비용이 음수라 가드가 깨졌고, NaN 피해는 막기 비용으로 스태미나를 NaN 으로 만들었다. 없는 피해로 친다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, InvalidDamageDoesNotBreakTheGuard )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture fixture{ catalog };
    SW_REQUIRE_TRUE( fixture.isReady() );
    sw::MetroidvaniaCombatant& duelist = fixture.get();
    duelist.setGuarding( true );

    const float32 arrDamage[] = { -50.0f, std::numeric_limits<float32>::quiet_NaN() };
    for ( const float32 damage : arrDamage )
    {
        const sw::MetroidvaniaCombatant::HitResult result = duelist.receiveAttack( damage, damage );
        SW_EXPECT_TRUE( result._defense._type == sw::DefenseType::Blocked );
        SW_EXPECT_NEAR( 0.0f, result._healthDamage, kDuelTolerance );
        SW_EXPECT_NEAR( 100.0f, duelist.getStamina().getValue(), kDuelTolerance );
        SW_EXPECT_NEAR( 100.0f, duelist.getHealthStateMachine().getHealth(), kDuelTolerance );
        SW_EXPECT_NEAR( 30.0f, duelist.getHealthStateMachine().getPoise(), kDuelTolerance );
    }
}

/**
 * @brief [MetroidvaniaDuelistTest] 죽었거나 무적이면 받은 일이 없다(스태미나 · 패리 누름을 쓰지 않는다)
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, IgnoredAttacksCostNothing )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture fixture{ catalog };
    SW_REQUIRE_TRUE( fixture.isReady() );
    sw::MetroidvaniaCombatant& duelist = fixture.get();
    duelist.setGuarding( true );
    duelist.pressGuard();
    duelist.getHealthStateMachine().setInvulnerable( sw::Duration::fromSeconds( 1 ) );
    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 5.0f )._defense._type == sw::DefenseType::Ignored );
    SW_EXPECT_NEAR( 100.0f, duelist.getStamina().getValue(), kDuelTolerance );
    SW_EXPECT_FALSE( isRiposteReady( duelist ) );
    SW_EXPECT_TRUE( duelist.receiveAttack( 10.0f, 5.0f )._defense._type == sw::DefenseType::Ignored ); // 패리 누름도 남아 있다
    duelist.getHealthStateMachine().setInvulnerable( sw::Duration::zero() );

    MetroidvaniaDuelistFixture deadBench{ catalog };
    SW_REQUIRE_TRUE( deadBench.isReady() );
    sw::MetroidvaniaCombatant& dead = deadBench.get();
    dead.getHealthStateMachine().kill( sw::nullopt );
    SW_EXPECT_TRUE( dead.receiveAttack( 10.0f, 5.0f )._defense._type == sw::DefenseType::Ignored );
}

/**
 * @brief [MetroidvaniaDuelistTest] 반격 창은 시간이 지나거나 한 번 쓰면 닫힌다. 강인도가 무너진 상대에게는 창 없이도 배율이 붙고, 풀리면 없어진다. 배율은 겹치지 않는다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, RiposteAndStaggerMultiplyOnce )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture attackerBench{ catalog };
    MetroidvaniaDuelistFixture targetBench{ catalog };
    SW_REQUIRE_TRUE( attackerBench.isReady() && targetBench.isReady() );
    sw::MetroidvaniaCombatant& attacker = attackerBench.get();
    sw::MetroidvaniaCombatant& target   = targetBench.get();
    SW_EXPECT_NEAR( 10.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );

    attacker.pressGuard();
    SW_REQUIRE_TRUE( attacker.receiveAttack( 1.0f, 0.0f )._defense._type == sw::DefenseType::Parried );
    SW_EXPECT_NEAR( 30.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );
    SW_EXPECT_FALSE( isRiposteReady( attacker ) );
    SW_EXPECT_NEAR( 10.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );

    attacker.pressGuard();
    SW_REQUIRE_TRUE( attacker.receiveAttack( 1.0f, 0.0f )._defense._type == sw::DefenseType::Parried );
    attacker.update( sw::GameSeconds{ 1.0f } );
    SW_EXPECT_FALSE( isRiposteReady( attacker ) );
    SW_EXPECT_NEAR( 10.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );

    const sw::MetroidvaniaCombatant::HitResult staggered = target.receiveAttack( 1.0f, 30.0f );
    SW_EXPECT_TRUE( staggered._bStaggered == SW_TRUE );
    SW_EXPECT_NEAR( 30.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );
    SW_EXPECT_NEAR( 30.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance ); // 무너진 동안은 계속이다

    attacker.pressGuard();
    SW_REQUIRE_TRUE( attacker.receiveAttack( 1.0f, 0.0f )._defense._type == sw::DefenseType::Parried );
    SW_EXPECT_NEAR( 30.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance ); // 둘 다여도 3 배 한 번

    target.update( sw::GameSeconds{ 1.0f } );
    SW_EXPECT_FALSE( target.getHealthStateMachine().isPoiseBroken() );
    SW_EXPECT_NEAR( 10.0f, attacker.applyRiposteMultiplier( 10.0f, target ), kDuelTolerance );
}

/**
 * @brief [MetroidvaniaDuelistTest] 쓰고 읽으면 체력 · 스태미나 · 패리 누름 · 반격 창이 이어진다. 결함: NaN 패리 시각 · 무한 배율을 받았고, 원소 수 2 인 패리 시각은 둘째 원소를 nullptr 에 썼다. 음수 · NaN 누른 뒤 시간 · 표시 · 잘린 바이트까지 거절하고 그대로 둔다
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, StateRoundTripAndRejection )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    MetroidvaniaDuelistFixture originalBench{ catalog };
    SW_REQUIRE_TRUE( originalBench.isReady() );
    sw::MetroidvaniaCombatant& original = originalBench.get();
    original.update( sw::GameSeconds{ 1.0f } );
    SW_REQUIRE_TRUE( original.tryAttack() );
    (void)original.receiveAttack( 10.0f, 5.0f );
    original.setGuarding( true );
    original.setDamageTakenScale( 2.0f );
    original.pressGuard();

    sw::Archive written;
    original.writeState( written );

    // 리플렉션 머리 뒤 체력 · 지구력(안쪽 구조체라 머리 없이), 받는 피해 배율(4), 방어 상태(누른 뒤 시간 원소 수 4 + 값 4, 반사 · 반격 · 브레이크 창 4 씩, 창 · 비용 배율 4 씩, 자세 8, 가드 방향 8)가 끝이다.
    const size_t nestedBytes = sw::StateBytesTestUtil::computeReflectedBytes( original.getHealthStateMachine() ) + sw::StateBytesTestUtil::computeReflectedBytes( original.getStamina() ) -
                               2 * sw::StateIO::kReflectedHeaderBytes;
    const size_t size        = static_cast<size_t>( written.getSize() );
    const size_t scaleAt     = sw::StateIO::kReflectedHeaderBytes + nestedBytes;
    const size_t sinceAt     = scaleAt + 4 + 4;
    const size_t riposteAt   = sinceAt + 4 + 4;
    const size_t stanceAt    = sinceAt + 24;
    SW_REQUIRE_EQUAL( stanceAt + 8 + 8, sw::StateBytesTestUtil::computeReflectedBytes( original ) );
    MetroidvaniaDuelistFixture targetBench{ catalog };
    SW_REQUIRE_TRUE( targetBench.isReady() );
    sw::MetroidvaniaCombatant& target         = targetBench.get();
    const auto                 expectRejected = [&]( size_t offset, auto value )
    {
        sw::vector<uint8> listByte( written.getData(), written.getData() + size );
        sw::Memory::copy( listByte.data() + offset, &value, sizeof( value ) );
        sw::Archive reading( listByte.data(), listByte.size() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_NEAR( 100.0f, target.getStamina().getValue(), kDuelTolerance );
    };
    const float32 nan        = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity   = std::numeric_limits<float32>::infinity();
    uint32        sinceCount = 0;
    sw::Memory::copy( &sinceCount, written.getData() + sinceAt - 4, sizeof( sinceCount ) );
    SW_REQUIRE_EQUAL( uint32{ 1 }, sinceCount ); // 눌러 둔 패리가 있다
    expectRejected( sinceAt, -1.0f );
    expectRejected( sinceAt, nan );
    expectRejected( sinceAt - 4, uint32{ 2 } ); // 결함: optional 의 둘째 원소를 담을 곳 없이 nullptr 에 썼다
    expectRejected( riposteAt, nan );           // 반격 창
    expectRejected( scaleAt, 0.0f );
    expectRejected( scaleAt, -1.0f );
    expectRejected( scaleAt, infinity );
    expectRejected( stanceAt, int64{ 9 } ); // 없는 자세

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );

    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( target.readState( reading ) );
    SW_EXPECT_NEAR( 90.0f, target.getHealthStateMachine().getHealth(), kDuelTolerance );
    SW_EXPECT_NEAR( 85.0f, target.getStamina().getValue(), kDuelTolerance );
    SW_EXPECT_TRUE( isGuarding( target ) );
    SW_EXPECT_TRUE( target.receiveAttack( 10.0f, 0.0f )._defense._type == sw::DefenseType::Parried ); // 눌러 둔 패리가 이어졌다
}

/**
 * @brief [MetroidvaniaDuelistTest] 결정성: 공격 · 구르기 · 패리 · 막기 · 맞기 · 반격을 걸음 번호로 넣으면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 * @details 키트의 판 상태 중 죽음 · 휴식 상태는 지갑 · 체력 · 난수를 빌려 받아 바이트 밖 상태에 기대므로, 스스로 다 갖는 맞붙기 상태로 건다.
 */
SW_TEST_CASE( MetroidvaniaDuelistTest, DuelistDeterminism )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadDuelCatalog( catalog, "MetroidvaniaDuelistTest" ) );
    const auto step = []( sw::MetroidvaniaCombatant& duelist, const sw::MetroidvaniaCombatant& target, int32 stepIndex )
    {
        if ( stepIndex % 9 == 0 )
            (void)duelist.tryAttack();
        if ( stepIndex % 13 == 4 )
            (void)duelist.tryDodge();
        if ( stepIndex % 7 == 2 )
            duelist.pressGuard();
        duelist.setGuarding( stepIndex % 20 < 8 );
        if ( stepIndex % 5 == 3 )
            (void)duelist.receiveAttack( 2.0f, 6.0f );
        if ( stepIndex % 11 == 6 )
            (void)duelist.applyRiposteMultiplier( 10.0f, target );
        duelist.update( sw::GameSeconds{ 1.0f / 32.0f } );
    };

    // `isDeterministic` 는 기본 생성자를 요구해 못 쓴다. `make` 로 만든 넷으로 같은 세 가지를 본다.
    MetroidvaniaDuelistFixture first{ catalog };
    MetroidvaniaDuelistFixture second{ catalog };
    MetroidvaniaDuelistFixture saved{ catalog };
    MetroidvaniaDuelistFixture restored{ catalog };
    MetroidvaniaDuelistFixture other{ catalog }; // 반격 배율을 받는 상대. 상태는 바뀌지 않는다
    SW_REQUIRE_TRUE( first.isReady() && second.isReady() && saved.isReady() && restored.isReady() && other.isReady() );

    constexpr int32                  kStepCount = 160;
    constexpr int32                  kSavedStep = kStepCount / 2;
    const sw::MetroidvaniaCombatant& rOther     = other.get();
    for ( int32 stepIndex = 0; stepIndex < kStepCount; ++stepIndex )
    {
        step( first.get(), rOther, stepIndex );
        step( second.get(), rOther, stepIndex );
    }
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( first.get(), second.get() ) );

    for ( int32 stepIndex = 0; stepIndex < kSavedStep; ++stepIndex )
    {
        step( saved.get(), rOther, stepIndex );
    }
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( saved.get(), restored.get() ) );
    for ( int32 stepIndex = kSavedStep; stepIndex < kStepCount; ++stepIndex )
    {
        step( saved.get(), rOther, stepIndex );
        step( restored.get(), rOther, stepIndex );
    }
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( saved.get(), restored.get() ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( restored.get(), first.get() ) );
}

SW_TEST_FILE_END()
