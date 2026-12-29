#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/CampSupplyComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct CampSupplyComponentTestAccess @brief `CampSupplyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CampSupplyComponentTestAccess
    {
        static int32      computeSupply( int32 stored, int32 storedDay, int32 day, int32 dailyUse ) { return CampSupplyComponent::computeSupply( stored, storedDay, day, dailyUse ); }
        static CampMorale computeMorale( int32 supply, int32 dailyUse, int32 goodDays ) { return CampSupplyComponent::computeMorale( supply, dailyUse, goodDays ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestCampSupply )

SW_TEST_CASE( CampSupply, StockRunsDownByDayAndSetsMorale )
{
    SW_EXPECT_EQUAL( sw::CampSupplyComponentTestAccess::computeSupply( 8, 2, 2, 2 ), 8 );
    SW_EXPECT_EQUAL( sw::CampSupplyComponentTestAccess::computeSupply( 8, 2, 4, 2 ), 4 );
    SW_EXPECT_EQUAL( sw::CampSupplyComponentTestAccess::computeSupply( 8, 2, 20, 2 ), 0 );
    SW_EXPECT_TRUE( sw::CampSupplyComponentTestAccess::computeMorale( 0, 2, 3 ) == sw::CampMorale::Empty );
    SW_EXPECT_TRUE( sw::CampSupplyComponentTestAccess::computeMorale( 5, 2, 3 ) == sw::CampMorale::Low );
    SW_EXPECT_TRUE( sw::CampSupplyComponentTestAccess::computeMorale( 6, 2, 3 ) == sw::CampMorale::Good );
}

SW_TEST_FILE_END()
