#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeState.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

SW_TEST_FILE_BEGIN( TestFarmLifeState )

using namespace sw;

namespace
{
    struct FarmLifeStateTestInternal
    {
        static constexpr const utf8* kItemXML = R"(<ItemCatalog>
            <Item id="herb" maxStack="99"/><Item id="berry" maxStack="99"/><Item id="sardine" maxStack="99"><Fish fromHour="6" toHour="12"/></Item>
            <Item id="catfish" maxStack="99"><Fish rainOnly="true" fromHour="20" toHour="24"/></Item>
            <Item id="stone" maxStack="99"/><Item id="gem" maxStack="99"/><Item id="jam" maxStack="99"/><Item id="hay" maxStack="99"/>
            <Item id="egg" maxStack="99" tags="Test.Produce.Egg"/><Item id="large_egg" maxStack="99" tags="Test.Produce.Egg" quality="1"/><Item id="bouquet" maxStack="9"/><Item id="ring" maxStack="1"/>
            <Item id="plum_sapling" maxStack="9"/><Item id="plum" maxStack="99"/><Item id="plank" maxStack="99"/><Item id="ribbon" maxStack="9"/>
        </ItemCatalog>)";

        static constexpr const utf8* kLifeXML = R"(<FarmLifeCatalog>
            <Forage item="berry" season="Spring"/>
            <Mine floors="20" elevatorEvery="5" rocksPerFloor="4" stamina="3"/>
            <Ore item="stone"/><Ore item="gem" minFloor="10"/>
            <Animal id="chicken" feed="hay" product="egg" largeProduct="large_egg" produceDays="1" largeAffinity="40"/>
            <Project id="bridge" flag="farmTestBridge"><Need item="herb" count="3"/></Project>
            <Stock item="hay" price="20"/>
            <Food item="jam" stamina="25"/>
            <Family bouquet="bouquet" ring="ring" datingAffinity="10" marriageAffinity="20" childDays="3" spouseWaterCount="2"/>
            <OrchardTree id="plum" seed="plum_sapling" produce="plum" season="Spring" growthDays="3" maxProduce="2" qualityDays="2" maxQuality="2"/>
            <Letter id="thanks" flag="farmTestLetter" item="plank" count="3"/>
            <Letter id="keepsake" flag="farmTestFair" item="plum" quality="2"/>
            <Fair id="fair" season="Spring" dayOfSeason="13" fromHour="9" toHour="14" minQuality="1" flag="farmTestFair" reward="ribbon"/>
        </FarmLifeCatalog>)";

        static constexpr const utf8* kReputationXML = R"(<ReputationCatalog>
            <Faction id="chicken" min="0" max="200" start="0"><Activity id="pet" points="10" perDay="1"/><Activity id="feed" points="5" perDay="1"/></Faction>
            <Faction id="neighbor" min="0" max="100" start="0"><Activity id="gift" points="8" perDay="1"/><Taste item="sardine" points="12"/><Taste tag="Test.Produce" minQuality="1" points="10"/></Faction>
        </ReputationCatalog>)";

        static constexpr const utf8* kRecipeXML = R"(<RecipeCatalog>
            <Recipe id="jam" station="station" time="120" known="true"><In item="berry"/><Out item="jam"/></Recipe>
            <Recipe id="fine_whisk" station="whisk" time="60" known="true"><InTag tag="Test.Produce.Egg" minQuality="1"/><Out item="jam" count="2"/></Recipe>
            <Recipe id="whisk" station="whisk" time="60" known="true"><In item="egg"/><Out item="jam"/></Recipe>
        </RecipeCatalog>)";

        ItemCatalog       _items;
        FarmLifeCatalog   _life;
        ReputationCatalog _reputation;
        RecipeCatalog     _recipes;
        uint8             _bLoaded : 1;

        FarmLifeStateTestInternal()
            : _bLoaded{ SW_FALSE }
        {
            test::TestRunner::declareTestFlags( { "farmTestBridge", "farmTestLetter", "farmTestFair" } );
            (void)test::TestRunner::declareTestTag( "Test.Produce.Egg" );
            const bool bLoaded = _items.loadFromDetachedText( kItemXML, "FarmLifeTest" ) && _life.loadFromDetachedText( kLifeXML, "FarmLifeTest" ) &&
                       _reputation.loadFromDetachedText( kReputationXML, "FarmLifeTest" ) && _recipes.loadFromDetachedText( kRecipeXML, "FarmLifeTest" );
            _bLoaded           = bLoaded ? SW_TRUE : SW_FALSE;
        }
    };
} // namespace

SW_TEST_CASE( FarmLifeTest, ForageOncePerDayAndOnlyInSeason )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    const hashed_string spot( "spot" );
    SW_EXPECT_TRUE( state.peekForage( data._life, spot, 1, hashed_string( "Winter" ), 7 ).has_value() == false );
    SW_REQUIRE_TRUE( state.peekForage( data._life, spot, 1, hashed_string( "Spring" ), 7 ).has_value() );
    state.markForaged( spot, 1 );
    SW_EXPECT_TRUE( state.peekForage( data._life, spot, 1, hashed_string( "Spring" ), 7 ).has_value() == false );
    SW_EXPECT_TRUE( state.peekForage( data._life, spot, 2, hashed_string( "Spring" ), 7 ).has_value() );
}

SW_TEST_CASE( FarmLifeTest, FishingFollowsHourWeatherAndBiteWindow )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    const hashed_string spring( "Spring" );
    SW_EXPECT_TRUE( state.castLine( data._items, spring, 21, false, 7 ) == false );
    SW_REQUIRE_TRUE( state.castLine( data._items, spring, 21, true, 7 ) );
    SW_EXPECT_TRUE( state._fish == hashed_string( "catfish" ) );
    Inventory bag( data._items, 1 );
    SW_EXPECT_TRUE( state.reelIn( bag, 1 ).has_value() == false ); // 입질 전에 챘다

    SW_REQUIRE_TRUE( state.castLine( data._items, spring, 8, false, 7 ) );
    state.updateFishing( 3.0f );
    SW_REQUIRE_TRUE( state._fishLine.isOpen() );
    const optional<hashed_string> fish = state.reelIn( bag, 2 );
    SW_REQUIRE_TRUE( fish.has_value() );
    SW_EXPECT_TRUE( *fish == hashed_string( "sardine" ) );
    SW_EXPECT_EQUAL( state._fishCaught, 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( *fish ), 2 );
}

/**
 * @brief [FarmLifeTest] 같은 씨앗은 던진 차례마다 같은 물고기가 같은 때에 문다. 기대값은 물고기를 `*.farmlife.xml` 의 줄로 두던 규칙이 낸 값이다
 * @details 물고기의 차례 · 무게 · 조건은 `harvest_valley.items.xml` 과 같다. 변이: 뽑는 차례가 카탈로그 차례가 아니거나 물고기 뽑기가 난수를 한 번보다 더 쓰면 물고기나 무는 때가 갈린다.
 */
SW_TEST_CASE( FarmLifeTest, SeedDecidesTheFishAndTheBiteDelay )
{
    struct ExpectedBite
    {
        const utf8* _pSeason;
        int32       _hour;
        bool        _bRain;
        const utf8* _pFish;
        Duration    _delay;
    };
    constexpr uint32       kSeed     = 20261224; // `FarmLifeGameModeComponent` 의 기본 씨앗
    constexpr float32      kMargin   = 0.01f;
    constexpr ExpectedBite kArrBite[] = {
        {"Spring",  8,  true, "catfish", Duration::fromMilliseconds( 1225 )},
        {"Spring",  8,  true, "sardine", Duration::fromMilliseconds( 1470 )},
        {"Spring",  8,  true, "catfish", Duration::fromMilliseconds( 1991 )},
        {"Spring",  8,  true, "sardine", Duration::fromMilliseconds( 1825 )},
        {"Spring",  8,  true, "sardine", Duration::fromMilliseconds( 2659 )},
        {"Spring",  8,  true, "catfish", Duration::fromMilliseconds( 1747 )},
        {"Spring",  8, false,   "trout", Duration::fromMilliseconds( 1523 )},
        {"Spring",  8, false,   "trout", Duration::fromMilliseconds( 2801 )},
        {"Spring",  8, false,   "trout", Duration::fromMilliseconds( 2949 )},
        {"Spring",  8, false,   "trout", Duration::fromMilliseconds( 1762 )},
        {  "Fall", 20,  true, "catfish", Duration::fromMilliseconds( 1917 )},
        {  "Fall", 20,  true, "sardine", Duration::fromMilliseconds( 2404 )},
    };
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="wild_herb"/><Item id="sardine"><Fish weight="6"/></Item>
        <Item id="trout"><Fish season="Spring" fromHour="6" toHour="12" weight="3"/></Item>
        <Item id="catfish"><Fish rainOnly="true" weight="3"/></Item><Item id="stone"/>
    </ItemCatalog>)",
                                                 "FarmLifeTest" ) );
    FarmLifeState state;
    for ( const ExpectedBite& bite : kArrBite )
    {
        SW_REQUIRE_TRUE( state.castLine( items, hashed_string( bite._pSeason ), bite._hour, bite._bRain, kSeed ) );
        SW_EXPECT_TRUE( state._fish == hashed_string( bite._pFish ) );
        state.updateFishing( bite._delay.toSecondsFloat32() - kMargin );
        SW_EXPECT_FALSE( state._fishLine.isOpen() );
        state.updateFishing( kMargin * 2.0f );
        SW_EXPECT_TRUE( state._fishLine.isOpen() );
    }
}

/** @brief [FarmLifeTest] 결함: 가방이 차면 잡은 물고기가 사라지고 잡은 수만 올랐다. 자리가 없으면 입질을 그대로 두고, 비우면 챈다 */
SW_TEST_CASE( FarmLifeTest, FullBagKeepsTheFishOnTheLine )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState state;
    Inventory     bag( data._items, 1 );
    SW_REQUIRE_EQUAL( bag.addItem( hashed_string( "herb" ), 1 ), 1 );
    SW_REQUIRE_TRUE( state.castLine( data._items, hashed_string( "Spring" ), 8, false, 7 ) );
    state.updateFishing( 3.0f );
    SW_REQUIRE_TRUE( state._fishLine.isOpen() );

    SW_EXPECT_FALSE( state.reelIn( bag, 1 ).has_value() );
    SW_EXPECT_TRUE( state._fishLine.isOpen() );
    SW_EXPECT_EQUAL( state._fishCaught, 0 );

    SW_REQUIRE_TRUE( bag.consumeItem( hashed_string( "herb" ), 1 ) );
    SW_EXPECT_TRUE( state.reelIn( bag, 1 ).has_value() );
    SW_EXPECT_EQUAL( state._fishCaught, 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "sardine" ) ), 1 );
}

/** @brief [FarmLifeTest] 미리 본 광석은 바위를 깨지 않고, 깬 바위의 광석과 같다(가방 자리를 깨기 전에 본다) */
SW_TEST_CASE( FarmLifeTest, PeekedOreMatchesTheBrokenRock )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState state;
    SW_EXPECT_FALSE( state.peekOre( data._life, 1, 7 ).has_value() ); // 광산 밖
    state._mineDeepest = 10;
    state.enterMine( data._life.getMine() );
    for ( int32 rock = 0; rock < data._life.getMine()._rocksPerFloor; ++rock )
    {
        const optional<hashed_string> ore = state.peekOre( data._life, 1, 7 );
        SW_REQUIRE_TRUE( ore.has_value() );
        SW_EXPECT_EQUAL( state._rocksBroken, rock );
        const optional<FarmLifeState::RockHit> hit = state.hitRock( data._life, 1, 7 );
        SW_REQUIRE_TRUE( hit.has_value() );
        SW_EXPECT_TRUE( hit->_ore == *ore );
    }
    SW_EXPECT_FALSE( state.peekOre( data._life, 1, 7 ).has_value() );
}

SW_TEST_CASE( FarmLifeTest, MineLadderDescendsAndElevatorKeepsDepth )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState      state;
    const FarmMineDef& mine = data._life.getMine();
    state.enterMine( mine );
    for ( int32 floor = 1; floor < 7; ++floor )
    {
        for ( int32 rock = 0; rock < mine._rocksPerFloor && state._bLadderFound == false; ++rock )
        {
            SW_REQUIRE_TRUE( state.hitRock( data._life, 1, 7 ).has_value() );
        }
        SW_REQUIRE_TRUE( state.descend( mine ) );
    }
    SW_EXPECT_EQUAL( state._mineFloor, 7 );
    state.leaveMine();
    state.enterMine( mine );
    SW_EXPECT_EQUAL( state._mineFloor, 5 );
}

SW_TEST_CASE( FarmLifeTest, MachineAnimalAndProject )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState   state;
    ReputationState reputation( data._reputation );
    Inventory       bag( data._items, 12 );

    const hashed_string station( "station" );
    (void)bag.addItem( hashed_string( "berry" ), 1 );
    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, bag, 100 ) );
    SW_EXPECT_TRUE( state.collectMachine( data._recipes, station, bag, 219, 0 ) == false );
    SW_REQUIRE_TRUE( state.collectMachine( data._recipes, station, bag, 220, 0 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "jam" ) ), 1 );

    const FarmAnimalDef* pAnimal = data._life.findAnimal( hashed_string( "chicken" ) );
    SW_REQUIRE_TRUE( pAnimal != nullptr );
    (void)bag.addItem( hashed_string( "hay" ), 1 );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 1, 0 ) == FarmTendResult::Petted );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 1, 0 ) == FarmTendResult::Fed );
    state.advanceAnimals( data._life );
    reputation.setValue( hashed_string( "chicken" ), 40 );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 2, 0 ) == FarmTendResult::Collected );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "large_egg" ) ), 1 );

    const FarmProjectDef* pBridge = data._life.findProject( hashed_string( "bridge" ) );
    SW_REQUIRE_TRUE( pBridge != nullptr );
    (void)bag.addItem( hashed_string( "herb" ), 2 );
    SW_EXPECT_TRUE( state.donate( *pBridge, bag ) );
    SW_EXPECT_TRUE( state.isProjectDone( *pBridge ) == false );
    (void)bag.addItem( hashed_string( "herb" ), 5 );
    SW_EXPECT_TRUE( state.donate( *pBridge, bag ) );
    SW_EXPECT_TRUE( state.isProjectDone( *pBridge ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "herb" ) ), 4 ); // 모자란 1 만 냈다
}

/** @brief [FarmLifeTest] 생활 산출 보너스는 가공 산출과 동물 산물의 개수에 한 번씩 더해지고, 다 넣을 자리가 없으면 아무것도 넣지 않는다 */
SW_TEST_CASE( FarmLifeTest, YieldBonusAddsToMachineAndAnimalOutput )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState   state;
    ReputationState reputation( data._reputation );
    Inventory       bag( data._items, 12 );

    const hashed_string station( "station" );
    (void)bag.addItem( hashed_string( "berry" ), 1 );
    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, bag, 100 ) );
    SW_REQUIRE_TRUE( state.collectMachine( data._recipes, station, bag, 220, 2 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "jam" ) ), 3 );

    const FarmAnimalDef* pAnimal = data._life.findAnimal( hashed_string( "chicken" ) );
    SW_REQUIRE_TRUE( pAnimal != nullptr );
    (void)bag.addItem( hashed_string( "hay" ), 1 );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 1, 2 ) == FarmTendResult::Petted );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 1, 2 ) == FarmTendResult::Fed );
    state.advanceAnimals( data._life );
    SW_EXPECT_TRUE( state.tendAnimal( *pAnimal, reputation, bag, 2, 2 ) == FarmTendResult::Collected );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "egg" ) ), 3 );

    Inventory full( data._items, 1 );
    (void)full.addItem( hashed_string( "berry" ), 1 );
    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, full, 300 ) );
    (void)full.addItem( hashed_string( "jam" ), 98 );
    SW_EXPECT_FALSE( state.collectMachine( data._recipes, station, full, 420, 2 ) );
    SW_EXPECT_EQUAL( full.getItemCount( hashed_string( "jam" ) ), 98 );
    SW_EXPECT_TRUE( state.findMachine( station ) != nullptr );
}

/** @brief [FarmLifeTest] 품질이 맞는 재료가 있으면 먼저 적은 태그 레시피가 그것만 쓰고, 보통 재료는 다음 레시피로 간다. 태그 취향의 선물은 그 점수다 */
SW_TEST_CASE( FarmLifeTest, QualityPicksTheRecipeAndTheGiftPoints )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    ReputationState     reputation( data._reputation );
    Inventory           bag( data._items, 12 );
    const hashed_string station( "whisk" );
    const hashed_string egg( "egg" );
    const hashed_string largeEgg( "large_egg" );
    const hashed_string product( "jam" );
    (void)bag.addItem( egg, 1 );
    (void)bag.addItem( largeEgg, 2 );

    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, bag, 100 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( egg ), 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( largeEgg ), 1 );
    SW_REQUIRE_TRUE( state.collectMachine( data._recipes, station, bag, 160, 0 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( product ), 2 );

    const hashed_string neighbor( "neighbor" );
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, largeEgg, reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 10 );
    SW_EXPECT_EQUAL( bag.getItemCount( largeEgg ), 0 );

    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, bag, 200 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( egg ), 0 );
    SW_REQUIRE_TRUE( state.collectMachine( data._recipes, station, bag, 260, 0 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( product ), 3 );
}

/** @brief [FarmLifeTest] 품질 1 로 거둔 보통 달걀(칸의 품질)은 큰 달걀처럼 품질 레시피와 태그 취향에 맞는다. 품질 없이 거둔 달걀은 활동 점수만 받는다 */
SW_TEST_CASE( FarmLifeTest, HarvestQualityOnTheStackPicksTheRecipeAndTheGiftPoints )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    ReputationState     reputation( data._reputation );
    Inventory           bag( data._items, 12 );
    const hashed_string station( "whisk" );
    const hashed_string egg( "egg" );
    const hashed_string product( "jam" );
    const hashed_string neighbor( "neighbor" );
    (void)bag.addItem( egg, 1 );
    (void)bag.addItem( egg, 2, 1 ); // 품질 1 로 거둔 둘은 보통 달걀과 다른 칸이다
    SW_REQUIRE_EQUAL( bag.getSlot( 1 )._quality, 1 );

    SW_REQUIRE_TRUE( state.startMachine( data._recipes, station, bag, 100 ) ); // 먼저 적은 품질 레시피가 품질 1 달걀만 쓴다
    SW_EXPECT_EQUAL( bag.getSlot( 0 )._count, 1 );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._count, 1 );
    SW_REQUIRE_TRUE( state.collectMachine( data._recipes, station, bag, 160, 0 ) );
    SW_EXPECT_EQUAL( bag.getItemCount( product ), 2 );

    // 선물은 점수를 더 받는 묶음(품질 1)부터 나가 태그 취향 점수를 받고, 다음 날 건넨 보통 달걀은 활동 점수다
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 10 );
    SW_EXPECT_EQUAL( bag.getSlot( 0 )._count, 1 );
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 2 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 18 );
    SW_EXPECT_EQUAL( bag.getItemCount( egg ), 0 );
}

/**
 * @brief [FarmLifeTest] 결함: 선물이 뒤쪽 칸의 조각을 건네, 앞 칸에 좋은 묶음이 있어도 보통 조각이 나가 태그 취향을 놓쳤다. 가장 좋은 묶음의 하나를 건넨다
 * @details 변이: `FarmLifeState::give` 가 `Inventory::findLastSlot` 으로 고르면 뒤쪽의 보통 달걀이 나가 호감이 활동 점수(8)에 그친다.
 */
SW_TEST_CASE( FarmLifeTest, GiftHandsOverTheBestQualityStack )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    ReputationState     reputation( data._reputation );
    Inventory           bag( data._items, 4 );
    const hashed_string egg( "egg" );
    const hashed_string neighbor( "neighbor" );
    (void)bag.addItem( egg, 1, 1 ); // 0 번 칸: 품질 1 달걀
    (void)bag.addItem( egg, 1 );    // 1 번 칸: 보통 달걀(뒤쪽)

    SW_REQUIRE_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 10 );
    SW_EXPECT_TRUE( bag.getSlot( 0 ).isEmpty() );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._count, 1 );
}

/**
 * @brief [FarmLifeTest] 결함: 선물이 품질이 가장 높은 묶음을 건네, 품질을 읽지 않는 취향에도 좋은 묶음이 먼저 나갔다. 같은 점수를 받는 묶음 가운데 품질이 가장 낮은 것을 건넨다
 * @details 변이: `ReputationState::findGiftSlot` 이 품질이 가장 높은 칸을 고르면 정어리(아이템을 적은 취향 — 품질을 읽지 않는다)의 품질 2 묶음이 나가 0 번 칸 단언이 지고,
 *          달걀(태그 취향 — 품질 1 이상이면 같은 점수)은 품질 2 묶음이 나가 4 번 칸 단언이 진다. 품질이 가장 낮은 칸만 고르면 보통 달걀이 나가 호감이 활동 점수에 그친다(22 가 아니라 20).
 */
SW_TEST_CASE( FarmLifeTest, GiftKeepsTheStackBetterThanTheTasteReads )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    ReputationState     reputation( data._reputation );
    Inventory           bag( data._items, 6 );
    const hashed_string fish( "sardine" );
    const hashed_string egg( "egg" );
    const hashed_string neighbor( "neighbor" );
    (void)bag.addItem( fish, 1 );    // 0 번 칸: 보통 정어리
    (void)bag.addItem( fish, 1, 2 ); // 1 번 칸: 품질 2 정어리
    (void)bag.addItem( egg, 1 );     // 2 번 칸: 보통 달걀
    (void)bag.addItem( egg, 1, 2 );  // 3 번 칸: 품질 2 달걀
    (void)bag.addItem( egg, 1, 1 );  // 4 번 칸: 품질 1 달걀
    SW_REQUIRE_EQUAL( bag.getSlot( 4 )._quality, 1 );

    SW_REQUIRE_TRUE( state.give( data._life.getFamily(), neighbor, fish, reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 12 );
    SW_EXPECT_TRUE( bag.getSlot( 0 ).isEmpty() ); // 보통 정어리가 나갔다
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._count, 1 );

    SW_REQUIRE_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 2 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 22 );
    SW_EXPECT_TRUE( bag.getSlot( 4 ).isEmpty() ); // 취향에 닿는 가장 낮은 품질(1)이 나갔다
    SW_EXPECT_EQUAL( bag.getSlot( 2 )._count, 1 );
    SW_EXPECT_EQUAL( bag.getSlot( 3 )._count, 1 );
}

/**
 * @brief [FarmLifeTest] 결함: 받지 않은 선물이 꺼낸 칸이 아니라 앞쪽 빈 칸으로 돌아왔다. 받지 않으면 가방이 그대로다
 * @details 변이: `give` 가 조각을 먼저 꺼내고 `addStack` 으로 돌려놓으면 달걀이 빈 0 번 칸으로 가 1 번 칸 단언이 진다.
 */
SW_TEST_CASE( FarmLifeTest, RefusedGiftStaysInItsSlot )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    ReputationState     reputation( data._reputation );
    Inventory           bag( data._items, 4 );
    const hashed_string egg( "egg" );
    const hashed_string neighbor( "neighbor" );
    (void)bag.addItem( hashed_string( "berry" ), 1 );   // 0 번 칸
    (void)bag.addItem( egg, 1, 1 );                     // 1 번 칸: 품질 1 달걀 하나
    (void)bag.addItem( hashed_string( "sardine" ), 1 ); // 2 번 칸
    (void)bag.takeFromSlot( 0, 1 );                     // 0 번 칸을 비운다

    SW_REQUIRE_TRUE( state.give( data._life.getFamily(), neighbor, hashed_string( "sardine" ), reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 1 ) == FarmGiftResult::Refused ); // 선물은 하루 한 번이다
    SW_EXPECT_TRUE( bag.getSlot( 0 ).isEmpty() );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._count, 1 );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._quality, 1 );
}

/**
 * @brief [FarmLifeTest] 복구 사업에 내는 재료는 품질이 낮은 묶음부터 나간다 — 품질을 보지 않는 기부가 좋은 묶음을 먼저 쓰지 않는다
 * @details 변이: `Inventory::consumeItem` 이 뒤쪽 칸부터 빼면 품질 2 약초 둘이 먼저 나가 남은 칸의 품질이 0 이다.
 */
SW_TEST_CASE( FarmLifeTest, DonationSpendsThePlainStacksFirst )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    Inventory           bag( data._items, 4 );
    const hashed_string herb( "herb" );
    (void)bag.addItem( herb, 2 );    // 0 번 칸: 보통 둘
    (void)bag.addItem( herb, 2, 2 ); // 1 번 칸: 품질 2 둘

    const FarmProjectDef* pBridge = data._life.findProject( hashed_string( "bridge" ) );
    SW_REQUIRE_TRUE( pBridge != nullptr );
    SW_REQUIRE_TRUE( state.donate( *pBridge, bag ) ); // 셋을 낸다: 보통 둘 + 품질 2 하나
    SW_EXPECT_TRUE( state.isProjectDone( *pBridge ) );
    SW_EXPECT_TRUE( bag.getSlot( 0 ).isEmpty() );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._count, 1 );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._quality, 2 );
}

SW_TEST_CASE( FarmLifeTest, EatingFoodConsumesOneAndReturnsStamina )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    Inventory           bag( data._items, 12 );
    const hashed_string food( "jam" );
    const hashed_string herb( "herb" );
    (void)bag.addItem( food, 1 );
    (void)bag.addItem( herb, 1 );

    SW_EXPECT_TRUE( FarmLifeState::eat( data._life, herb, bag ).has_value() == false ); // 음식이 아니면 남는다
    SW_EXPECT_EQUAL( bag.getItemCount( herb ), 1 );
    const optional<int32> stamina = FarmLifeState::eat( data._life, food, bag );
    SW_REQUIRE_TRUE( stamina.has_value() );
    SW_EXPECT_EQUAL( *stamina, 25 );
    SW_EXPECT_EQUAL( bag.getItemCount( food ), 0 );
    SW_EXPECT_TRUE( FarmLifeState::eat( data._life, food, bag ).has_value() == false );
}

SW_TEST_CASE( FarmLifeTest, DatingMarriageAndChild )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState        state;
    ReputationState      reputation( data._reputation );
    Inventory            bag( data._items, 12 );
    const FarmFamilyDef& family = data._life.getFamily();
    const hashed_string  neighbor( "neighbor" );
    const hashed_string  bouquet( "bouquet" );
    const hashed_string  ring( "ring" );
    (void)bag.addItem( bouquet, 1 );
    (void)bag.addItem( ring, 1 );

    SW_EXPECT_TRUE( state.give( family, neighbor, bouquet, reputation, bag, 1 ) == FarmGiftResult::Refused );
    SW_EXPECT_EQUAL( bag.getItemCount( bouquet ), 1 );
    reputation.setValue( neighbor, 10 );
    SW_EXPECT_TRUE( state.give( family, neighbor, ring, reputation, bag, 1 ) == FarmGiftResult::Refused );
    SW_EXPECT_TRUE( state.give( family, neighbor, bouquet, reputation, bag, 1 ) == FarmGiftResult::Dating );
    reputation.setValue( neighbor, 20 );
    SW_EXPECT_TRUE( state.give( family, neighbor, ring, reputation, bag, 2 ) == FarmGiftResult::Married );
    state.advanceFamily( family, reputation, 4 );
    SW_EXPECT_EQUAL( state._childCount, 0 );
    state.advanceFamily( family, reputation, 5 );
    SW_EXPECT_EQUAL( state._childCount, 1 );
}

/** @brief [FarmLifeTest] 과수는 묘목을 심고 다 자란 뒤 제철에만 하루 하나씩 한도까지 열린다. 열매 품질은 다 자란 뒤의 나이로 오르고, 담을 자리가 없으면 열매가 남는다 */
SW_TEST_CASE( FarmLifeTest, OrchardTreeYieldsInSeasonAndAgesIntoQuality )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState       state;
    Inventory           bag( data._items, 12 );
    const hashed_string spot( "orchard" );
    const hashed_string seed( "plum_sapling" );
    const hashed_string spring( "Spring" );

    SW_EXPECT_FALSE( state.plantTree( data._life, spot, bag ) ); // 묘목이 없다
    (void)bag.addItem( seed, 2 );
    SW_REQUIRE_TRUE( state.plantTree( data._life, spot, bag ) );
    SW_EXPECT_FALSE( state.plantTree( data._life, spot, bag ) ); // 자리에 나무가 있다
    SW_EXPECT_EQUAL( bag.getItemCount( seed ), 1 );

    state.advanceTrees( data._life, spring, 2 );
    SW_EXPECT_EQUAL( state.harvestTree( data._life, spot, bag ), 0 ); // 덜 자랐다
    state.advanceTrees( data._life, hashed_string( "Winter" ), 1 ); // 다 자랐지만 제철이 아니다
    SW_EXPECT_EQUAL( state.findTree( spot )->_produceCount, 0 );
    state.advanceTrees( data._life, spring, 1 );
    SW_EXPECT_EQUAL( state.harvestTree( data._life, spot, bag ), 1 );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._quality, 0 ); // 갓 다 자란 나무의 열매는 보통이다

    state.advanceTrees( data._life, spring, 5 ); // 닷새가 지나도 두 개까지만 달린다
    SW_EXPECT_EQUAL( state.findTree( spot )->_produceCount, 2 );
    Inventory full( data._items, 1 );
    (void)full.addItem( hashed_string( "plank" ), 1 );
    SW_EXPECT_EQUAL( state.harvestTree( data._life, spot, full ), 0 );
    SW_EXPECT_EQUAL( state.findTree( spot )->_produceCount, 2 );
    SW_EXPECT_EQUAL( state.harvestTree( data._life, spot, bag ), 2 );
    SW_EXPECT_EQUAL( bag.getSlot( 2 )._quality, 2 ); // 다 자란 뒤 엿새 — 이틀마다 한 단계, 상한 2. 보통 열매와 다른 칸이다
    SW_EXPECT_EQUAL( bag.getSlot( 2 )._count, 2 );

    // 한 번에 사흘을 넘긴 새 나무는 다 자란 날 하루치만 열린다
    const hashed_string second( "orchard_second" );
    SW_REQUIRE_TRUE( state.plantTree( data._life, second, bag ) );
    state.advanceTrees( data._life, spring, 3 );
    SW_EXPECT_EQUAL( state.findTree( second )->_produceCount, 1 );
}

/** @brief [FarmLifeTest] 편지는 깃발이 서야 오고, 적은 순서로 한 통씩 읽으며 동봉한 것을 그 품질로 받는다. 담을 자리가 없으면 편지가 남고, 읽은 편지는 다시 오지 않는다 */
SW_TEST_CASE( FarmLifeTest, LettersArriveByFlagAndAreReadOnce )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState state;
    GameFlags     flags;
    Inventory     bag( data._items, 12 );
    SW_EXPECT_EQUAL( state.countUnreadLetters( data._life, flags ), 0 );
    SW_EXPECT_FALSE( state.readLetter( data._life, flags, bag ).has_value() );

    flags.setFlag( test::TestRunner::declareTestFlag( "farmTestLetter" ) );
    flags.setFlag( test::TestRunner::declareTestFlag( "farmTestFair" ) );
    SW_EXPECT_EQUAL( state.countUnreadLetters( data._life, flags ), 2 );
    Inventory full( data._items, 1 );
    (void)full.addItem( hashed_string( "herb" ), 1 );
    SW_EXPECT_FALSE( state.readLetter( data._life, flags, full ).has_value() );
    SW_EXPECT_EQUAL( state.countUnreadLetters( data._life, flags ), 2 );

    const optional<hashed_string> first = state.readLetter( data._life, flags, bag );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_TRUE( *first == hashed_string( "thanks" ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "plank" ) ), 3 );
    const optional<hashed_string> second = state.readLetter( data._life, flags, bag );
    SW_REQUIRE_TRUE( second.has_value() );
    SW_EXPECT_TRUE( *second == hashed_string( "keepsake" ) );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._quality, 2 );
    SW_EXPECT_FALSE( state.readLetter( data._life, flags, bag ).has_value() );
    SW_EXPECT_EQUAL( state.countUnreadLetters( data._life, flags ), 0 );
}

/** @brief [FarmLifeTest] 품평회는 그 계절 그 날 그 시간에만 받고, 낸 조각의 품질이 모자라면 돌려준다. 붙으면 출품작이 나가고 상품이 들어온다 */
SW_TEST_CASE( FarmLifeTest, FairJudgesTheBestStackOfTheEntry )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    const FarmFairDef* pFair = data._life.findFair( hashed_string( "fair" ) );
    SW_REQUIRE_TRUE( pFair != nullptr );
    Inventory           bag( data._items, 12 );
    const hashed_string produce( "plum" );
    const hashed_string ribbon( "ribbon" );
    const hashed_string spring( "Spring" );
    (void)bag.addItem( produce, 1, 1 );
    (void)bag.addItem( produce, 1 ); // 보통 조각이 뒤쪽 칸에 있어도 품질 1 조각을 낸다

    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, spring, 12, 10 ) == FarmFairResult::Closed );
    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, spring, 13, 14 ) == FarmFairResult::Closed );
    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, hashed_string( "Summer" ), 13, 10 ) == FarmFairResult::Closed );
    SW_EXPECT_EQUAL( bag.getItemCount( produce ), 2 );
    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, ribbon, bag, spring, 13, 10 ) == FarmFairResult::Refused ); // 가방에 없다

    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, spring, 13, 10 ) == FarmFairResult::Won );
    SW_EXPECT_EQUAL( bag.getItemCount( produce ), 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( ribbon ), 1 );
    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, spring, 13, 10 ) == FarmFairResult::Refused ); // 남은 것은 보통이다
    SW_EXPECT_EQUAL( bag.getItemCount( produce ), 1 );

    // 상품을 담을 자리가 없으면 출품작이 남는다
    Inventory full( data._items, 1 );
    (void)full.addItem( produce, 2, 1 );
    SW_EXPECT_TRUE( FarmLifeState::enterFair( *pFair, produce, full, spring, 13, 10 ) == FarmFairResult::Refused );
    SW_EXPECT_EQUAL( full.getItemCount( produce ), 2 );
}

/**
 * @brief [FarmLifeTest] 품평회에는 붙는 묶음 가운데 품질이 가장 낮은 것이 나간다 — 붙는 데 필요 없는 더 좋은 묶음은 남는다
 * @details 변이: `FarmLifeState::enterFair` 가 품질이 가장 높은 칸을 내면 품질 2 자두가 나가 1 번 칸에 상품이 들어오고 품질 단언이 진다.
 */
SW_TEST_CASE( FarmLifeTest, FairKeepsTheStackBetterThanItNeeds )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    const FarmFairDef* pFair = data._life.findFair( hashed_string( "fair" ) );
    SW_REQUIRE_TRUE( pFair != nullptr );
    Inventory           bag( data._items, 4 );
    const hashed_string produce( "plum" );
    (void)bag.addItem( produce, 1, 1 ); // 0 번 칸: 품질 1(붙는 하한)
    (void)bag.addItem( produce, 1, 2 ); // 1 번 칸: 품질 2

    SW_REQUIRE_TRUE( FarmLifeState::enterFair( *pFair, produce, bag, hashed_string( "Spring" ), 13, 10 ) == FarmFairResult::Won );
    SW_EXPECT_EQUAL( bag.getItemCount( produce ), 1 );
    SW_EXPECT_TRUE( bag.getSlot( 1 )._itemID == produce );
    SW_EXPECT_EQUAL( bag.getSlot( 1 )._quality, 2 );
}

SW_TEST_FILE_END()
