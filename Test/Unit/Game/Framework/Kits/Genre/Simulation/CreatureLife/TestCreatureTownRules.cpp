#include "pch.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTown.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTownTestAccess.h"

SW_TEST_FILE_BEGIN( TestCreatureTownRules )

// CreatureTownRulesTest — 생물 마을의 플레이 규칙: 능력은 그 생물이 아는 것만, 규칙에 맞는 셀에만, 하루 횟수만큼 쓰이고 날이 넘어가면 돌아온다.
// 선물은 가방에서 하나를 빼고 하루 한 번이다. 공유 상태(평판 · 일지 · 시계)는 카탈로그 없이 빌려 준다 — 날은 0 이고 호감도는 쌓이지만 단계는 없다. 키트 Game_CreatureLife(nogpu).

namespace
{
    constexpr int32       kRulesTownSize   = 4;
    constexpr const utf8* kRulesCatalogXML = R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="grove" name="Grove" capacity="1">
    <Key symbol="T" object="tree"/>
    <Row cells="T"/>
  </Habitat>
  <Species id="sprout" name="Sprout" habitats="grove" chance="1" abilities="plant" requests="berries,more_berries"/>
  <Ability id="plant" uses="2"><Rule from="empty" to="tree"/></Ability>
  <Appeal diversity="10" creature="5" friendship="0.1"><Tier name="Camp" min="0"/></Appeal>
</CreatureLifeCatalog>)";

    constexpr const utf8* kRulesItemXML = R"(<ItemCatalog>
  <Item id="flower"/>
  <Item id="berry"/>
</ItemCatalog>)";

    constexpr const utf8* kRulesFriendshipXML = R"(<ReputationCatalog>
  <Faction id="creature.sprout"><Activity id="talk" points="5" perDay="1"/><Activity id="gift" points="10" perDay="1"/><Activity id="request" points="50"/></Faction>
</ReputationCatalog>)";

    /** @brief 마을이 빌리는 평판의 카탈로그입니다(종마다 `talk` · `gift` · `request` 활동이 있어야 마을이 열린다). */
    struct CreatureTownRulesFriendship
    {
        sw::ReputationCatalog _catalog{};

        CreatureTownRulesFriendship() { SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kRulesFriendshipXML, "CreatureTownRulesTest" ) ); }
    };

    const sw::hashed_string kSprout{ "sprout" };
    const sw::hashed_string kPlant{ "plant" };
    const sw::hashed_string kGiftItem{ "flower" };

    /** @brief 마을을 만듭니다. 만들지 못하면 멈춥니다(크기 거절은 별도 테스트가 본다). */
    sw::CreatureTown requireTown( const sw::CreatureLifeCatalog& catalog, sw::ReputationState& reputation, sw::QuestLog& questLog, const sw::WorldClock& clock )
    {
        return sw::CreatureTown::make( catalog, reputation, questLog, clock, kRulesTownSize, kRulesTownSize ).value( SW_FUNCTION_SIGNATURE );
    }

    /** @brief 마을에 빌려 줄 카탈로그와 공유 상태입니다. */
    struct CreatureTownRulesBase
    {
        sw::CreatureLifeCatalog     _catalog{};
        CreatureTownRulesFriendship _friendship{};
        sw::ReputationState         _reputation{ _friendship._catalog };
        sw::QuestLog                _questLog{ sw::QuestCatalog::getEmpty() };
        sw::WorldClock              _clock{};
        sw::ItemCatalog             _items{};
        sw::Inventory               _yieldBag{ _items, 0 }; ///< 능력이 내는 물건을 받는다(새싹의 능력은 내는 것이 없다)

        CreatureTownRulesBase() { SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kRulesCatalogXML, "CreatureTownRulesTest" ) ); }
    };

    /** @brief 나무 한 그루의 숲에 새싹 하나가 찾아온 마을입니다. */
    struct CreatureTownRulesTest : CreatureTownRulesBase
    {
        sw::CreatureTown _town{ requireTown( _catalog, _reputation, _questLog, _clock ) };

        void attractSprout()
        {
            SW_REQUIRE_TRUE( sw::CreatureTownTestAccess::setObject( _town, 0, 0, "tree" ) );
            SW_REQUIRE_EQUAL( 1, _town.attractVisitorsAt( 0, 8, sw::DayPhase::Day, "sunny" ) );
            SW_REQUIRE_NOT_NULL( sw::CreatureTownTestAccess::findCreature( _town, kSprout ) );
        }
    };

    /** @brief 마을과 빌려 준 평판을 한 판으로 묶습니다. 평판은 마을 밖(주인이 저장한다)이라 결정성 테스트가 함께 싣습니다. */
    struct CreatureTownRun
    {
        CreatureTownRulesFriendship    _friendship{};
        sw::ReputationState            _reputation{ _friendship._catalog };
        sw::QuestLog                   _questLog{ sw::QuestCatalog::getEmpty() };
        sw::WorldClock                 _clock{};
        sw::ItemCatalog                _items{};
        sw::Inventory                  _yieldBag{ _items, 0 };
        sw::optional<sw::CreatureTown> _town{}; ///< `setup` 가 연다

        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( _reputation );
            io.value( *_town );
        }
    };
} // namespace

/** @brief [CreatureTownRulesTest] 능력은 마을에 사는 생물이 아는 것만, 규칙에 맞는 마을 안 셀에만 쓰인다. 거절은 횟수를 쓰지 않는다. */
SW_TEST_CASE_F( CreatureTownRulesTest, AbilityNeedsACreatureAKnownAbilityAndAMatchingCell )
{
    SW_EXPECT_TRUE( _town.useAbility( kSprout, kPlant, 1, 1, _yieldBag ) == sw::CreatureAbilityResult::UnknownCreature ); // 아직 오지 않았다
    SW_EXPECT_EQUAL( 0, _town.countAbilityUsesLeft( kSprout, kPlant ) );                                                  // 모르면 0
    attractSprout();
    SW_EXPECT_EQUAL( 2, _town.countAbilityUsesLeft( kSprout, kPlant ) );

    SW_EXPECT_TRUE( _town.useAbility( kSprout, "dig", 1, 1, _yieldBag ) == sw::CreatureAbilityResult::NotKnown );
    SW_EXPECT_TRUE( _town.useAbility( kSprout, kPlant, kRulesTownSize, 0, _yieldBag ) == sw::CreatureAbilityResult::OutOfBounds );
    SW_EXPECT_TRUE( _town.useAbility( kSprout, kPlant, 0, 0, _yieldBag ) == sw::CreatureAbilityResult::NoRule ); // 나무 위에는 심지 못한다
    SW_EXPECT_EQUAL( 2, _town.countAbilityUsesLeft( kSprout, kPlant ) );
    SW_EXPECT_EQUAL( 0, _town.countAbilityUsesLeft( kSprout, "dig" ) );
}

/** @brief [CreatureTownRulesTest] 능력은 셀을 바꾸고 하루 횟수를 쓴다. 다 쓰면 거절하고, 날이 넘어가면 횟수가 돌아온다. */
SW_TEST_CASE_F( CreatureTownRulesTest, AbilityChangesTheCellAndSpendsDailyUses )
{
    attractSprout();
    sw::vector<sw::CreatureTownEvent> listEvent;
    _town.pollEvents( listEvent ); // 서식지 · 방문 이벤트는 버린다
    listEvent.clear();

    SW_REQUIRE_TRUE( _town.useAbility( kSprout, kPlant, 1, 1, _yieldBag ) == sw::CreatureAbilityResult::Ok );
    const sw::hashed_string* pPlanted = _town.findObject( 1, 1 );
    SW_REQUIRE_NOT_NULL( pPlanted );
    SW_EXPECT_TRUE( *pPlanted == sw::hashed_string( "tree" ) );
    SW_EXPECT_EQUAL( 2, _town.countHabitats( "grove" ) ); // 심은 나무도 숲이 된다
    SW_EXPECT_EQUAL( 1, _town.countAbilityUsesLeft( kSprout, kPlant ) );

    SW_REQUIRE_TRUE( _town.useAbility( kSprout, kPlant, 2, 2, _yieldBag ) == sw::CreatureAbilityResult::Ok );
    SW_EXPECT_EQUAL( 0, _town.countAbilityUsesLeft( kSprout, kPlant ) );
    SW_EXPECT_TRUE( _town.useAbility( kSprout, kPlant, 3, 3, _yieldBag ) == sw::CreatureAbilityResult::NoUsesLeft );
    const sw::hashed_string* pUntouched = _town.findObject( 3, 3 );
    SW_REQUIRE_NOT_NULL( pUntouched );
    SW_EXPECT_TRUE( pUntouched->empty() );

    _town.pollEvents( listEvent );
    int32 abilityEventCount = 0;
    for ( const sw::CreatureTownEvent& event : listEvent )
    {
        abilityEventCount += event._type == sw::CreatureTownEvent::Type::AbilityUsed ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, abilityEventCount ); // 성공한 두 번만 알린다

    _town.advanceDay();
    SW_EXPECT_EQUAL( 2, _town.countAbilityUsesLeft( kSprout, kPlant ) );
    SW_EXPECT_TRUE( _town.useAbility( kSprout, kPlant, 3, 3, _yieldBag ) == sw::CreatureAbilityResult::Ok );
}

/**
 * @brief [CreatureTownRulesTest] 찾아오는 조건은 때와 날씨만 본다. `chance` 는 마을이 시간마다 굴리는 확률이고 조건이 아니다
 * @details 결함: 같은 `chance` 를 방문 조건(일정 조건)의 확률 절로도 읽어, 날 · 키가 없는 문맥에서 늘 같은 값으로 한 번 더 굴렸다. 1 보다 작은 종은 영영 오지 않을 수 있었다.
 */
SW_TEST_CASE( CreatureTownRulesTest, AppearanceConditionIgnoresTheChanceRoll )
{
    sw::CreatureLifeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="grove" name="Grove" capacity="1"><Key symbol="T" object="tree"/><Row cells="T"/></Habitat>
  <Species id="sprout" name="Sprout" habitats="grove" chance="0" phases="Dawn,Day" weathers="sunny"/>
</CreatureLifeCatalog>)",
                                                   "CreatureTownRulesTest" ) );
    const sw::CreatureSpeciesDef* pSprout = catalog.findSpecies( kSprout );
    SW_REQUIRE_NOT_NULL( pSprout );
    SW_EXPECT_TRUE( pSprout->canAppearIn( sw::DayPhase::Day, "sunny" ) );
    SW_EXPECT_FALSE( pSprout->canAppearIn( sw::DayPhase::Night, "sunny" ) );
    SW_EXPECT_FALSE( pSprout->canAppearIn( sw::DayPhase::Day, "rain" ) );
}

/** @brief [CreatureTownRulesTest] 서식지의 `<Key>` · `<Row>` 줄이 행 우선 셀이 되고, 모르는 자식 줄은 파일째 거절한다 */
SW_TEST_CASE( CreatureTownRulesTest, HabitatPatternRowsBecomeCells )
{
    sw::CreatureLifeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="pond" name="Pond"><Key symbol="T" object="tree"/><Key symbol="e" object="empty"/><Row cells="T.e"/><Row cells="eeT"/></Habitat>
</CreatureLifeCatalog>)",
                                                   "CreatureTownRulesTest" ) );
    const sw::HabitatDef* pHabitat = catalog.findHabitat( "pond" );
    SW_REQUIRE_NOT_NULL( pHabitat );
    SW_REQUIRE_EQUAL( 3, pHabitat->_topology._width );
    SW_REQUIRE_EQUAL( 2, pHabitat->_topology._height );
    SW_EXPECT_TRUE( pHabitat->getCell( 0, 0 )._object == sw::hashed_string( "tree" ) );
    SW_EXPECT_TRUE( pHabitat->getCell( 1, 0 )._bAny != SW_FALSE );
    SW_EXPECT_TRUE( pHabitat->getCell( 2, 0 )._object.empty() );
    SW_EXPECT_TRUE( pHabitat->getCell( 2, 1 )._object == sw::hashed_string( "tree" ) );
    SW_EXPECT_EQUAL( 5, pHabitat->countClaimedCells() );

    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="pond" name="Pond"><Row cells="."/><Kye symbol="T" object="tree"/></Habitat>
</CreatureLifeCatalog>)",
                                                   "CreatureTownRulesTest" ) );
}

/** @brief [CreatureTownRulesTest] 산출물이 가방에 다 들어가지 않으면 능력을 쓰지 않는다. 예전에는 산출물이 사라지고 횟수 · 셀만 썼다. */
SW_TEST_CASE( CreatureTownRulesTest, FullBagRefusesYieldingAbility )
{
    constexpr const utf8* kYieldCatalogXML = R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="grove" name="Grove" capacity="1"><Key symbol="T" object="tree"/><Row cells="T"/></Habitat>
  <Species id="sprout" name="Sprout" habitats="grove" chance="1" abilities="plant" requests="berries,more_berries"/>
  <Ability id="plant" uses="2"><Rule from="empty" to="tree" yield="berry"/></Ability>
  <Appeal diversity="10" creature="5" friendship="0.1"><Tier name="Camp" min="0"/></Appeal>
</CreatureLifeCatalog>)";
    sw::CreatureLifeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kYieldCatalogXML, "CreatureTownRulesTest" ) );
    const CreatureTownRulesFriendship friendship;
    sw::ReputationState               reputation{ friendship._catalog };
    sw::QuestLog                      questLog{ sw::QuestCatalog::getEmpty() };
    sw::WorldClock                    clock;
    sw::CreatureTown                  town = requireTown( catalog, reputation, questLog, clock );
    SW_REQUIRE_TRUE( sw::CreatureTownTestAccess::setObject( town, 0, 0, "tree" ) );
    SW_REQUIRE_EQUAL( 1, town.attractVisitorsAt( 0, 8, sw::DayPhase::Day, "sunny" ) );

    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kRulesItemXML, "CreatureTownRulesTest" ) );
    sw::Inventory fullBag{ items, 0 }; // 슬롯이 없다
    SW_EXPECT_TRUE( town.useAbility( kSprout, kPlant, 1, 1, fullBag ) == sw::CreatureAbilityResult::BagFull );
    SW_EXPECT_EQUAL( 2, town.countAbilityUsesLeft( kSprout, kPlant ) );
    const sw::hashed_string* pUntouched = town.findObject( 1, 1 );
    SW_REQUIRE_NOT_NULL( pUntouched );
    SW_EXPECT_TRUE( pUntouched->empty() );

    sw::Inventory bag{ items, 1 };
    SW_EXPECT_TRUE( town.useAbility( kSprout, kPlant, 1, 1, bag ) == sw::CreatureAbilityResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( "berry" ) );
}

/** @brief [CreatureTownRulesTest] 선물은 가방에서 하나를 빼고 하루 한 번이다. 없는 생물 · 없는 아이템은 거절하고 가방을 건드리지 않는다. */
SW_TEST_CASE_F( CreatureTownRulesTest, GiftTakesOneItemOncePerDay )
{
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kRulesItemXML, "CreatureTownRulesTest" ) );
    sw::Inventory inventory{ items, 2 };
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kGiftItem, 2 ) );

    SW_EXPECT_TRUE( _town.giveGift( kSprout, kGiftItem, inventory ) == sw::CreatureInteractResult::UnknownCreature ); // 아직 오지 않았다
    attractSprout();
    SW_EXPECT_TRUE( _town.giveGift( kSprout, "berry", inventory ) == sw::CreatureInteractResult::MissingItem );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( kGiftItem ) );

    SW_REQUIRE_TRUE( _town.giveGift( kSprout, kGiftItem, inventory ) == sw::CreatureInteractResult::Ok );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kGiftItem ) );
    SW_EXPECT_TRUE( _town.giveGift( kSprout, kGiftItem, inventory ) == sw::CreatureInteractResult::LimitReached );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kGiftItem ) ); // 거절된 선물은 빼지 않는다

    // 세력에 단계를 적지 않으면 호감도 단계도 없다(값을 지어내지 않는다)
    SW_EXPECT_TRUE( _town.getFriendshipTier( kSprout ).empty() );
    SW_EXPECT_EQUAL( 10, _town.getFriendship( kSprout ) ); // 선물 하나
}

/**
 * @brief [CreatureTownRulesTest] 결함: 건넨 수를 모두 가방에서 뺐고(목표가 셋이어도 다섯을 뺐다) 물건 하나가 열린 부탁 모두를 세었다. 부탁마다 목표가 센 개수만 뺀다
 */
SW_TEST_CASE_F( CreatureTownRulesTest, DeliveryTakesOnlyWhatOneRequestCounts )
{
    sw::QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="berries"><Stage id="bring" next="end"><Objective type="Deliver" item="berry" count="2"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="more_berries"><Stage id="bring" next="end"><Objective type="Deliver" item="berry" count="3"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)",
                                                  "CreatureTownRulesTest" ) );
    _questLog = sw::QuestLog{ quests }; // 마을이 빌린 일지의 자리는 그대로이고 카탈로그만 바뀐다
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kRulesItemXML, "CreatureTownRulesTest" ) );
    sw::Inventory inventory{ items, 10 };
    const sw::hashed_string deliveredItem{ "berry" };
    SW_REQUIRE_EQUAL( 7, inventory.addItem( deliveredItem, 7 ) );
    attractSprout();
    SW_REQUIRE_TRUE( _town.startRequest( kSprout, "berries" ) == sw::CreatureRequestResult::Ok );
    SW_REQUIRE_TRUE( _town.startRequest( kSprout, "more_berries" ) == sw::CreatureRequestResult::Ok );

    // 두 개는 먼저 받은 부탁 하나만 센다.
    SW_EXPECT_EQUAL( 2, _town.deliverItem( deliveredItem, 2, inventory ) );
    SW_EXPECT_EQUAL( 5, inventory.getItemCount( deliveredItem ) );
    SW_EXPECT_TRUE( _questLog.getStatus( "berries" ) == sw::QuestStatus::Completed );
    SW_EXPECT_TRUE( _questLog.getStatus( "more_berries" ) == sw::QuestStatus::Active );

    // 다섯을 내밀어도 남은 부탁이 세는 셋만 뺀다.
    SW_EXPECT_EQUAL( 3, _town.deliverItem( deliveredItem, 5, inventory ) );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( deliveredItem ) );
    SW_EXPECT_TRUE( _questLog.getStatus( "more_berries" ) == sw::QuestStatus::Completed );
    SW_EXPECT_EQUAL( 0, _town.deliverItem( deliveredItem, 2, inventory ) ); // 열린 부탁이 없다
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( deliveredItem ) );
}

/** @brief [CreatureTownRulesTest] 호감 단계를 적은 부탁(`level`)은 그 단계에 닿기 전에는 받지 못한다(친해져야 여는 전용 부탁). */
SW_TEST_CASE( CreatureTownRulesTest, TierLockedRequestOpensAtThatFriendshipTier )
{
    constexpr const utf8* kTierCatalogXML = R"(<CreatureLifeCatalog>
  <Rules houseObject="house" randomSeed="7100" blockingObjects="house,tree,rock"/>
  <Habitat id="grove" name="Grove" capacity="1"><Key symbol="T" object="tree"/><Row cells="T"/></Habitat>
  <Species id="sprout" name="Sprout" habitats="grove" chance="1" requests="keepsake"/>
  <Appeal diversity="10" creature="5" friendship="0.1"><Tier name="Camp" min="0"/></Appeal>
</CreatureLifeCatalog>)";
    constexpr const utf8* kTierFriendshipXML = R"(<ReputationCatalog>
  <Faction id="creature.sprout"><Tier name="Stranger" min="0"/><Tier name="Friend" min="50"/><Activity id="talk" points="5"/><Activity id="gift" points="10"/><Activity id="request" points="50"/></Faction>
</ReputationCatalog>)";
    sw::CreatureLifeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTierCatalogXML, "CreatureTownRulesTest" ) );
    sw::ReputationCatalog friendship;
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( kTierFriendshipXML, "CreatureTownRulesTest" ) );
    sw::QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="keepsake" level="1"><Stage id="talk" next="end"><Objective type="Talk" target="sprout"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)",
                                                  "CreatureTownRulesTest" ) );
    sw::ReputationState reputation{ friendship };
    sw::QuestLog        questLog{ quests };
    sw::WorldClock      clock;
    sw::CreatureTown    town = requireTown( catalog, reputation, questLog, clock );
    SW_REQUIRE_TRUE( sw::CreatureTownTestAccess::setObject( town, 0, 0, "tree" ) );
    SW_REQUIRE_EQUAL( 1, town.attractVisitorsAt( 0, 8, sw::DayPhase::Day, "sunny" ) );

    SW_EXPECT_TRUE( town.startRequest( kSprout, "keepsake" ) == sw::CreatureRequestResult::Unavailable );
    SW_EXPECT_EQUAL( 50, reputation.changeValue( "creature.sprout", 50 ) );
    SW_EXPECT_TRUE( town.startRequest( kSprout, "keepsake" ) == sw::CreatureRequestResult::Ok );
}

/**
 * @brief [CreatureTownRulesTest] 놓기 전 검사는 놓기와 같은 판정이다. 마을 밖 · 남의 땅은 받지 않고, 같은 오브젝트 · 비우기는 땅과 상관없이 받는다.
 *        디렉터의 업그레이드는 돈을 치르기 전에 이 검사로 거른다(남의 땅이면 치르지 않는다).
 */
SW_TEST_CASE_F( CreatureTownRulesTest, PlacementCheckMatchesSetObject )
{
    sw::LandRegistry land;
    land.initialize( kRulesTownSize, kRulesTownSize, 1.0f, sw::AbsolutePosition{} );
    const uint16 farmOwner = land.registerOwner( "Farming" );
    SW_REQUIRE_TRUE( land.claimRect( farmOwner, 1, 1, 1, 1, sw::LandTraversal::Walkable ) );
    SW_REQUIRE_TRUE( sw::CreatureTownTestAccess::setObject( _town, 0, 0, "tree" ) );
    SW_REQUIRE_TRUE( _town.claimLand( land, sw::int2{ 0, 0 } ) );

    SW_EXPECT_FALSE( _town.canSetObject( kRulesTownSize, 0, "tree" ) ); // 마을 밖
    SW_EXPECT_FALSE( _town.canSetObject( 1, 1, "tree" ) );              // 다른 키트의 땅
    SW_EXPECT_FALSE( sw::CreatureTownTestAccess::setObject( _town, 1, 1, "tree" ) );
    SW_EXPECT_TRUE( _town.canSetObject( 1, 1, {} ) );     // 비우기는 남의 칸을 건드리지 않는다
    SW_EXPECT_TRUE( _town.canSetObject( 0, 0, "tree" ) ); // 이미 놓였다
    SW_EXPECT_TRUE( _town.canSetObject( 2, 2, "tree" ) );
    SW_REQUIRE_TRUE( sw::CreatureTownTestAccess::setObject( _town, 2, 2, "tree" ) );
    SW_EXPECT_TRUE( land.getOwnerName( 2, 2 ) == sw::hashed_string( "CreatureLife" ) );
}

/** @brief [CreatureTownRulesTest] 결정성: 물건 놓기 · 방문 굴림 · 능력 · 집 · 대화 · 날 넘김을 걸음 번호로 돌린 마을은 같은 바이트를 내고, 중간에 쓰고 읽은 마을도 같게 이어 돈다 */
SW_TEST_CASE_F( CreatureTownRulesTest, TownDeterminism )
{
    const auto setup = [this]( CreatureTownRun& run )
    {
        run._town = sw::CreatureTown::make( _catalog, run._reputation, run._questLog, run._clock, kRulesTownSize, kRulesTownSize );
        return run._town.has_value();
    };
    const auto step = []( CreatureTownRun& run, int32 stepIndex )
    {
        sw::CreatureTown& town = *run._town;
        const int32       hour = stepIndex % 24;
        if ( stepIndex == 0 )
            (void)sw::CreatureTownTestAccess::setObject( town, 0, 0, "tree" );
        (void)town.attractVisitorsAt( stepIndex / 24, hour, hour < 18 ? sw::DayPhase::Day : sw::DayPhase::Night, stepIndex % 5 == 0 ? "rainy" : "sunny" );
        if ( stepIndex % 6 == 2 )
            (void)town.useAbility( kSprout, kPlant, stepIndex % kRulesTownSize, ( stepIndex / kRulesTownSize ) % kRulesTownSize, run._yieldBag );
        if ( stepIndex == 30 )
            (void)town.placeHouse( kRulesTownSize - 1, kRulesTownSize - 1, 1 );
        if ( stepIndex == 31 )
            (void)town.assignHomeless();
        if ( stepIndex % 10 == 7 )
            (void)town.talkTo( kSprout );
        if ( hour == 23 )
            town.advanceDay();
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<CreatureTownRun>( setup, step, 96 ) );
}

SW_TEST_FILE_END()
