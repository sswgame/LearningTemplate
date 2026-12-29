#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleMatch.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Action/BattleRoyale/AllowAllTerrain.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestBattleRoyaleMatch )

// BattleRoyaleMatchTest — 한 판: 피해 거절, 방어구, 기절 · 출혈 · 처치 귀속, 부활 진행과 끊김, 팀 전멸과 순위, 자기장 피해, 보급 상자, 상태 왕복.
// 결함: 없는 공격자 번호가 `_downedBy` 에 남아 세이브를 못 읽었다 · NaN 피해를 받았다 · 자기를 기절시켜도 기절 수에 셌다 · 판이 끝난 틱에 이긴 사람까지 깎았다 · 깨진 위치 · 보급 상자 값을 읽었다. 키트 Game_BattleRoyale(nogpu).

namespace
{
    constexpr const utf8* kMatchXML = R"(<BattleRoyaleCatalog mapSize="100">
  <Player health="100" downedHealth="50" bleedout="10" reviveTime="2" reviveHealthRatio="0.5" revivers="2" slots="4"/>
  <Zone startRadius="1000"><Phase wait="1000" shrink="1" ratio="1" damage="0"/></Zone>
  <SupplyDrop table="gold" times="0.5,0.2"/>
</BattleRoyaleCatalog>)";

    // 맵 구석(0, 0)은 원 밖이다. 초당 피해만 다르다.
    constexpr const utf8* kBurnXML = R"(<BattleRoyaleCatalog mapSize="100">
  <Player health="100" downedHealth="50" bleedout="10"/>
  <Zone startRadius="10"><Phase wait="1000" shrink="1" ratio="1" damage="10"/></Zone>
</BattleRoyaleCatalog>)";

    constexpr const utf8* kLethalXML = R"(<BattleRoyaleCatalog mapSize="100">
  <Zone startRadius="10"><Phase wait="1000" shrink="1" ratio="1" damage="2000"/></Zone>
</BattleRoyaleCatalog>)";

    // 방어구는 아이템 조각이다. 자기장 테스트(kBurnXML)도 같은 조끼를 입는다(자기장 · 팔다리 피해는 감소율을 보지 않는다).
    constexpr const utf8* kMatchItemXML = R"(<ItemCatalog><Item id="gold" maxStack="10"/>
  <Item id="helmet"><BattleRoyaleArmor slot="Helmet" reduction="0.5" durability="30"/></Item>
  <Item id="vest"><BattleRoyaleArmor slot="Vest" reduction="0.25" durability="1000"/></Item>
</ItemCatalog>)";
    constexpr const utf8* kMatchLootXML = R"(<LootCatalog><Table id="gold"><Entry item="gold" min="2"/></Table></LootCatalog>)";

    constexpr float32 kMatchStep      = sw::BattleRoyaleMatch::kFixedStep;
    constexpr float32 kMatchTolerance = 1.0e-2f;

    using EventType = sw::BattleRoyaleEvent::Type;

    /** @brief 판의 비공개 칸 이름입니다(깨진 상태를 만드는 테스트가 리플렉션 칸으로 닿는다). */
    struct MatchTestAccess
    {
        static constexpr const utf8* kPlayers     = "_listPlayer";
        static constexpr const utf8* kSupplyDrops = "_listSupplyDrop";
    };

    /** @brief 카탈로그와 판을 묶어 둡니다. 팀 A(0번 사람부터 @p teamASize 명), 팀 B(그다음 한 명)로 시작합니다. */
    struct MatchFixture
    {
        sw::BattleRoyaleCatalog _catalog;
        sw::ItemCatalog         _items;
        sw::LootCatalog         _loot;
        sw::AllowAllTerrain     _terrain;
        sw::optional<sw::BattleRoyaleMatch> _match;

        [[nodiscard]] bool loadCatalogs( const utf8* pCatalogXML )
        {
            return _catalog.loadFromDetachedText( pCatalogXML, "BattleRoyaleMatchTest" ) && _items.loadFromDetachedText( kMatchItemXML, "items" ) && _loot.loadFromDetachedText( kMatchLootXML, "loot" );
        }

        /** @brief 읽어 둔 카탈로그로 빈 판을 엽니다. 거절되면 false 입니다. */
        [[nodiscard]] bool open( uint32 seed, const sw::LootCatalog* pLootCatalog )
        {
            sw::optional<sw::BattleRoyaleMatch> made = sw::BattleRoyaleMatch::make( _catalog, _items, pLootCatalog, seed, _terrain );
            if ( made.has_value() == false )
                return false;
            _match.emplace( std::move( *made ) );
            return true;
        }

        /** @brief 사람을 세우고 판을 엽니다. 적은 늘 마지막 번호입니다. */
        [[nodiscard]] bool setUp( const utf8* pCatalogXML, int32 teamASize, bool bStart = true )
        {
            if ( loadCatalogs( pCatalogXML ) == false || open( 5, &_loot ) == false )
                return false;
            const int32 teamA = _match->addTeam( sw::hashed_string( "A" ) );
            const int32 teamB = _match->addTeam( sw::hashed_string( "B" ) );
            for ( int32 index = 0; index < teamASize; ++index )
            {
                if ( _match->addPlayer( teamA ) != index )
                    return false;
            }
            if ( _match->addPlayer( teamB ) != teamASize )
                return false;
            if ( bStart )
                _match->start();
            return true;
        }

        void stepFrames( int32 steps )
        {
            for ( int32 step = 0; step < steps; ++step )
            {
                _match->update( sw::GameSeconds{ kMatchStep } );
            }
        }

        const sw::BattleRoyalePlayer& player( int32 index ) const { return *_match->findPlayer( index ); }

        /** @brief 지금까지의 알림 중 @p type 를 모두 꺼냅니다. 나머지는 버립니다. */
        sw::vector<sw::BattleRoyaleEvent> drainType( EventType type )
        {
            sw::vector<sw::BattleRoyaleEvent> listAll;
            _match->pollEvents( listAll );
            sw::vector<sw::BattleRoyaleEvent> listType;
            for ( const sw::BattleRoyaleEvent& event : listAll )
            {
                if ( event._type == type )
                    listType.push_back( event );
            }
            return listType;
        }
    };
} // namespace

/**
 * @brief [BattleRoyaleMatchTest] 시작 전 · 없는 대상 · 0 · 음수 · 같은 팀의 피해는 들어가지 않는다. 결함: NaN 피해를 받았다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, DamageIsRejectedWhenItShouldNotCount )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2, false ) );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 2, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance ); // 시작 전
    fixture._match->start();

    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 99, 2, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( -1, 2, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 2, 0.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 2, -5.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 2, std::numeric_limits<float32>::quiet_NaN(), sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 1, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance ); // 같은 팀
    SW_EXPECT_NEAR( 100.0f, fixture.player( 0 )._healthStateMachine.getHealth(), kMatchTolerance );

    SW_EXPECT_NEAR( 40.0f, fixture._match->applyDamage( 0, 2, 40.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_NEAR( 60.0f, fixture.player( 0 )._healthStateMachine.getHealth(), kMatchTolerance );
    SW_EXPECT_NEAR( 10.0f, fixture._match->applyDamage( 0, 0, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance ); // 자기 자신은 같은 팀이 아니라 받는다
}

/**
 * @brief [BattleRoyaleMatchTest] 피해는 맞은 부위의 방어구를 거쳐 들어가고, 부서지면 알린다. 기절한 몸은 방어구가 막지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ArmorFiltersDamageUntilDowned )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    sw::BattleRoyalePlayer* pPlayer = fixture._match->findPlayerMutable( 0 );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SW_REQUIRE_TRUE( pPlayer->_loadout.tryEquipArmor( sw::hashed_string( "helmet" ) ) );
    SW_REQUIRE_TRUE( pPlayer->_loadout.tryEquipArmor( sw::hashed_string( "vest" ) ) );

    SW_EXPECT_NEAR( 10.0f, fixture._match->applyDamage( 0, 2, 20.0f, sw::BattleRoyaleHitZone::Head ), kMatchTolerance );
    SW_EXPECT_NEAR( 10.0f, fixture._match->applyDamage( 0, 2, 20.0f, sw::BattleRoyaleHitZone::Head ), kMatchTolerance ); // 내구도 30 을 다 썼다
    SW_EXPECT_TRUE( fixture.player( 0 )._loadout.getHelmet().isEmpty() );
    const sw::vector<sw::BattleRoyaleEvent> listBroken = fixture.drainType( EventType::ArmorBroken );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBroken.size() );
    SW_EXPECT_EQUAL( static_cast<int32>( sw::BattleRoyaleHitZone::Head ), listBroken[0]._value );
    SW_EXPECT_TRUE( listBroken[0]._other == 2 );

    SW_EXPECT_NEAR( 30.0f, fixture._match->applyDamage( 0, 2, 40.0f, sw::BattleRoyaleHitZone::Body ), kMatchTolerance );
    SW_EXPECT_NEAR( 50.0f, fixture.player( 0 )._healthStateMachine.getHealth(), kMatchTolerance );
    (void)fixture._match->applyDamage( 0, 2, 1000.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_NEAR( 8.0f, fixture._match->applyDamage( 0, 2, 8.0f, sw::BattleRoyaleHitZone::Body ), kMatchTolerance ); // 조끼를 지나지 않는다
    SW_EXPECT_NEAR( 42.0f, fixture.player( 0 )._healthStateMachine.getDownedHealth(), kMatchTolerance );
}

/**
 * @brief [BattleRoyaleMatchTest] 체력이 0 이면 기절하고 출혈로 죽으며, 그 처치는 기절시킨 사람의 것이다. 남은 인원을 알린다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, DownedPlayersBleedOutAndCreditTheKnocker )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    SW_EXPECT_EQUAL( 3, fixture._match->countRemainingPlayers() );
    SW_EXPECT_NEAR( 100.0f, fixture._match->applyDamage( 0, 2, 150.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    SW_EXPECT_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_EQUAL( 2, fixture.player( 0 )._downedBy );
    SW_EXPECT_EQUAL( 1, fixture.player( 2 )._knocks );
    SW_EXPECT_EQUAL( 0, fixture.player( 2 )._kills );
    SW_EXPECT_EQUAL( 3, fixture._match->countRemainingPlayers() ); // 기절도 남은 인원이다
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.drainType( EventType::PlayerDowned ).size() );

    fixture.stepFrames( 40 ); // 출혈 체력 50, 초당 10 — 4 초에는 아직 산다
    SW_EXPECT_TRUE( fixture.player( 0 ).isDowned() );
    fixture.stepFrames( 15 );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_EQUAL( 1, fixture.player( 2 )._kills );
    SW_EXPECT_EQUAL( 2, fixture._match->countRemainingPlayers() );
    const sw::vector<sw::BattleRoyaleEvent> listKilled = fixture.drainType( EventType::PlayerKilled );
    SW_REQUIRE_EQUAL( size_t( 1 ), listKilled.size() );
    SW_EXPECT_TRUE( listKilled[0]._player == 0 );
    SW_EXPECT_TRUE( listKilled[0]._other == 2 );
    SW_EXPECT_EQUAL( 2, listKilled[0]._value );
    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 0, 2, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance ); // 죽은 사람
}

/**
 * @brief [BattleRoyaleMatchTest] 부활은 서 있는 팀원만, 한 번에 한 명에게 붙는다. 붙어 있는 동안 출혈이 멈추고, 다 차면 정해진 체력으로 일어나 자리를 비운다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ReviveRestoresTheDownedTeammate )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    SW_EXPECT_FALSE( fixture._match->beginRevive( 1, 0 ) ); // 아직 기절하지 않았다
    (void)fixture._match->applyDamage( 0, 2, 150.0f, sw::BattleRoyaleHitZone::Limb );

    SW_EXPECT_FALSE( fixture._match->beginRevive( 2, 0 ) ); // 적
    SW_EXPECT_FALSE( fixture._match->beginRevive( 0, 0 ) ); // 자기 자신
    SW_EXPECT_FALSE( fixture._match->beginRevive( 99, 0 ) );
    SW_EXPECT_FALSE( fixture._match->beginRevive( 1, 99 ) );
    SW_EXPECT_TRUE( fixture._match->beginRevive( 1, 0 ) );
    SW_EXPECT_FALSE( fixture._match->beginRevive( 1, 0 ) ); // 이미 붙었다
    SW_EXPECT_EQUAL( 0, fixture.player( 1 )._revivingTarget );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.drainType( EventType::ReviveStarted ).size() );

    fixture.stepFrames( 15 ); // 부활 2 초 중 1.5 초
    SW_EXPECT_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_NEAR( 50.0f, fixture.player( 0 )._healthStateMachine.getDownedHealth(), kMatchTolerance );

    fixture.stepFrames( 10 );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isAlive() );
    SW_EXPECT_NEAR( 50.0f, fixture.player( 0 )._healthStateMachine.getHealth(), kMatchTolerance ); // 최대 × 0.5
    SW_EXPECT_EQUAL( -1, fixture.player( 1 )._revivingTarget );
    SW_EXPECT_EQUAL( -1, fixture.player( 0 )._downedBy );
    const sw::vector<sw::BattleRoyaleEvent> listRevived = fixture.drainType( EventType::PlayerRevived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRevived.size() );
    SW_EXPECT_TRUE( listRevived[0]._player == 0 );
    SW_EXPECT_TRUE( listRevived[0]._other == 1 );
}

/**
 * @brief [BattleRoyaleMatchTest] 둘이 붙으면 혼자보다 빨리 일어난다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, TwoRevivesAreFaster )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 3 ) );
    (void)fixture._match->applyDamage( 0, 3, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture._match->beginRevive( 1, 0 ) );
    SW_REQUIRE_TRUE( fixture._match->beginRevive( 2, 0 ) );
    fixture.stepFrames( 15 ); // 혼자면 2 초가 걸린다
    SW_EXPECT_TRUE( fixture.player( 0 ).isAlive() );
}

/**
 * @brief [BattleRoyaleMatchTest] 적에게 맞으면 부활이 처음부터고 살리던 사람이 풀린다. 환경 피해는 끊지 않는다. 모두 떠나도 처음부터이고 출혈이 다시 흐른다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ReviveInterruptions )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    (void)fixture._match->applyDamage( 0, 2, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture._match->beginRevive( 1, 0 ) );
    fixture.stepFrames( 5 );
    SW_EXPECT_TRUE( fixture.player( 0 )._revive.getProgress() > 0.0f );

    (void)fixture._match->applyDamage( 0, -1, 1.0f, sw::BattleRoyaleHitZone::Limb ); // 환경
    SW_EXPECT_EQUAL( 1, fixture.player( 0 )._revive.getParticipantCount() );

    (void)fixture._match->applyDamage( 0, 2, 1.0f, sw::BattleRoyaleHitZone::Limb ); // 적
    SW_EXPECT_EQUAL( 0, fixture.player( 0 )._revive.getParticipantCount() );
    SW_EXPECT_NEAR( 0.0f, fixture.player( 0 )._revive.getProgress(), kMatchTolerance );
    SW_EXPECT_EQUAL( -1, fixture.player( 1 )._revivingTarget );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.drainType( EventType::ReviveInterrupted ).size() );

    SW_EXPECT_TRUE( fixture._match->beginRevive( 1, 0 ) );
    fixture.stepFrames( 5 );
    fixture._match->endRevive( 1 );
    fixture._match->endRevive( 99 ); // 없는 사람은 아무 일도 없다
    SW_EXPECT_EQUAL( -1, fixture.player( 1 )._revivingTarget );
    SW_EXPECT_NEAR( 0.0f, fixture.player( 0 )._revive.getProgress(), kMatchTolerance );
    const float32 bleedBefore = fixture.player( 0 )._healthStateMachine.getDownedHealth();
    fixture.stepFrames( 5 );
    SW_EXPECT_TRUE( fixture.player( 0 )._healthStateMachine.getDownedHealth() < bleedBefore );
}

/**
 * @brief [BattleRoyaleMatchTest] 살리던 사람이 기절하면 부활이 멈추고 출혈이 흐른다. 서 있는 팀원이 남아 전멸은 아니다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, DownedReviverStops )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 3 ) );
    (void)fixture._match->applyDamage( 0, 3, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture._match->beginRevive( 1, 0 ) );
    (void)fixture._match->applyDamage( 1, 3, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 1 ).isDowned() );
    SW_EXPECT_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_EQUAL( -1, fixture.player( 1 )._revivingTarget );
    SW_EXPECT_EQUAL( 0, fixture.player( 0 )._revive.getParticipantCount() );
    fixture.stepFrames( 5 );
    SW_EXPECT_TRUE( fixture.player( 0 )._healthStateMachine.getDownedHealth() < 50.0f );
}

/**
 * @brief [BattleRoyaleMatchTest] 서 있는 팀원이 없으면 기절한 팀원이 모두 죽어 처치가 기절시킨 쪽에 가고, 팀 순위와 이긴 팀이 정해지며, 끝난 판은 피해도 시간도 받지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, TeamWipeEndsTheMatch )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    (void)fixture._match->applyDamage( 0, 2, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_EXPECT_EQUAL( 3, fixture._match->countRemainingPlayers() );
    (void)fixture._match->applyDamage( 1, 2, 150.0f, sw::BattleRoyaleHitZone::Limb );

    SW_EXPECT_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_TRUE( fixture.player( 1 ).isDead() );
    SW_EXPECT_EQUAL( 2, fixture.player( 2 )._knocks );
    SW_EXPECT_EQUAL( 2, fixture.player( 2 )._kills );
    SW_EXPECT_EQUAL( 1, fixture._match->countRemainingPlayers() );
    SW_EXPECT_TRUE( fixture._match->getMatchState().getPhase() == sw::MatchPhase::Ended );
    SW_EXPECT_TRUE( fixture._match->getMatchState().getWinningTeam() == 1 );

    sw::vector<sw::BattleRoyaleEvent> listAll;
    fixture._match->pollEvents( listAll );
    int32               eliminatedPlacement = 0;
    sw::optional<int32> endedTeam{};
    for ( const sw::BattleRoyaleEvent& event : listAll )
    {
        if ( event._type == EventType::TeamEliminated )
            eliminatedPlacement = event._value;
        else if ( event._type == EventType::MatchEnded )
            endedTeam = event._team;
    }
    SW_EXPECT_EQUAL( 2, eliminatedPlacement );
    SW_EXPECT_TRUE( endedTeam == 1 );

    SW_EXPECT_NEAR( 0.0f, fixture._match->applyDamage( 2, 0, 10.0f, sw::BattleRoyaleHitZone::Limb ), kMatchTolerance );
    const float32 timeBefore = fixture._match->getTime();
    fixture.stepFrames( 5 );
    SW_EXPECT_NEAR( timeBefore, fixture._match->getTime(), kMatchTolerance );
}

/**
 * @brief [BattleRoyaleMatchTest] 죽은 사람의 관전은 살아 있는 팀원을 먼저 고르고, 팀원이 없으면 다른 사람을 돈다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, DeadPlayerSpectatesMatesThenOthers )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 1 ) );
    (void)fixture._match->applyDamage( 0, 1, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDead() );

    const sw::optional<int32> first = fixture._match->findSpectatorTarget( 0, sw::constant::invalid_index::kInt32 );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_TRUE( *first != 0 );
    const sw::optional<int32> second = fixture._match->findSpectatorTarget( 0, *first );
    SW_REQUIRE_TRUE( second.has_value() );
    SW_EXPECT_TRUE( fixture.player( *second ).isDead() == false );
    SW_EXPECT_TRUE( *second != 0 );
}

/**
 * @brief [BattleRoyaleMatchTest] 혼자인 팀은 기절이 곧 죽음이다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, SoloPlayerDiesOnKnock )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 1 ) );
    (void)fixture._match->applyDamage( 0, 1, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_EXPECT_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_EQUAL( 1, fixture.player( 1 )._kills );
    SW_EXPECT_TRUE( fixture._match->getMatchState().getWinningTeam() == 1 );
}

/**
 * @brief [BattleRoyaleMatchTest] 결함: 없는 공격자 번호가 `_downedBy` 에 남아 그 세이브를 읽지 못했다. 없는 번호는 환경으로 치고, 왕복이 된다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, UnknownAttackerCountsAsEnvironment )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    (void)fixture._match->applyDamage( 0, 99, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_EQUAL( -1, fixture.player( 0 )._downedBy );
    const sw::vector<sw::BattleRoyaleEvent> listDowned = fixture.drainType( EventType::PlayerDowned );
    SW_REQUIRE_EQUAL( size_t( 1 ), listDowned.size() );
    SW_EXPECT_FALSE( listDowned[0]._other.has_value() );

    sw::Archive written;
    fixture._match->writeState( written );
    MatchFixture restored;
    SW_REQUIRE_TRUE( restored.loadCatalogs( kMatchXML ) );
    SW_REQUIRE_TRUE( restored.open( 5, &restored._loot ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( restored._match->readState( reading ) );
}

/**
 * @brief [BattleRoyaleMatchTest] 결함: 자기를 기절시켜도 기절시킨 수에 셌다. 처치와 같이 세지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, SelfKnockIsNotCounted )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 2 ) );
    (void)fixture._match->applyDamage( 0, 0, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDowned() );
    SW_EXPECT_EQUAL( 0, fixture.player( 0 )._knocks );
    fixture.stepFrames( 55 );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_EQUAL( 0, fixture.player( 0 )._kills );
}

/**
 * @brief [BattleRoyaleMatchTest] 자기장 피해는 원 밖에서만, 초당 양대로, 방어구 없이 들어가고 부활을 끊지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ZoneDamageIgnoresArmorAndRevives )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kBurnXML, 2 ) );
    SW_REQUIRE_TRUE( fixture._match->findPlayerMutable( 0 )->_loadout.tryEquipArmor( sw::hashed_string( "vest" ) ) );
    const sw::float2 center{ 50.0f, 50.0f };
    fixture._match->setPlayerPosition( 1, center );
    fixture._match->setPlayerPosition( 2, center );
    fixture._match->setPlayerPosition( 99, center ); // 없는 사람은 아무 일도 없다

    fixture.stepFrames( 10 ); // 1 초
    SW_EXPECT_NEAR( 90.0f, fixture.player( 0 )._healthStateMachine.getHealth(), kMatchTolerance );
    SW_EXPECT_NEAR( 100.0f, fixture.player( 1 )._healthStateMachine.getHealth(), kMatchTolerance );
    SW_EXPECT_NEAR( 1000.0f, fixture.player( 0 )._loadout.getVest()._durability, kMatchTolerance );

    (void)fixture._match->applyDamage( 0, 2, 200.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDowned() );
    SW_REQUIRE_TRUE( fixture._match->beginRevive( 1, 0 ) );
    fixture.stepFrames( 10 );
    SW_EXPECT_EQUAL( 1, fixture.player( 0 )._revive.getParticipantCount() );
    SW_EXPECT_NEAR( 40.0f, fixture.player( 0 )._healthStateMachine.getDownedHealth(), kMatchTolerance ); // 출혈은 멈췄고 자기장만 깎는다
}

/**
 * @brief [BattleRoyaleMatchTest] 기절 뒤 자기장에 죽어도 처치는 기절시킨 사람의 것이다. 자기장이 기절시켰으면 귀속이 없다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ZoneDeathKeepsTheKnockCredit )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kBurnXML, 2 ) );
    const sw::float2 center{ 50.0f, 50.0f };
    fixture._match->setPlayerPosition( 1, center );
    fixture._match->setPlayerPosition( 2, center );
    (void)fixture._match->applyDamage( 0, 2, 200.0f, sw::BattleRoyaleHitZone::Limb );
    fixture.stepFrames( 40 ); // 출혈 10 + 자기장 10 = 초당 20, 체력 50
    SW_REQUIRE_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_EQUAL( 1, fixture.player( 2 )._kills );

    MatchFixture environment;
    SW_REQUIRE_TRUE( environment.setUp( kBurnXML, 2 ) );
    environment._match->setPlayerPosition( 1, center );
    environment._match->setPlayerPosition( 2, center );
    (void)environment.drainType( EventType::PlayerKilled );
    environment.stepFrames( 150 ); // 자기장 10 초에 기절, 그 뒤 2.5 초에 죽는다
    SW_REQUIRE_TRUE( environment.player( 0 ).isDead() );
    SW_EXPECT_EQUAL( -1, environment.player( 0 )._downedBy );
    SW_EXPECT_EQUAL( 0, environment.player( 2 )._kills );
    const sw::vector<sw::BattleRoyaleEvent> listKilled = environment.drainType( EventType::PlayerKilled );
    SW_REQUIRE_EQUAL( size_t( 1 ), listKilled.size() );
    SW_EXPECT_FALSE( listKilled[0]._other.has_value() );
}

/**
 * @brief [BattleRoyaleMatchTest] 결함: 판이 끝난 틱에도 남은 사람을 계속 깎아, 이긴 사람이 끝난 뒤에 죽었다. 끝난 틱에서 멈추고 한 팀이 이긴다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, MatchEndStopsTheTick )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kLethalXML, 1 ) ); // 둘 다 원 밖, 한 틱에 200 피해
    (void)fixture.drainType( EventType::PlayerKilled );
    fixture.stepFrames( 1 );
    SW_EXPECT_TRUE( fixture.player( 0 ).isDead() );
    SW_EXPECT_TRUE( fixture.player( 1 ).isAlive() );
    SW_EXPECT_TRUE( fixture._match->getMatchState().getWinningTeam() == 1 );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.drainType( EventType::PlayerKilled ).size() );
}

/**
 * @brief [BattleRoyaleMatchTest] 자기장에 한 틱에 함께 죽으면 체력이 적은 쪽이 먼저 쓰러진다 - 입장 순서로 이기지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ZoneTieLosesByLowerHealth )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kLethalXML, 1 ) );
    (void)fixture._match->findPlayerMutable( 1 )->_healthStateMachine.applyDamage( 10.0f );
    fixture.stepFrames( 1 );
    SW_EXPECT_TRUE( fixture.player( 1 ).isDead() );
    SW_EXPECT_TRUE( fixture.player( 0 ).isAlive() );
    SW_EXPECT_TRUE( fixture._match->getMatchState().getWinningTeam() == 0 );
}

/**
 * @brief [BattleRoyaleMatchTest] 보급 상자는 적힌 시각이 지나면 오름차순으로 떨어져 내용물과 위치를 갖고, 시작 전에는 떨어지지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, SupplyDropsFollowTheSchedule )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 1, false ) );
    fixture.stepFrames( 10 );
    SW_EXPECT_TRUE( fixture._match->getSupplyDrops().empty() );
    SW_EXPECT_NEAR( 0.0f, fixture._match->getTime(), kMatchTolerance );
    fixture._match->start();

    fixture.stepFrames( 3 ); // 0.3 초
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._match->getSupplyDrops().size() );
    const sw::BattleRoyaleSupplyDrop& first = fixture._match->getSupplyDrops()[0];
    SW_REQUIRE_EQUAL( size_t( 1 ), first._listItem.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "gold" ), first._listItem[0]._itemID );
    SW_EXPECT_EQUAL( 2, first._listItem[0]._count );
    SW_EXPECT_EQUAL( -1, first._listItem[0]._spotIndex );
    SW_EXPECT_TRUE( fixture._match->getZone().isInside( first._position ) );

    const sw::vector<sw::BattleRoyaleEvent> listLanded = fixture.drainType( EventType::SupplyDropLanded );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLanded.size() );
    SW_EXPECT_EQUAL( 0, listLanded[0]._value );

    fixture.stepFrames( 3 ); // 0.6 초
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._match->getSupplyDrops().size() );
    fixture.stepFrames( 10 );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._match->getSupplyDrops().size() );
}

/**
 * @brief [BattleRoyaleMatchTest] 없는 팀 · 열지 않은 판에는 사람을 넣지 못한다. 시작하면 남은 인원을 알린다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, AddPlayerNeedsAValidTeam )
{
    static_assert( std::is_default_constructible_v<sw::BattleRoyaleMatch> == false, "카탈로그 없는 판은 만들 수 없다" );

    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kMatchXML, 1, false ) );
    SW_EXPECT_FALSE( fixture._match->addPlayer( 7 ).has_value() );
    SW_EXPECT_FALSE( fixture._match->addPlayer( -1 ).has_value() );
    SW_EXPECT_EQUAL( 2, fixture._match->getPlayerCount() );
    SW_EXPECT_TRUE( fixture._match->findPlayer( 7 ) == nullptr );
    SW_EXPECT_TRUE( fixture._match->findPlayer( -1 ) == nullptr );
    fixture._match->start();
    SW_EXPECT_EQUAL( 2, fixture._match->countRemainingPlayers() );
}

/**
 * @brief [BattleRoyaleMatchTest] 진행 중에 쓰고 읽은 판은 부활 진행 · 장비 · 보급 상자까지 이어져 원본과 같이 굴러간다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, StateRoundTripResumes )
{
    MatchFixture original;
    SW_REQUIRE_TRUE( original.setUp( kMatchXML, 2 ) );
    SW_REQUIRE_TRUE( original._match->findPlayerMutable( 1 )->_loadout.tryEquipArmor( sw::hashed_string( "vest" ), 500.0f ) );
    original._match->setPlayerPosition( 2, sw::float2{ 20.0f, 30.0f } );
    (void)original._match->applyDamage( 0, 2, 150.0f, sw::BattleRoyaleHitZone::Limb );
    SW_REQUIRE_TRUE( original._match->beginRevive( 1, 0 ) );
    original.stepFrames( 3 );

    sw::Archive written;
    original._match->writeState( written );

    MatchFixture restored;
    SW_REQUIRE_TRUE( restored.loadCatalogs( kMatchXML ) );
    SW_REQUIRE_TRUE( restored.open( 999, &restored._loot ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored._match->readState( reading ) );

    SW_EXPECT_EQUAL( 3, restored._match->getPlayerCount() );
    SW_EXPECT_TRUE( restored.player( 0 ).isDowned() );
    SW_EXPECT_EQUAL( 2, restored.player( 0 )._downedBy );
    SW_EXPECT_EQUAL( 0, restored.player( 1 )._revivingTarget );
    SW_EXPECT_NEAR( 500.0f, restored.player( 1 )._loadout.getVest()._durability, kMatchTolerance );
    SW_EXPECT_NEAR( 20.0f, restored.player( 2 )._position._x, kMatchTolerance );
    SW_EXPECT_EQUAL( size_t( 1 ), restored._match->getSupplyDrops().size() );
    SW_EXPECT_NEAR( original._match->getTime(), restored._match->getTime(), kMatchTolerance );
    sw::vector<sw::BattleRoyaleEvent> listEvent;
    restored._match->pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );

    for ( int32 step = 0; step < 30; ++step )
    {
        original.stepFrames( 1 );
        restored.stepFrames( 1 );
        SW_EXPECT_TRUE( original.player( 0 ).isAlive() == restored.player( 0 ).isAlive() );
        SW_EXPECT_NEAR( original.player( 0 )._revive.getProgress(), restored.player( 0 )._revive.getProgress(), kMatchTolerance );
    }
    SW_EXPECT_TRUE( restored.player( 0 ).isAlive() );
    SW_EXPECT_EQUAL( original._match->getSupplyDrops().size(), restored._match->getSupplyDrops().size() );
}

/**
 * @brief [BattleRoyaleMatchTest] 결함: NaN 위치 · 수가 0 이하인 보급 무더기 · 깨진 상자 값을 받아들였다. 범위 밖 처치 · 번호와 잘린 바이트까지 거절하고 판을 그대로 둔다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, ReadRejectsBrokenBytes )
{
    MatchFixture target;
    SW_REQUIRE_TRUE( target.setUp( kMatchXML, 3 ) );
    // 깨진 값은 바이트 오프셋을 세어 덮지 않고, 그 값을 든 판이 쓴 바이트로 만든다 — 상태에 칸이 늘어도 다른 칸을 가리키지 않는다.
    const auto expectRejected = [&target]( const MatchFixture& broken )
    {
        sw::Archive bytes;
        broken._match->writeState( bytes );
        sw::Archive reading( bytes.getData(), bytes.getSize() );
        SW_EXPECT_FALSE( target._match->readState( reading ) );
        SW_EXPECT_EQUAL( 4, target._match->getPlayerCount() );
    };
    const auto expectPlayerRejected = [&expectRejected]( auto breakPlayer )
    {
        MatchFixture broken;
        SW_REQUIRE_TRUE( broken.setUp( kMatchXML, 1 ) );
        breakPlayer( sw::test::ReflectedFieldRead::edit<sw::vector<sw::BattleRoyalePlayer>>( *broken._match, MatchTestAccess::kPlayers ).back() );
        expectRejected( broken );
    };
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();
    expectPlayerRejected( [nan]( sw::BattleRoyalePlayer& player )
    { player._position._x = nan; } );
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._position._y = std::numeric_limits<float32>::infinity(); } );
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._kills = -1; } );
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._knocks = -1; } );
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._downedBy = 2; } ); // 사람은 둘(0, 1)
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._downedBy = -2; } );
    expectPlayerRejected( []( sw::BattleRoyalePlayer& player )
    { player._revivingTarget = 2; } );

    MatchFixture noDrop;
    SW_REQUIRE_TRUE( noDrop.setUp( kMatchXML, 1 ) );
    sw::Archive written;
    noDrop._match->writeState( written );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target._match->readState( truncated ) );

    const auto expectDropRejected = [&expectRejected]( auto breakDrop )
    {
        MatchFixture broken;
        SW_REQUIRE_TRUE( broken.setUp( kMatchXML, 1 ) );
        broken.stepFrames( 3 );
        sw::vector<sw::BattleRoyaleSupplyDrop>& listDrop = sw::test::ReflectedFieldRead::edit<sw::vector<sw::BattleRoyaleSupplyDrop>>( *broken._match, MatchTestAccess::kSupplyDrops );
        SW_REQUIRE_EQUAL( size_t( 1 ), listDrop.size() );
        SW_REQUIRE_FALSE( listDrop[0]._listItem.empty() );
        breakDrop( listDrop[0] );
        expectRejected( broken );
    };
    expectDropRejected( [nan]( sw::BattleRoyaleSupplyDrop& drop )
    { drop._position._x = nan; } );
    expectDropRejected( []( sw::BattleRoyaleSupplyDrop& drop )
    { drop._listItem.back()._count = 0; } );
    expectDropRejected( []( sw::BattleRoyaleSupplyDrop& drop )
    { drop._listItem.back()._count = -3; } );
    expectDropRejected( []( sw::BattleRoyaleSupplyDrop& drop )
    { drop._listItem.back()._quality = -1; } ); // 품질은 0 이상

    MatchFixture withDrop;
    SW_REQUIRE_TRUE( withDrop.setUp( kMatchXML, 1 ) );
    withDrop.stepFrames( 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), withDrop._match->getSupplyDrops().size() );
    sw::Archive dropWritten;
    withDrop._match->writeState( dropWritten );
    sw::Archive whole( dropWritten.getData(), dropWritten.getSize() );
    SW_EXPECT_TRUE( target._match->readState( whole ) );
    SW_EXPECT_EQUAL( 2, target._match->getPlayerCount() );
}

/**
 * @brief [BattleRoyaleMatchTest] 결정성: 피해 · 방어구 · 기절 · 부활 · 보급 상자를 걸음 번호로 지나면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, MatchDeterminism )
{
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.loadCatalogs( kMatchXML ) );
    const auto makeMatch = [&fixture]() -> sw::unique_ptr<sw::BattleRoyaleMatch>
    {
        sw::optional<sw::BattleRoyaleMatch> made = sw::BattleRoyaleMatch::make( fixture._catalog, fixture._items, &fixture._loot, 5, fixture._terrain );
        if ( made.has_value() == false )
            return nullptr;
        sw::unique_ptr<sw::BattleRoyaleMatch> pMatch = sw::make_unique<sw::BattleRoyaleMatch>( std::move( *made ) );
        sw::BattleRoyaleMatch&                match  = *pMatch;
        const int32                           teamA  = match.addTeam( sw::hashed_string( "A" ) );
        const int32                           teamB  = match.addTeam( sw::hashed_string( "B" ) );
        const bool                            bPlayersAdded = match.addPlayer( teamA ) == 0 && match.addPlayer( teamA ) == 1 && match.addPlayer( teamB ) == 2;
        if ( bPlayersAdded == false )
            return nullptr;
        if ( match.findPlayerMutable( 0 )->_loadout.tryEquipArmor( sw::hashed_string( "helmet" ), 30.0f ) == false )
            return nullptr;
        match.start();
        return pMatch;
    };
    const auto step = []( sw::BattleRoyaleMatch& match, int32 stepIndex )
    {
        const float32 offset = static_cast<float32>( stepIndex % 20 );
        match.setPlayerPosition( 0, sw::float2{ 40.0f + offset, 50.0f } );
        match.setPlayerPosition( 2, sw::float2{ 60.0f, 50.0f - offset } );
        if ( stepIndex % 12 == 0 )
            (void)match.applyDamage( 0, 2, 40.0f, stepIndex % 24 == 0 ? sw::BattleRoyaleHitZone::Head : sw::BattleRoyaleHitZone::Limb );
        if ( stepIndex % 20 == 5 )
            (void)match.beginRevive( 1, 0 );
        if ( stepIndex % 25 == 10 )
            (void)match.applyDamage( 2, 1, 20.0f, sw::BattleRoyaleHitZone::Body );
        match.update( sw::GameSeconds{ kMatchStep } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministicMade<sw::BattleRoyaleMatch>( makeMatch, step, 200 ) );
}

/**
 * @brief [BattleRoyaleMatchTest] 자기장 씨앗이 `mix32( 시드 ^ 상수 )` 이면 시드가 그 상수일 때 0(난수의 고정점)이라 단언에 걸린다 — 어느 시드로도 연다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, SurvivesSeedEqualToMixConstant )
{
    const sw::BattleRoyaleCatalog catalog;
    const sw::ItemCatalog         items{};
    const sw::AllowAllTerrain     terrain{};
    SW_EXPECT_TRUE( sw::BattleRoyaleMatch::make( catalog, items, nullptr, 0x5a4f4e45u, terrain ).has_value() ); // 보급 상자를 적지 않은 카탈로그는 전리품이 없다
}

/**
 * @brief [BattleRoyaleMatchTest] 보급 상자 시각을 적은 카탈로그에 전리품 카탈로그를 주지 않거나 그 표가 없으면 판을 열지 않는다 — 빈 상자를 떨어뜨리지 않는다
 */
SW_TEST_CASE( BattleRoyaleMatchTest, SupplyDropsNeedTheirLootTable )
{
    SW_EXPECT_LOG( "BattleRoyaleMatch.SupplyDropNoTable" );
    MatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.loadCatalogs( kMatchXML ) );
    const sw::LootCatalog empty{};
    SW_EXPECT_FALSE( fixture.open( 5, nullptr ) );
    SW_EXPECT_FALSE( fixture.open( 5, &empty ) );
    SW_EXPECT_TRUE( fixture.open( 5, &fixture._loot ) );
}

SW_TEST_FILE_END()
