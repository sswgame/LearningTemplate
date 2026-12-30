#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternInteractionComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternStore.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestWesternOutlaw )

// WesternOutlawTest — 행동 하나가 명예 · 법 · 생존 · 사냥으로 나뉘는 길, 시계로 흐르는 코어 · 현상금, 상태 왕복. 씬 없이 돈다. 키트 Game_OpenWorldWestern(nogpu).

using namespace sw;

namespace
{
    constexpr const utf8* kOutlawXML = R"(<WesternCatalog currency="Dollar" extraHitPenalty="1">
  <Crime id="theft" reportTime="1" bounty="25" wanted="1" reputation="-20"/>
  <Crime id="jailbreak" reportTime="1" bounty="30" wanted="2"/>
  <Region id="frontier" wantedCooldown="2" disguiseScale="2" maskedBountyScale="0.5" bountyDecayPerDay="5" maxWanted="3" bailScale="1" escapeCrime="jailbreak"/>
  <Pursuit level="1" name="Search" lawmen="2"/>
  <Pursuit level="2" name="Posse" lawmen="2" shootOnSight="true"/>
  <Pursuit level="3" name="Bounty Hunters" lawmen="2" bountyHunter="true"/>
  <Honor min="-1000" max="1000" start="0">
    <Tier name="Outlaw" min="-1000" discount="-0.1" flag="honor_low"/>
    <Tier name="Neutral" min="-200"/>
    <Tier name="Hero" min="200" discount="0.5" flag="honor_high"/>
    <Action id="help" delta="25"/>
    <Action id="saint" delta="300"/>
    <Action id="threaten" delta="-30"/>
  </Honor>
  <Survival comfortMin="-100" comfortMax="100" coreDrain="1.5" temperatureDrain="0" minRegenScale="0.2" healthRegenDelay="4" staminaRegenDelay="1" deadEyeRegenDelay="2" exhaustRatio="0.2"/>
  <Animal id="deer" size="Medium" quality="3" pelt="30" carcass="10" decayHours="48" loot="venison"/>
  <HitZone id="head" penalty="0"/>
  <PeltGrade scales="0,0.3,0.6,1"/>
  <SlowAim level="1" timeScale="0.5" marks="2"/>
  <WeaponCare foulPerShot="25" dirtyAt="100" starPenalty="1" cleanCost="3"/>
  <Store bagItem="paper_bag" styleCategories="Hair"/>
  <Business id="saloon" price="10" income="4" periodDays="2" owner="rancher"/>
</WesternCatalog>)";

    // 음식 · 옷 · 사냥 무기는 아이템 조각이다. 전리품 meat 는 적지 않아 가방에서 겹치지 않는다(겹침 수 1).
    constexpr const utf8* kOutlawItemsXML = R"(<ItemCatalog>
  <Item id="jerky"><WesternFood healthCore="25" staminaCore="25"/></Item>
  <Item id="duster"><WesternClothing warmth="5"/></Item>
  <Item id="bandana"><WesternClothing warmth="1" mask="true"/></Item>
  <Item id="rifle"><WesternHuntWeapon sizes="Medium,Large"/></Item>
</ItemCatalog>)";

    // 쫓기는 판: 첫 추적 단계부터 현상금 사냥꾼이라 숨어도 수배가 식지 않고, 잡은 사체는 말에 실어야 가진 것이 된다(한 구). 전리품 표를 적은 동물은 없다.
    constexpr const utf8* kHuntedXML = R"(<WesternCatalog currency="Dollar" extraHitPenalty="1">
  <Crime id="warrant" reportTime="1" bounty="60" wanted="1" reputation="-20"/>
  <Region id="frontier" wantedCooldown="2" bountyDecayPerDay="0" maxWanted="3"/>
  <Pursuit level="1" name="Bounty Hunters" lawmen="2" bountyHunter="true"/>
  <Honor min="-1000" max="1000" start="0">
    <Tier name="Neutral" min="-1000"/>
  </Honor>
  <Survival comfortMin="-100" comfortMax="100" coreDrain="1.5" temperatureDrain="0" minRegenScale="0.2" healthRegenDelay="4" staminaRegenDelay="1" deadEyeRegenDelay="2" exhaustRatio="0.2"/>
  <Animal id="deer" size="Medium" quality="3" pelt="30" carcass="40" decayHours="48"/>
  <HitZone id="head" penalty="0"/>
  <PeltGrade scales="0,0.3,0.6,1"/>
  <SlowAim level="1" timeScale="0.5" marks="2"/>
  <Haul capacity="1"/>
</WesternCatalog>)";

    constexpr const utf8* kOutlawLootXML =R"(<LootCatalog><Table id="venison"><Entry item="meat" min="2"/></Table></LootCatalog>)";

    constexpr const utf8* kOutlawShopXML = R"(<ShopCatalog>
  <Shop id="general" currency="Dollar" buybackLimit="0" restockDays="1"><Stock item="jerky" price="2" count="4" restock="4"/></Shop>
</ShopCatalog>)";

    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 치명 오류로 멈춘다).
    constexpr const utf8* kLawField        = "_law";
    constexpr const utf8* kDisguisedField = "_bDisguised";

    /** @brief 변장 중인지입니다(무법자가 든 법 상태의 `_bDisguised` 칸). */
    bool isDisguised( const WesternOutlaw& outlaw )
    {
        const LawState& law = test::ReflectedFieldRead::readReference<LawState>( outlaw, kLawField );
        return test::ReflectedFieldRead::read<uint8>( law, kDisguisedField ) != SW_FALSE;
    }

    /** @brief 판 상태 대신 자기 객체를 빌려 주는 판입니다. */
    struct OutlawFixture
    {
        WesternCatalog  _catalog{};
        Wallet          _wallet{};
        ReputationState _reputation{ _catalog.getHonorReputation() }; ///< 카탈로그의 명예 세력 표를 빌린다(읽기는 생성자 몸통이 한다 — 표의 주소는 그대로다)
        GameFlags       _flags{};
        WorldClock      _clock{};
        WeatherState    _weather{}; ///< 날씨 줄이 없다 — 기온은 지역 값 그대로다
        LootCatalog     _loot{};
        ItemCatalog     _items{}; ///< 음식 · 옷 · 무기 조각만 있는 판
        Inventory       _bag{ _items, 4 }; ///< 카탈로그는 빌리기만 한다 — 아래 생성자 본문이 읽는다
        optional<WesternOutlaw> _outlaw{};

        explicit OutlawFixture( const utf8* pCatalogXML = kOutlawXML )
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( pCatalogXML, "WesternOutlawTest" ) );
            SW_REQUIRE_TRUE( _clock.initialize( WorldClockRules{} ) );
            SW_REQUIRE_TRUE( _loot.loadFromDetachedText( kOutlawLootXML, "WesternOutlawTestLoot" ) );
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kOutlawItemsXML, "WesternOutlawTestItems" ) );
            _outlaw = WesternOutlaw::make( _catalog, _items, &_loot, _wallet, _reputation, _clock, _flags, _weather, &_bag, hashed_string( "frontier" ), 20.0f, AIPerceptionSettings{} );
            SW_REQUIRE_TRUE( _outlaw.has_value() );
        }

        /** @brief 빌려 준 판 상태(시계 · 지갑 · 평판 · 플래그 · 가방)와 무법자를 함께 싣습니다 — 결정성 테스트가 판 전체로 쓴다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            io.value( _clock );
            io.value( _wallet );
            io.value( _reputation );
            io.value( _flags );
            io.value( _bag );
            io.value( *_outlaw );
        }

        [[nodiscard]] bool doDeed( WesternInteractionType type, const utf8* pID = "", const vector<LawWitness>& listWitness = {} )
        {
            WesternInteraction deed;
            deed._type   = type;
            deed._id     = hashed_string( pID );
            deed._weapon = hashed_string( "rifle" );
            deed._zone   = hashed_string( "head" );
            return _outlaw->performInteraction( deed, listWitness );
        }

        static LawWitness makeWitness( uint64 witnessID, bool bLawman )
        {
            LawWitness witness;
            witness._id       = witnessID;
            witness._position = float3{ 0.0f, 0.0f, 3.0f };
            witness._forward  = float3{ 0.0f, 0.0f, -1.0f }; // 원점을 본다
            witness._bLawman  = bLawman ? SW_TRUE : SW_FALSE;
            return witness;
        }
    };
} // namespace

/** @brief [WesternOutlawTest] 데드아이 표시와 신고 대기의 목격자 id 는 쓸 때 기록되고, 읽을 때 표의 새 id 가 된다(다른 실행에서 옛 id 를 읽지 않는다) */
SW_TEST_CASE( WesternOutlawTest, StateRemapsObjectIDs )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 71, false ) } ) );
    WesternSurvival& survival = fixture._outlaw->getMutableSurvival();
    SW_REQUIRE_TRUE( survival.activateSlowAim() );
    SW_REQUIRE_TRUE( survival.markTarget( 72 ) );

    vector<uint64> listRecorded;
    Archive        written;
    written.setObjectIDRecord( &listRecorded );
    fixture._outlaw->writeState( written );
    SW_EXPECT_TRUE( listRecorded == ( vector<uint64>{ 72, 71 } ) );

    ObjectIDRemap remap;
    remap._mapObjectID.insert_or_assign( uint64{ 71 }, uint64{ 171 } );
    remap._mapObjectID.insert_or_assign( uint64{ 72 }, uint64{ 172 } );
    Archive reading( written.getData(), written.getSize() );
    reading.setObjectIDRemap( &remap );
    SW_REQUIRE_TRUE( fixture._outlaw->readState( reading ) );
    SW_EXPECT_TRUE( fixture._outlaw->getSurvival().getMarks() == vector<uint64>{ 172 } );

    // 다시 쓰면 옮긴 id 가 실린다 — 목격자 id 도 옮겨졌다
    vector<uint64> listAfter;
    Archive        again;
    again.setObjectIDRecord( &listAfter );
    fixture._outlaw->writeState( again );
    SW_EXPECT_TRUE( listAfter == ( vector<uint64>{ 172, 171 } ) );
}

/** @brief [WesternOutlawTest] 시민이 본 범죄는 명예를 바로 깎고, 신고 시간 뒤에 현상금과 수배가 오른다 */
SW_TEST_CASE( WesternOutlawTest, WitnessedCrimeReportsAfterItsTime )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 1, false ) } ) );
    SW_EXPECT_EQUAL( -20, fixture._outlaw->getHonorValue() );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->countPendingReports() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() );
    fixture._outlaw->update( GameSeconds{ 1.1f } );
    SW_EXPECT_EQUAL( 25, fixture._outlaw->getBounty() );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );

    // 로그를 남긴 알림을 디렉터가 다시 꺼낼 수 있다(소리).
    vector<LawEvent> listEvent;
    fixture._outlaw->pollLawEvents( listEvent );
    const auto countOfType = [&listEvent]( LawEvent::Type type )
    {
        int32 count = 0;
        for ( const LawEvent& event : listEvent )
        {
            count += event._type == type ? 1 : 0;
        }
        return count;
    };
    SW_EXPECT_EQUAL( 1, countOfType( LawEvent::Type::Witnessed ) );
    SW_EXPECT_EQUAL( 1, countOfType( LawEvent::Type::Reported ) );
    SW_EXPECT_EQUAL( 1, countOfType( LawEvent::Type::WantedRaised ) );
}

/** @brief [WesternOutlawTest] 누가 본 범죄만 법에 자리를 알리고, 경보가 울리는 범죄는 목격자 없이 신고된다 */
SW_TEST_CASE( WesternOutlawTest, OnlySeenCrimesTellTheLawWhereToGo )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft" ) );
    SW_EXPECT_FALSE( fixture._outlaw->takeSighting().has_value() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 1, false ) } ) );
    SW_EXPECT_TRUE( fixture._outlaw->takeSighting().has_value() );

    OutlawFixture   alarmed;
    WesternInteraction deed;
    deed._type   = WesternInteractionType::Crime;
    deed._id     = hashed_string( "theft" );
    deed._bAlarm = SW_TRUE;
    SW_REQUIRE_TRUE( alarmed._outlaw->performInteraction( deed, {} ) );
    SW_EXPECT_EQUAL( 25, alarmed._outlaw->getBounty() );
    SW_EXPECT_TRUE( alarmed._outlaw->takeSighting().has_value() );
}

/** @brief [WesternOutlawTest] 아무도 안 본 범죄도 명예는 깎이지만 현상금은 없다, 모르는 범죄는 거절한다 */
SW_TEST_CASE( WesternOutlawTest, UnseenCrimeCostsOnlyHonor )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft" ) );
    fixture._outlaw->update( GameSeconds{ 5.0f } );
    SW_EXPECT_EQUAL( -20, fixture._outlaw->getHonorValue() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Crime, "arson" ) );
}

/** @brief [WesternOutlawTest] 항복하면 갇히고(가게 행동도 거절), 탈옥은 현상금을 올리고, 형기는 시계를 건너뛰며, 보석은 돈이 있어야 한다. 갇힘은 저장에 남는다 */
SW_TEST_CASE( WesternOutlawTest, SurrenderServeBailAndEscape )
{
    OutlawFixture   fixture;
    ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( kOutlawShopXML, "WesternOutlawTestShop" ) );
    SW_REQUIRE_NOT_NULL( fixture._catalog.findStore() );
    WesternStore store{ *fixture._catalog.findStore(), shops, fixture._items, hashed_string( "general" ), fixture._wallet, fixture._bag };
    WesternInteraction  pick;
    pick._type                 = WesternInteractionType::PickGoods;
    pick._id                   = hashed_string( "jerky" );
    const auto commitAndReport = [&fixture]()
    {
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 1, false ) } ) );
        fixture._outlaw->update( GameSeconds{ 1.1f } );
    };
    const auto reload = [&fixture]()
    {
        Archive written;
        fixture._outlaw->writeState( written );
        ObjectIDRemap remap; // 빈 표 — 플레이어의 구금 열쇠는 오브젝트 id 가 아니라 옮기지 않는다
        Archive       reading( written.getData(), written.getSize() );
        reading.setObjectIDRemap( &remap );
        SW_REQUIRE_TRUE( fixture._outlaw->readState( reading ) );
    };
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Surrender ) ); // 현상금이 없다
    commitAndReport();
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Surrender ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getSentenceDays() );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Crime, "theft" ) ); // 갇힌 동안
    SW_EXPECT_FALSE( fixture._outlaw->performInteraction( pick, {}, &store ) );   // 가게 행동도 같다
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::HonorAction, "help" ) ); // 갇힘 표에서 꺼진 종류는 밖에서 되던 것도 거절이다
    SW_EXPECT_TRUE( fixture.doDeed( WesternInteractionType::Eat, "jerky" ) );         // 켜진 종류(먹기 · 형기 · 보석 · 탈옥)만 된다

    (void)fixture._outlaw->takeSighting(); // 앞 절도가 남긴 자리를 비운다
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Escape ) );
    SW_EXPECT_TRUE( fixture._outlaw->takeSighting().has_value() ); // 탈옥은 법이 바로 안다
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getSentenceDays() );
    SW_EXPECT_EQUAL( 30, fixture._outlaw->getBounty() );
    SW_EXPECT_TRUE( fixture._outlaw->performInteraction( pick, {}, &store ) );

    WesternInteraction surrender;
    surrender._type = WesternInteractionType::Surrender;
    SW_REQUIRE_TRUE( fixture._outlaw->performInteraction( surrender, {}, &store ) );
    SW_EXPECT_TRUE( store.getBasketItems().isEmpty() ); // 갇히면 계산 안 한 물건은 진열로 돌아간다(갇힌 채 들고 나갈 수 없다)
    SW_REQUIRE_EQUAL( 2, fixture._outlaw->getSentenceDays() );
    reload();
    SW_EXPECT_EQUAL( 2, fixture._outlaw->getSentenceDays() );

    const float32 staminaBefore = fixture._outlaw->getSurvival().getCore( WesternCore::Stamina );
    const int32   dayBefore     = fixture._outlaw->getDay();
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::ServeSentence ) );
    SW_EXPECT_EQUAL( dayBefore + 2, fixture._outlaw->getDay() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getSentenceDays() );

    reload(); // 다음 `update` 전에 저장해도 형기 몫은 남는다
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 2, fixture._outlaw->getFrameDayCount() ); // 가게 재입고 · 흔적은 형기의 날을 본다
    SW_EXPECT_NEAR( staminaBefore, fixture._outlaw->getSurvival().getCore( WesternCore::Stamina ), MathUtil::kLooseEpsilon ); // 형기 동안 코어는 깎이지 않는다
    commitAndReport();
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Surrender ) );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::PayBail ) ); // 돈이 없다
    (void)fixture._wallet.add( hashed_string( "Dollar" ), 40 );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::PayBail ) );
    SW_EXPECT_EQUAL( int64{ 15 }, fixture._outlaw->getMoney() );
}

/** @brief [WesternOutlawTest] 보안관이 보는 동안 수배가 식지 않고, 안 보면 식는다 */
SW_TEST_CASE( WesternOutlawTest, LawSightKeepsTheWantedLevel )
{
    OutlawFixture                    fixture;
    const vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ) };
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    fixture._outlaw->updateSeenByLaw( float3{}, listLaw );
    fixture._outlaw->update( GameSeconds{ 5.0f } );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    fixture._outlaw->updateSeenByLaw( float3{ 100.0f, 0.0f, 0.0f }, listLaw );
    fixture._outlaw->update( GameSeconds{ 2.5f } );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getWantedLevel() );
}

/** @brief [WesternOutlawTest] 사냥 → 가죽 → 팔기: 센트는 달러로 내리고 명예 단계의 할인 비율만큼 더 쳐준다 */
SW_TEST_CASE( WesternOutlawTest, HuntSkinSellPaysInTheCatalogCurrency )
{
    OutlawFixture fixture;
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::SellPelts ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getCarcassCount() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getPeltCount() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellPelts ) );
    SW_EXPECT_EQUAL( int64{ 30 }, fixture._outlaw->getMoney() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getPeltCount() );

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::HonorAction, "saint" ) ); // Hero: 할인 0.5 → 값의 1.5 배
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellPelts ) );
    SW_EXPECT_EQUAL( int64{ 75 }, fixture._outlaw->getMoney() );
}

/** @brief [WesternOutlawTest] 결함: 썩은 사체는 손질이 거절되는데 지우는 길이 없어 사체 수에 영원히 남았다. 시계가 썩는 시간을 넘기면 버린다 */
SW_TEST_CASE( WesternOutlawTest, RottenCarcassIsDropped )
{
    OutlawFixture fixture;
    fixture._outlaw->update( GameSeconds{ 0.0f } ); // 시계를 잡는다
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    fixture._clock.advanceMinutes( 47.0f * 60.0f );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getCarcassCount() ); // 사슴은 48 시간에 썩는다
    fixture._clock.advanceMinutes( 2.0f * 60.0f );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Skin ) );
}

/**
 * @brief [WesternOutlawTest] 달러로 내리고 남은 센트는 다음 판매에 그대로 더해진다(명예 배율을 다시 받지 않는다)
 * @details 별 하나 가죽(9 달러)을 Hero 배율 1.5 로 여섯 번 팔면 13.5 × 6 = 81 달러다. 남은 센트를 배율 앞에 더하면 50 센트가 다시 곱해져 82 달러가 된다.
 */
SW_TEST_CASE( WesternOutlawTest, PeltCentsCarryIsNotScaledTwice )
{
    SW_EXPECT_LOG( "WesternOutlaw.BagFull" ); // 손질마다 고기 둘이 네 칸 가방에 들어 셋째 손질부터 남는다
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::HonorAction, "saint" ) );
    for ( int32 sale = 1; sale <= 6; ++sale )
    {
        WesternInteraction hunt;
        hunt._type     = WesternInteractionType::Hunt;
        hunt._id       = hashed_string( "deer" );
        hunt._weapon   = hashed_string( "rifle" );
        hunt._zone     = hashed_string( "head" );
        hunt._hitCount = 3; // 추가 타격 둘이 별 셋을 하나로 깎는다(extraHitPenalty 1)
        SW_REQUIRE_TRUE( fixture._outlaw->performInteraction( hunt, {} ) );
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellPelts ) );
        SW_EXPECT_EQUAL( int64{ sale * 1350 / 100 }, fixture._outlaw->getMoney() );
        // 때가 쌓이면 별이 깎인다 — 손질 값만큼 넣고 닦아 돈은 그대로 둔다
        (void)fixture._wallet.add( fixture._catalog.getCurrency(), fixture._catalog.getWeaponCare()._cleanCost );
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::CleanWeapon ) );
    }
}

/** @brief [WesternOutlawTest] 현상금은 수배가 식은 뒤에 내고 돈이 모자라면 거절한다 */
SW_TEST_CASE( WesternOutlawTest, PayBountyNeedsCalmAndMoney )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 2, true ) } ) );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::PayBounty ) ); // 쫓기는 중
    fixture._outlaw->update( GameSeconds{ 2.5f } );
    SW_REQUIRE_EQUAL( 0, fixture._outlaw->getWantedLevel() );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::PayBounty ) ); // 돈이 없다
    fixture._wallet.add( fixture._catalog.getCurrency(), 40 );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::PayBounty ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() );
    SW_EXPECT_EQUAL( int64{ 15 }, fixture._outlaw->getMoney() );
}

/** @brief [WesternOutlawTest] 빌린 시계가 흐른 만큼 코어가 줄고 현상금이 날마다 식으며, 먹으면 코어가 오른다 */
SW_TEST_CASE( WesternOutlawTest, ClockDrainsCoresAndDecaysBounty )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 2, true ) } ) );
    fixture._outlaw->update( GameSeconds{ 0.0f } ); // 시계를 잡는다
    SW_REQUIRE_EQUAL( 25, fixture._outlaw->getBounty() );
    const float32 coreBefore = fixture._outlaw->getSurvival().getCore( WesternCore::Health );
    fixture._clock.advanceMinutes( 24.0f * 60.0f );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    const float32 coreAfter = fixture._outlaw->getSurvival().getCore( WesternCore::Health );
    SW_EXPECT_TRUE( coreAfter < coreBefore - 30.0f ); // 시간당 1.5
    SW_EXPECT_EQUAL( 20, fixture._outlaw->getBounty() );

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Eat, "jerky" ) );
    SW_EXPECT_TRUE( fixture._outlaw->getSurvival().getCore( WesternCore::Health ) > coreAfter + 20.0f );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::Eat, "dynamite" ) );
}

/** @brief [WesternOutlawTest] 옷을 갈아입으면 보온이 오르고 변장이 된다 */
SW_TEST_CASE( WesternOutlawTest, ChangingClothesWarmsAndDisguises )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::ChangeClothes, "duster" ) );
    SW_EXPECT_EQUAL( 5.0f, fixture._outlaw->getSurvival().computeWarmth() );
    SW_EXPECT_TRUE( isDisguised( *fixture._outlaw ) );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::ChangeClothes, "kimono" ) );
}

/** @brief [WesternOutlawTest] 명예 단계에 맞춰 대사 플래그가 켜진다 */
SW_TEST_CASE( WesternOutlawTest, HonorTierSetsDialogueFlags )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::HonorAction, "saint" ) );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1, fixture._flags.getFlag( sw::test::TestRunner::declareTestFlag( "honor_high" ) ) );
}

/** @brief [WesternOutlawTest] 상태 왕복: 수배 · 현상금 · 사체 · 가죽 · 코어가 그대로 돌아오고, 깨진 바이트는 상태를 바꾸지 않는다 */
SW_TEST_CASE( WesternOutlawTest, StateRoundTrip )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 2, true ) } ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    Archive written;
    fixture._outlaw->writeState( written );

    OutlawFixture other;
    Archive   reader( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( other._outlaw->readState( reader ) );
    SW_EXPECT_EQUAL( fixture._outlaw->getBounty(), other._outlaw->getBounty() );
    SW_EXPECT_EQUAL( fixture._outlaw->getWantedLevel(), other._outlaw->getWantedLevel() );
    SW_EXPECT_EQUAL( 1, other._outlaw->getCarcassCount() );
    SW_EXPECT_EQUAL( 2, other._outlaw->getPeltCount() );

    OutlawFixture untouched;
    SW_REQUIRE_TRUE( untouched.doDeed( WesternInteractionType::Hunt, "deer" ) );
    const uint8 arrBroken[4] = { 1, 2, 3, 4 };
    Archive     broken( arrBroken, sizeof( arrBroken ) );
    SW_EXPECT_FALSE( untouched._outlaw->readState( broken ) );
    SW_EXPECT_EQUAL( 1, untouched._outlaw->getCarcassCount() );
}

/** @brief [WesternOutlawTest] 다시 읽힌 카탈로그에 묶고 같은 상태를 읽으면 지난 현상금은 남고 다음 범죄는 새 수치로 쌓인다 */
SW_TEST_CASE( WesternOutlawTest, RebindingTheCatalogAppliesTheNewNumbers )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 1, false ) } ) );
    fixture._outlaw->update( GameSeconds{ 1.1f } );
    SW_REQUIRE_EQUAL( 25, fixture._outlaw->getBounty() );
    Archive written;
    fixture._outlaw->writeState( written );

    string            text{ kOutlawXML };
    const string_view oldBounty = R"(bounty="25")";
    text.replace( text.find( oldBounty ), oldBounty.size(), R"(bounty="40")" );
    WesternCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( text, "WesternOutlawTestReloaded" ) );
    fixture._outlaw->relinkCatalog( reloaded, fixture._items );
    Archive reader( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( fixture._outlaw->readState( reader ) );
    SW_EXPECT_EQUAL( 25, fixture._outlaw->getBounty() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 3, false ) } ) );
    fixture._outlaw->update( GameSeconds{ 1.1f } );
    SW_EXPECT_EQUAL( 65, fixture._outlaw->getBounty() );
}

/**
 * @brief [WesternOutlawTest] 손질은 동물의 전리품 테이블을 굴려 빌린 가방에 넣는다 — 가죽과 함께 고기가 든다
 * @details 예전에는 전리품 카탈로그를 넘기지 않아 가죽만 얻었다. 변이: `skin` 에 전리품 카탈로그 대신 nullptr 를 넘기면 단언이 진다.
 */
SW_TEST_CASE( WesternOutlawTest, SkinningRollsTheLootTableIntoTheBag )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getPeltCount() );
    SW_EXPECT_EQUAL( 2, fixture._bag.getItemCount( "meat" ) );
}

/**
 * @brief [WesternOutlawTest] 결정성: 범죄 · 목격 · 법의 시선 · 사냥 · 손질(전리품 난수) · 팔기 · 먹기 · 옷 · 현상금 · 흐르는 시계를 걸음 번호로 돌린 판은 같은 바이트를 내고, 중간에 쓰고 읽은 판도 같게 이어 돈다
 */
SW_TEST_CASE( WesternOutlawTest, OutlawDeterminism )
{
    SW_EXPECT_LOG( "WesternOutlaw.BagFull" ); // 120 걸음 동안 사냥 · 가죽 벗기기가 되풀이돼 가방이 찬다 — 규칙대로 남긴 고기를 알리는 경고다
    const auto setup = []( OutlawFixture& )
    { return true; }; // 판은 `OutlawFixture` 의 생성자가 같은 카탈로그 · 시계로 연다
    const auto step = []( OutlawFixture& fixture, int32 stepIndex )
    {
        const vector<LawWitness> listWitness{ OutlawFixture::makeWitness( 10 + static_cast<uint64>( stepIndex ), stepIndex % 20 == 1 ) };
        if ( stepIndex % 10 == 1 )
            (void)fixture.doDeed( WesternInteractionType::Crime, "theft", listWitness );
        if ( stepIndex % 9 == 4 )
            fixture._outlaw->updateSeenByLaw( stepIndex % 18 == 4 ? float3{} : float3{ 100.0f, 0.0f, 0.0f }, { OutlawFixture::makeWitness( 2, true ) } );
        if ( stepIndex % 7 == 3 )
            (void)fixture.doDeed( WesternInteractionType::Hunt, "deer" );
        if ( stepIndex % 7 == 5 )
            (void)fixture.doDeed( WesternInteractionType::Skin );
        if ( stepIndex % 14 == 6 )
            (void)fixture.doDeed( WesternInteractionType::SellPelts );
        if ( stepIndex % 11 == 8 )
            (void)fixture.doDeed( WesternInteractionType::HonorAction, "help" );
        if ( stepIndex % 25 == 12 )
            (void)fixture.doDeed( WesternInteractionType::Eat, "jerky" );
        if ( stepIndex == 40 )
            (void)fixture.doDeed( WesternInteractionType::ChangeClothes, "duster" );
        if ( stepIndex % 30 == 29 )
            (void)fixture.doDeed( WesternInteractionType::PayBounty );
        if ( stepIndex % 2 == 0 )
            fixture._clock.advanceMinutes( 45.0f ); // 시계는 `update` 사이에 흐른다 — 저장이 그 사이에 걸려도 읽은 판이 같은 시간을 받는다
        fixture._outlaw->update( GameSeconds{ 0.5f } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<OutlawFixture>( setup, step, 120 ) );
}

/** @brief [WesternOutlawTest] 전리품을 적은 동물이 있는데 전리품 카탈로그나 가방이 없으면 오류를 남기고 시작하지 않는다 */
SW_TEST_CASE( WesternOutlawTest, LootAnimalsNeedALootCatalogAndABag )
{
    SW_EXPECT_LOG( "WesternOutlaw.LootWithoutCatalogOrBag" );
    OutlawFixture fixture;
    SW_EXPECT_FALSE( WesternOutlaw::make( fixture._catalog, fixture._items, nullptr, fixture._wallet, fixture._reputation, fixture._clock, fixture._flags, fixture._weather, &fixture._bag, hashed_string( "frontier" ), 20.0f, AIPerceptionSettings{} ).has_value() );
    SW_EXPECT_FALSE( WesternOutlaw::make( fixture._catalog, fixture._items, &fixture._loot, fixture._wallet, fixture._reputation, fixture._clock, fixture._flags, fixture._weather, nullptr, hashed_string( "frontier" ), 20.0f, AIPerceptionSettings{} ).has_value() );
}

/** @brief [WesternOutlawTest] 쓰러진 목격자는 모으지 않는다 — 시체가 신고하거나 법 쪽의 눈이 되지 않는다 */
SW_TEST_CASE( WesternOutlawTest, DeadWitnessIsNotCollected )
{
    GameObjectManager manager;
    GameObject* const pLawman = manager.createGameObject( hashed_string( "Lawman" ) );
    (void)pLawman->addComponent<SceneComponent>();
    (void)pLawman->addComponent<LawWitnessComponent>();
    manager.beginPlay();
    vector<LawWitness> listWitness;
    LawWitnessComponent::collect( manager, listWitness );
    SW_EXPECT_EQUAL( size_t{ 1 }, listWitness.size() );
    pLawman->addTag( TargetFilter::getDeadTag() );
    LawWitnessComponent::collect( manager, listWitness );
    SW_EXPECT_TRUE( listWitness.empty() );
}

/**
 * @brief [WesternOutlawTest] 복면(두건)을 쓰고 저지른 범죄는 지역의 복면 배율(0.5)만큼만 현상금이 붙고, 복면이 아닌 옷은 그대로다
 * @details 예전에는 `commitCrime` 이 늘 복면 아님을 넘겨 지역의 `maskedBountyScale` 이 어디서도 쓰이지 않았다. 25 × 0.5 = 12.5 는 13 으로 반올림한다.
 */
SW_TEST_CASE( WesternOutlawTest, MaskedCrimeCarriesTheMaskedBountyScale )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::ChangeClothes, "duster" ) );
    SW_EXPECT_FALSE( fixture._outlaw->getSurvival().isMasked() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::ChangeClothes, "bandana" ) );
    SW_REQUIRE_TRUE( fixture._outlaw->getSurvival().isMasked() );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 2, true ) } ) ); // 보안관은 그 자리에서 신고한다
    SW_EXPECT_EQUAL( 13, fixture._outlaw->getBounty() );

    OutlawFixture bare;
    SW_REQUIRE_TRUE( bare.doDeed( WesternInteractionType::ChangeClothes, "duster" ) );
    SW_REQUIRE_TRUE( bare.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 2, true ) } ) );
    SW_EXPECT_EQUAL( 25, bare._outlaw->getBounty() );
}

/** @brief [WesternOutlawTest] 정육점은 벗기지 않은 사체를 통째로 사고(3 성 사슴 10 달러), 사체가 없으면 거절하며, 가죽을 벗긴 사체는 이미 사체에서 빠져 팔 것이 없다 */
SW_TEST_CASE( WesternOutlawTest, ButcherBuysWholeCarcasses )
{
    OutlawFixture fixture;
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
    SW_EXPECT_EQUAL( int64{ 10 }, fixture._outlaw->getMoney() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getCarcassCount() );

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Skin ) );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
}

/** @brief [WesternOutlawTest] 데드아이를 켜면 단계의 시간 배율을 요청하고(월드 배율은 디렉터가 건다) 끄면 1 배이며, 시계 배율은 건드리지 않고, 표시는 단계의 개수까지만 찍는다 */
SW_TEST_CASE( WesternOutlawTest, SlowAimAsksTheLevelScaleAndMarksUpToTheLevel )
{
    OutlawFixture fixture;
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1.0f, fixture._outlaw->getSurvival().getTimeScale() );
    SW_REQUIRE_TRUE( fixture._outlaw->getMutableSurvival().activateSlowAim() );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0.5f, fixture._outlaw->getSurvival().getTimeScale() );
    SW_EXPECT_EQUAL( 1.0f, fixture._clock.getTimeScale() ); // 늦추는 것은 월드 전체다 — 시계만 한 번 더 늦추면 0.25 배가 된다
    SW_EXPECT_TRUE( fixture._outlaw->getMutableSurvival().markTarget( 7 ) );
    SW_EXPECT_TRUE( fixture._outlaw->getMutableSurvival().markTarget( 8 ) );
    SW_EXPECT_FALSE( fixture._outlaw->getMutableSurvival().markTarget( 9 ) ); // 1 단계는 둘까지
    fixture._outlaw->getMutableSurvival().deactivateSlowAim();
    SW_EXPECT_EQUAL( 1.0f, fixture._outlaw->getSurvival().getTimeScale() );
}

/** @brief [WesternOutlawTest] 탄 기수가 쏘는 추적에 보이면 총알은 체력 코어 대신 말의 총상이 되고, 시계가 흐른 게임 시간은 말들에 넘길 수 있다 */
SW_TEST_CASE( WesternOutlawTest, MountedRiderLetsTheHorseTakeTheShots )
{
    const vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ) };
    constexpr float32            kTolerance = MathUtil::kCoarseEpsilon;

    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    const float32 before = fixture._outlaw->getSurvival().getCore( WesternCore::Health );
    fixture._outlaw->updateSeenByLaw( float3{}, listLaw );
    fixture._outlaw->update( GameSeconds{ 1.0f }, true );
    SW_EXPECT_NEAR( before, fixture._outlaw->getSurvival().getCore( WesternCore::Health ), kTolerance );
    SW_EXPECT_NEAR( 10.0f, fixture._outlaw->getFrameMountDamage(), kTolerance );
    fixture._outlaw->updateSeenByLaw( float3{}, listLaw );
    fixture._outlaw->update( GameSeconds{ 1.0f } ); // 내리면 기수가 맞는다
    SW_EXPECT_NEAR( 0.0f, fixture._outlaw->getFrameMountDamage(), kTolerance );
    SW_EXPECT_NEAR( before - 10.0f, fixture._outlaw->getSurvival().getCore( WesternCore::Health ), kTolerance );

    SW_EXPECT_EQUAL( 0.0f, fixture._outlaw->getFrameGameHours() );
    fixture._clock.advanceMinutes( 90.0f );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_NEAR( 1.5f, fixture._outlaw->getFrameGameHours(), kTolerance );
}

/** @brief [WesternOutlawTest] 입막음은 아직 신고 전인 그 목격자의 신고를 지우며 값(명예)을 치르고, 지울 신고가 없으면 거절하고 값도 치르지 않는다 */
SW_TEST_CASE( WesternOutlawTest, SilencingAWitnessErasesItsPendingReport )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 1, false ) } ) );
    SW_REQUIRE_EQUAL( 1, fixture._outlaw->countPendingReports() );
    SW_REQUIRE_EQUAL( -20, fixture._outlaw->getHonorValue() );

    WesternInteraction silence;
    silence._type     = WesternInteractionType::SilenceWitness;
    silence._id       = hashed_string( "threaten" );
    silence._targetID = 2; // 본 사람이 아니다
    SW_EXPECT_FALSE( fixture._outlaw->performInteraction( silence, {} ) );
    SW_EXPECT_EQUAL( -20, fixture._outlaw->getHonorValue() );
    silence._targetID = 1;
    SW_REQUIRE_TRUE( fixture._outlaw->performInteraction( silence, {} ) );
    SW_EXPECT_EQUAL( -50, fixture._outlaw->getHonorValue() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->countPendingReports() );
    fixture._outlaw->update( GameSeconds{ 5.0f } );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() ); // 신고는 닿지 않는다
    SW_EXPECT_FALSE( fixture._outlaw->performInteraction( silence, {} ) ); // 지울 신고가 없다
}

/** @brief [WesternOutlawTest] 추적 단계가 보낸 보안관 수(`lawmen`)만 수배를 쫓는다 — 가까운 둘이 못 보면 셋째가 보아도 수배가 식고, 가까운 하나가 보면 식지 않는다 */
SW_TEST_CASE( WesternOutlawTest, OnlyTheSentLawmenSearch )
{
    const float3 farAway{ 100.0f, 0.0f, 3.0f }; // 시야 거리 밖
    {
        OutlawFixture              fixture;
        vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ), OutlawFixture::makeWitness( 3, true ), OutlawFixture::makeWitness( 4, true ) };
        for ( size_t index = 0; index < 2; ++index ) // 셋째보다 가깝지만 등지고 섰다
        {
            listLaw[index]._position = float3{ 0.0f, 0.0f, 2.5f };
            listLaw[index]._forward  = float3{ 0.0f, 0.0f, 1.0f };
        }
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 5, true ) } ) );
        fixture._outlaw->update( GameSeconds{ 0.0f } );
        SW_REQUIRE_EQUAL( 1, fixture._outlaw->getWantedLevel() );
        fixture._outlaw->updateSeenByLaw( float3{}, listLaw ); // 셋째는 보지만 보낸 둘(`lawmen` 2)에 들지 않는다
        fixture._outlaw->update( GameSeconds{ 5.0f } );
        SW_EXPECT_EQUAL( 0, fixture._outlaw->getWantedLevel() );
    }
    {
        OutlawFixture              fixture;
        vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ), OutlawFixture::makeWitness( 3, true ), OutlawFixture::makeWitness( 4, true ) };
        listLaw[1]._position = farAway;
        listLaw[2]._position = farAway;
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 5, true ) } ) );
        fixture._outlaw->update( GameSeconds{ 0.0f } );
        fixture._outlaw->updateSeenByLaw( float3{}, listLaw ); // 첫째가 본다
        fixture._outlaw->update( GameSeconds{ 5.0f } );
        SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    }
}

/** @brief [WesternOutlawTest] 쏘는 추적 단계(2)에서 보안관이 보는 동안에만 체력 코어가 초당 `shotDamage`(기본 10) 만큼 준다 — 안 보면, 쏘지 않는 단계(1)면 줄지 않는다 */
SW_TEST_CASE( WesternOutlawTest, ShootOnSightDrainsHealthWhileSeen )
{
    const vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ) };
    const float3                 farAway{ 100.0f, 0.0f, 0.0f };
    constexpr float32            kTolerance = MathUtil::kCoarseEpsilon;

    OutlawFixture shotRig;
    SW_REQUIRE_TRUE( shotRig.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_TRUE( shotRig.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_EQUAL( 2, shotRig._outlaw->getWantedLevel() );
    shotRig._outlaw->update( GameSeconds{ 0.0f } ); // 시계를 잡는다
    const float32 before = shotRig._outlaw->getSurvival().getCore( WesternCore::Health );
    SW_REQUIRE_TRUE( before > 20.0f );
    shotRig._outlaw->updateSeenByLaw( farAway, listLaw );
    shotRig._outlaw->update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( before, shotRig._outlaw->getSurvival().getCore( WesternCore::Health ), kTolerance ); // 안 본다
    shotRig._outlaw->updateSeenByLaw( float3{}, listLaw );
    shotRig._outlaw->update( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( before - 10.0f, shotRig._outlaw->getSurvival().getCore( WesternCore::Health ), kTolerance );
    SW_EXPECT_EQUAL( 2, shotRig._outlaw->getWantedLevel() ); // 보는 동안은 식지도 않는다

    OutlawFixture search;
    SW_REQUIRE_TRUE( search.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_EQUAL( 1, search._outlaw->getWantedLevel() );
    search._outlaw->update( GameSeconds{ 0.0f } );
    const float32 searchBefore = search._outlaw->getSurvival().getCore( WesternCore::Health );
    search._outlaw->updateSeenByLaw( float3{}, listLaw );
    search._outlaw->update( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( searchBefore, search._outlaw->getSurvival().getCore( WesternCore::Health ), kTolerance ); // 1 단계는 찾기만 한다
}

/** @brief [WesternOutlawTest] 현상금 사냥꾼 단계(3)는 현상금이 남은 동안 숨어도 식지 않고 현상금을 내야 물러난다. 보통 단계(2)는 숨으면 식는다 */
SW_TEST_CASE( WesternOutlawTest, BountyHunterStaysUntilThePriceIsPaid )
{
    const vector<LawWitness> listLaw{ OutlawFixture::makeWitness( 2, true ) };

    OutlawFixture shotRig;
    SW_REQUIRE_TRUE( shotRig.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_TRUE( shotRig.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    SW_REQUIRE_EQUAL( 2, shotRig._outlaw->getWantedLevel() );
    shotRig._outlaw->update( GameSeconds{ 5.0f } ); // 식는 시간 2 초 — 두 단계가 내린다
    SW_EXPECT_EQUAL( 0, shotRig._outlaw->getWantedLevel() );

    OutlawFixture huntRig;
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_REQUIRE_TRUE( huntRig.doDeed( WesternInteractionType::Crime, "theft", listLaw ) );
    }
    SW_REQUIRE_EQUAL( 3, huntRig._outlaw->getWantedLevel() );
    SW_REQUIRE_EQUAL( 75, huntRig._outlaw->getBounty() );
    huntRig._outlaw->update( GameSeconds{ 30.0f } );
    SW_EXPECT_EQUAL( 3, huntRig._outlaw->getWantedLevel() ); // 숨어도 따라온다

    SW_EXPECT_FALSE( huntRig.doDeed( WesternInteractionType::PayBounty ) ); // 돈이 없다
    huntRig._wallet.add( huntRig._catalog.getCurrency(), 100 );
    SW_REQUIRE_TRUE( huntRig.doDeed( WesternInteractionType::PayBounty ) );
    SW_EXPECT_EQUAL( 0, huntRig._outlaw->getBounty() );
    SW_EXPECT_EQUAL( 0, huntRig._outlaw->getWantedLevel() );
    SW_EXPECT_EQUAL( int64{ 25 }, huntRig._outlaw->getMoney() );
}

/** @brief [WesternOutlawTest] 쏠수록 총이 더러워지고, 더러운 총으로 잡은 사냥감은 등급이 떨어진다. 닦는 값을 치르면 때가 지워지고, 닦을 것이 없으면 돈을 받지 않는다 */
SW_TEST_CASE( WesternOutlawTest, FouledWeaponLowersTheCarcassUntilCleaned )
{
    OutlawFixture fixture;
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::CleanWeapon ) );
    for ( int32 shot = 0; shot < 4; ++shot )
    {
        SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    }
    SW_EXPECT_EQUAL( 100, fixture._outlaw->getFouling( hashed_string( "rifle" ) ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
    SW_EXPECT_EQUAL( 40, fixture._outlaw->getMoney() ); // 3 성 네 마리

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
    SW_EXPECT_EQUAL( 46, fixture._outlaw->getMoney() ); // 2 성 = 10 × 0.6

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::CleanWeapon ) );
    SW_EXPECT_EQUAL( 43, fixture._outlaw->getMoney() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getWorstFouling() );
}

/** @brief [WesternOutlawTest] 주인이 정해진 사업은 그 주인공만 사고, 산 뒤 주기마다 한 번씩 수입이 들어온다(여러 날을 건너뛰어도). 수배 중에는 주인공을 바꾸지 못한다 */
SW_TEST_CASE( WesternOutlawTest, BusinessPaysPerPeriodAndOnlyItsOwnerBuysIt )
{
    OutlawFixture fixture;
    fixture._outlaw->update( GameSeconds{ 0.0f } ); // 시계를 잡는다
    fixture._outlaw->setStartingProtagonist( hashed_string( "gunslinger" ) );
    (void)fixture._wallet.add( fixture._catalog.getCurrency(), 20 );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::BuyProperty, "saloon" ) );
    SW_EXPECT_FALSE( fixture._outlaw->switchProtagonist( hashed_string( "gunslinger" ) ) );
    SW_REQUIRE_TRUE( fixture._outlaw->switchProtagonist( hashed_string( "rancher" ) ) );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::BuyProperty, "saloon" ) );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::BuyProperty, "saloon" ) );
    SW_EXPECT_EQUAL( 10, fixture._outlaw->getMoney() );

    fixture._clock.advanceMinutes( 5.0f * 24.0f * 60.0f );
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 18, fixture._outlaw->getMoney() ); // 5 일 = 두 주기
    fixture._outlaw->update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 18, fixture._outlaw->getMoney() );

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Crime, "theft", { OutlawFixture::makeWitness( 71, false ) } ) );
    fixture._outlaw->update( GameSeconds{ 1.1f } );
    SW_REQUIRE_TRUE( fixture._outlaw->getWantedLevel() > 0 );
    SW_EXPECT_FALSE( fixture._outlaw->switchProtagonist( hashed_string( "gunslinger" ) ) );
    SW_EXPECT_EQUAL( hashed_string( "rancher" ), fixture._outlaw->getProtagonist() );
}

/** @brief [WesternOutlawTest] 판을 열 때의 수배는 명예 · 목격 자리 없이 현상금과 수배만 올리고, 현상금 사냥꾼 단계의 수배는 숨어도 식지 않다가 현상금을 내야 0 이 된다 */
SW_TEST_CASE( WesternOutlawTest, StartingWarrantStaysUntilTheBountyIsPaid )
{
    OutlawFixture fixture{ kHuntedXML };
    SW_EXPECT_FALSE( fixture._outlaw->reportKnownCrime( hashed_string( "arson" ) ) ); // 모르는 범죄
    SW_REQUIRE_TRUE( fixture._outlaw->reportKnownCrime( hashed_string( "warrant" ) ) );
    SW_EXPECT_EQUAL( 60, fixture._outlaw->getBounty() );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getHonorValue() ); // 지난 일이다 — 범죄의 명예 값(-20)을 다시 치르지 않는다
    SW_EXPECT_FALSE( fixture._outlaw->takeSighting().has_value() );

    // 식는 시간(2 초)의 다섯 배를 숨어도 그대로다
    fixture._outlaw->update( GameSeconds{ 10.0f } );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    SW_EXPECT_EQUAL( 60, fixture._outlaw->getBounty() );

    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::PayBounty ) ); // 돈이 없다
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getWantedLevel() );
    fixture._wallet.add( hashed_string( "Dollar" ), 75 );
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::PayBounty ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getBounty() );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getWantedLevel() );
    SW_EXPECT_EQUAL( int64{ 15 }, fixture._outlaw->getMoney() );
}

/** @brief [WesternOutlawTest] 사체를 들어 옮기는 카탈로그에서 잡은 사체는 땅에 남고, 말에 실어야 가진 것이 되어 팔린다. 말이 차면 더 싣지 못한다 */
SW_TEST_CASE( WesternOutlawTest, HuntedCarcassCountsOnlyOnceLoaded )
{
    OutlawFixture fixture{ kHuntedXML };
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_FALSE( fixture.doDeed( WesternInteractionType::SellCarcasses ) ); // 땅에 있는 것은 팔 것이 아니다
    const optional<WesternCarcass> dropped = fixture._outlaw->takeDroppedCarcass();
    SW_REQUIRE_TRUE( dropped.has_value() );
    SW_EXPECT_EQUAL( hashed_string( "deer" ), dropped->_animalID );
    SW_EXPECT_EQUAL( 3, dropped->_stars );
    SW_EXPECT_FALSE( fixture._outlaw->takeDroppedCarcass().has_value() ); // 한 번만 꺼낸다

    WesternCarcass unknown = *dropped;
    unknown._animalID      = hashed_string( "moose" );
    SW_EXPECT_FALSE( fixture._outlaw->loadCarcass( unknown ) );
    SW_REQUIRE_TRUE( fixture._outlaw->loadCarcass( *dropped ) );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_FALSE( fixture._outlaw->loadCarcass( *dropped ) ); // 말 한 마리에 한 구

    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::SellCarcasses ) );
    SW_EXPECT_EQUAL( 0, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_EQUAL( int64{ 40 }, fixture._outlaw->getMoney() ); // 3 성 사슴 사체 40 달러, 명예 웃돈 없음
}

/** @brief [WesternOutlawTest] <Haul> 을 적지 않은 카탈로그는 그대로다: 잡은 사체가 바로 가진 것이 되고 땅에 남는 것이 없으며 싣기는 거절한다 */
SW_TEST_CASE( WesternOutlawTest, HaulIsOffUnlessTheCatalogWritesIt )
{
    OutlawFixture fixture;
    SW_REQUIRE_TRUE( fixture.doDeed( WesternInteractionType::Hunt, "deer" ) );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getCarcassCount() );
    SW_EXPECT_FALSE( fixture._outlaw->takeDroppedCarcass().has_value() );
    WesternCarcass carcass;
    carcass._animalID = hashed_string( "deer" );
    SW_EXPECT_FALSE( fixture._outlaw->loadCarcass( carcass ) );
    SW_EXPECT_EQUAL( 1, fixture._outlaw->getCarcassCount() );
}

SW_TEST_FILE_END()
