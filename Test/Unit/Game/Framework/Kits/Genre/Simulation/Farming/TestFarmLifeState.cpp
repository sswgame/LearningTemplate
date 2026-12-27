#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeState.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"

SW_TEST_FILE_BEGIN( TestFarmLifeState )

using namespace sw;

namespace
{
    struct FarmLifeStateTestInternal
    {
        static constexpr const utf8* kItemXML = R"(<ItemCatalog>
            <Item id="herb" maxStack="99"/><Item id="berry" maxStack="99"/><Item id="sardine" maxStack="99"/><Item id="catfish" maxStack="99"/>
            <Item id="stone" maxStack="99"/><Item id="gem" maxStack="99"/><Item id="jam" maxStack="99"/><Item id="hay" maxStack="99"/>
            <Item id="egg" maxStack="99" tags="Test.Produce.Egg"/><Item id="large_egg" maxStack="99" tags="Test.Produce.Egg" quality="1"/><Item id="bouquet" maxStack="9"/><Item id="ring" maxStack="1"/>
        </ItemCatalog>)";

        static constexpr const utf8* kLifeXML = R"(<FarmLifeCatalog>
            <Forage item="berry" season="Spring"/>
            <Fish item="sardine" fromHour="6" toHour="12"/>
            <Fish item="catfish" rainOnly="true" fromHour="20" toHour="24"/>
            <Mine floors="20" elevatorEvery="5" rocksPerFloor="4" stamina="3"/>
            <Ore item="stone"/><Ore item="gem" minFloor="10"/>
            <Animal id="chicken" feed="hay" product="egg" largeProduct="large_egg" produceDays="1" largeAffinity="40"/>
            <Project id="bridge" flag="farmTestBridge"><Need item="herb" count="3"/></Project>
            <Stock item="hay" price="20"/>
            <Food item="jam" stamina="25"/>
            <Family bouquet="bouquet" ring="ring" datingAffinity="10" marriageAffinity="20" childDays="3" spouseWaterCount="2"/>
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
            (void)test::declareTestFlag( "farmTestBridge" );
            (void)test::declareTestTag( "Test.Produce.Egg" );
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
    SW_EXPECT_TRUE( state.castLine( data._life, spring, 21, false, 7 ) == false );
    SW_REQUIRE_TRUE( state.castLine( data._life, spring, 21, true, 7 ) );
    SW_EXPECT_TRUE( state._fish == hashed_string( "catfish" ) );
    Inventory bag( data._items, 1 );
    SW_EXPECT_TRUE( state.reelIn( bag, 1 ).has_value() == false ); // 입질 전에 챘다

    SW_REQUIRE_TRUE( state.castLine( data._life, spring, 8, false, 7 ) );
    state.updateFishing( 3.0f );
    SW_REQUIRE_TRUE( state._fishLine.isOpen() );
    const optional<hashed_string> fish = state.reelIn( bag, 2 );
    SW_REQUIRE_TRUE( fish.has_value() );
    SW_EXPECT_TRUE( *fish == hashed_string( "sardine" ) );
    SW_EXPECT_EQUAL( state._fishCaught, 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( *fish ), 2 );
}

/** @brief [FarmLifeTest] 결함: 가방이 차면 잡은 물고기가 사라지고 잡은 수만 올랐다. 자리가 없으면 입질을 그대로 두고, 비우면 챈다 */
SW_TEST_CASE( FarmLifeTest, FullBagKeepsTheFishOnTheLine )
{
    const FarmLifeStateTestInternal data;
    SW_REQUIRE_TRUE( data._bLoaded == SW_TRUE );
    FarmLifeState state;
    Inventory     bag( data._items, 1 );
    SW_REQUIRE_EQUAL( bag.addItem( hashed_string( "herb" ), 1 ), 1 );
    SW_REQUIRE_TRUE( state.castLine( data._life, hashed_string( "Spring" ), 8, false, 7 ) );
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
        const optional<FarmRockHit> hit = state.hitRock( data._life, 1, 7 );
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

    // 선물은 뒤쪽 칸(품질 1)부터 나가 태그 취향 점수를 받고, 다음 날 건넨 보통 달걀은 활동 점수다
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 1 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 10 );
    SW_EXPECT_EQUAL( bag.getSlot( 0 )._count, 1 );
    SW_EXPECT_TRUE( state.give( data._life.getFamily(), neighbor, egg, reputation, bag, 2 ) == FarmGiftResult::Gifted );
    SW_EXPECT_EQUAL( reputation.getValue( neighbor ), 18 );
    SW_EXPECT_EQUAL( bag.getItemCount( egg ), 0 );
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

SW_TEST_FILE_END()
