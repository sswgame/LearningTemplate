#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/CampSupplyComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCampSupply )

SW_TEST_CASE( CampSupply, StockRunsDownByDayAndSetsMorale )
{
    using Camp = sw::CampSupplyComponent;
    SW_EXPECT_EQUAL( Camp::computeSupply( 8, 2, 2, 2 ), 8 );
    SW_EXPECT_EQUAL( Camp::computeSupply( 8, 2, 4, 2 ), 4 );
    SW_EXPECT_EQUAL( Camp::computeSupply( 8, 2, 20, 2 ), 0 );
    SW_EXPECT_TRUE( Camp::computeMorale( 0, 2, 3 ) == sw::CampMorale::Empty );
    SW_EXPECT_TRUE( Camp::computeMorale( 5, 2, 3 ) == sw::CampMorale::Low );
    SW_EXPECT_TRUE( Camp::computeMorale( 6, 2, 3 ) == sw::CampMorale::Good );
}

SW_TEST_FILE_END()
