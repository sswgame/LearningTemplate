#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternWildlifeComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct WesternWildlifeComponentTestAccess @brief `WesternWildlifeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WesternWildlifeComponentTestAccess
    {
        static int32 computeReturns( int32 living, int32 used, int32 minLiving, int32 regrowDays, int32 elapsedDays, int32& inoutProgress ) { return WesternWildlifeComponent::computeReturns( living, used, minLiving, regrowDays, elapsedDays, inoutProgress ); }
        static void  computeDays( const vector<WesternHabitat>& listHabitat, const WesternHerdRules& rules, bool bPredators, int32 elapsedDays, WesternHerdState& inoutState ) { WesternWildlifeComponent::computeDays( listHabitat, rules, bPredators, elapsedDays, inoutState ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWesternWildlife )

SW_TEST_CASE( WesternWildlife, HuntedHerdReturnsSlowerBelowBreeders )
{
    int32 progress = 0;
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponentTestAccess::computeReturns( 1, 1, 2, 1, 1, progress ), 0 ); // 씨가 모자라 이틀
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponentTestAccess::computeReturns( 1, 1, 2, 1, 1, progress ), 1 );
    SW_EXPECT_EQUAL( progress, 0 );
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponentTestAccess::computeReturns( 2, 1, 2, 1, 1, progress ), 1 );
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponentTestAccess::computeReturns( 2, 0, 2, 1, 9, progress ), 0 );
    SW_EXPECT_EQUAL( progress, 0 );
}

SW_TEST_CASE( WesternWildlife, HerdMovesWhenFoodRunsShortAndLosesAnimalsToPredators )
{
    const sw::vector<sw::WesternHabitat> listHabitat{
        sw::WesternHabitat{ sw::float3{}, 8, 0 },
        sw::WesternHabitat{ sw::float3{ 0.0f, 0.0f, 30.0f }, 24, 4 },
    };
    const sw::WesternHerdRules rules{ 2, 3, 2, 1 };
    sw::WesternHerdState       stepped;
    stepped._living = 2;
    sw::WesternHerdState jumped = stepped;

    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, true, 1, stepped );
    SW_EXPECT_EQUAL( stepped._habitat, 0 ); // 하루치 몫이 남았다
    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, true, 1, stepped );
    SW_EXPECT_EQUAL( stepped._habitat, 1 ); // 먹이가 떨어져 옮긴다
    SW_EXPECT_EQUAL( stepped._living, 2 );
    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, true, 1, stepped );
    SW_EXPECT_EQUAL( stepped._living, 1 ); // 사흘째 포식
    SW_EXPECT_EQUAL( stepped._used, 1 );

    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, true, 3, jumped );
    SW_EXPECT_EQUAL( jumped._living, stepped._living );
    SW_EXPECT_EQUAL( jumped._habitat, stepped._habitat );
    SW_EXPECT_EQUAL( jumped._migrationCount, 1 );

    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, false, 1, stepped );
    SW_EXPECT_EQUAL( stepped._living, 2 ); // 포식자가 없으면 돌아온다
    SW_EXPECT_EQUAL( stepped._predationProgress, 0 );
}

SW_TEST_CASE( WesternWildlife, StarvingHerdDoesNotGrowAndCountsStayInRange )
{
    const sw::vector<sw::WesternHabitat> listHabitat{ sw::WesternHabitat{ sw::float3{}, 2, 0 } };
    const sw::WesternHerdRules           rules{ 2, 1, 2, 1 };
    sw::WesternHerdState                 state;
    state._living = 1;
    state._used   = 1;
    sw::WesternWildlifeComponentTestAccess::computeDays( listHabitat, rules, true, 9, state );
    SW_EXPECT_EQUAL( state._living, 0 );
    SW_EXPECT_EQUAL( state._used, 2 );
    SW_EXPECT_EQUAL( state._listFood[0], 0 );
}

SW_TEST_FILE_END()
