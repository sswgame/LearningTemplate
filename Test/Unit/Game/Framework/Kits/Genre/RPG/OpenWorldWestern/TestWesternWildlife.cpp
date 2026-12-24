#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternWildlifeComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWesternWildlife )

SW_TEST_CASE( WesternWildlife, HuntedHerdReturnsSlowerBelowBreeders )
{
    int32 progress = 0;
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponent::computeReturns( 1, 1, 2, 1, 1, progress ), 0 ); // 씨가 모자라 이틀
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponent::computeReturns( 1, 1, 2, 1, 1, progress ), 1 );
    SW_EXPECT_EQUAL( progress, 0 );
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponent::computeReturns( 2, 1, 2, 1, 1, progress ), 1 );
    SW_EXPECT_EQUAL( sw::WesternWildlifeComponent::computeReturns( 2, 0, 2, 1, 9, progress ), 0 );
    SW_EXPECT_EQUAL( progress, 0 );
}

SW_TEST_FILE_END()
