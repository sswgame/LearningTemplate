#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/CampSupplyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCampSupply )
using namespace sw;

namespace
{
    /** @struct CampSupplyComponentTestAccess @brief `CampSupplyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CampSupplyComponentTestAccess
    {
        static constexpr const utf8* kComputeSupply = "computeSupply";
        static constexpr const utf8* kComputeMorale = "computeMorale";

        static int32      computeSupply( int32 stored, int32 storedDay, int32 day, int32 dailyUse ) { return test::ReflectedMethod<int32( int32, int32, int32, int32 )>::callStatic<CampSupplyComponent>( kComputeSupply, stored, storedDay, day, dailyUse ); }
        static CampMorale computeMorale( int32 supply, int32 dailyUse, int32 goodDays ) { return test::ReflectedMethod<CampMorale( int32, int32, int32 )>::callStatic<CampSupplyComponent>( kComputeMorale, supply, dailyUse, goodDays ); }
    };
} // namespace

SW_TEST_CASE( CampSupply, StockRunsDownByDayAndSetsMorale )
{
    SW_EXPECT_EQUAL( CampSupplyComponentTestAccess::computeSupply( 8, 2, 2, 2 ), 8 );
    SW_EXPECT_EQUAL( CampSupplyComponentTestAccess::computeSupply( 8, 2, 4, 2 ), 4 );
    SW_EXPECT_EQUAL( CampSupplyComponentTestAccess::computeSupply( 8, 2, 20, 2 ), 0 );
    SW_EXPECT_TRUE( CampSupplyComponentTestAccess::computeMorale( 0, 2, 3 ) == sw::CampMorale::Empty );
    SW_EXPECT_TRUE( CampSupplyComponentTestAccess::computeMorale( 5, 2, 3 ) == sw::CampMorale::Low );
    SW_EXPECT_TRUE( CampSupplyComponentTestAccess::computeMorale( 6, 2, 3 ) == sw::CampMorale::Good );
}

SW_TEST_FILE_END()
