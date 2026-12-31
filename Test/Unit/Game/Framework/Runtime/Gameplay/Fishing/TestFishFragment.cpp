// FishFragmentTest — 아이템에 붙은 물고기 조각의 조건(계절 · 시각 · 비)과 카탈로그에서 뽑기(nogpu).
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Runtime/Gameplay/Fishing/FishFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

SW_TEST_FILE_BEGIN( TestFishFragment )

using namespace sw;

/** @brief [FishFragmentTest] 시각은 시작을 담고 끝을 담지 않으며, 적은 계절 · 비가 맞을 때만 낚인다. 적지 않은 조건은 가리지 않는다 */
SW_TEST_CASE( FishFragmentTest, ConditionsLimitTheCatch )
{
    const hashed_string spring( "Spring" );
    const hashed_string winter( "Winter" );
    const FishFragment  always{};
    SW_EXPECT_TRUE( always.canCatch( winter, 0, false ) );
    SW_EXPECT_TRUE( always.canCatch( spring, 23, true ) );

    FishFragment morning;
    morning._season   = spring;
    morning._fromHour = 6;
    morning._toHour   = 12;
    SW_EXPECT_FALSE( morning.canCatch( spring, 5, false ) );
    SW_EXPECT_TRUE( morning.canCatch( spring, 6, false ) );
    SW_EXPECT_TRUE( morning.canCatch( spring, 11, false ) );
    SW_EXPECT_FALSE( morning.canCatch( spring, 12, false ) );
    SW_EXPECT_FALSE( morning.canCatch( winter, 6, false ) );

    FishFragment rainy;
    rainy._bRainOnly = true;
    SW_EXPECT_FALSE( rainy.canCatch( spring, 6, false ) );
    SW_EXPECT_TRUE( rainy.canCatch( spring, 6, true ) );
}

/** @brief [FishFragmentTest] 뽑기는 조각이 붙은 아이템 가운데 지금 낚이는 것만 내고, 낚이는 것이 없으면 난수를 쓰지 않는다 */
SW_TEST_CASE( FishFragmentTest, PickSkipsWhatDoesNotBiteNow )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="herb"/><Item id="catfish"><Fish rainOnly="true"/></Item><Item id="trout"><Fish fromHour="6" toHour="12"/></Item><Item id="stone"/>
    </ItemCatalog>)",
                                                 "FishFragmentTest" ) );
    const hashed_string   spring( "Spring" );
    DeterministicRandom32 random( 7 );
    const uint32          before = random.getState();
    SW_EXPECT_TRUE( FishFragment::pickItem( items, spring, 20, false, random ) == nullptr );
    SW_EXPECT_EQUAL( random.getState(), before );

    bool bRainFish = false;
    bool bMorningFish = false;
    for ( int32 cast = 0; cast < 64; ++cast )
    {
        const ItemDef* const pDry = FishFragment::pickItem( items, spring, 8, false, random );
        SW_REQUIRE_TRUE( pDry != nullptr );
        SW_EXPECT_TRUE( pDry->_id == hashed_string( "trout" ) );
        const ItemDef* const pWet = FishFragment::pickItem( items, spring, 8, true, random );
        SW_REQUIRE_TRUE( pWet != nullptr );
        bRainFish = bRainFish || pWet->_id == hashed_string( "catfish" );
        bMorningFish = bMorningFish || pWet->_id == hashed_string( "trout" );
    }
    SW_EXPECT_TRUE( bRainFish );
    SW_EXPECT_TRUE( bMorningFish );
}

SW_TEST_FILE_END()
