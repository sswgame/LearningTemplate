#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/DelayedResultComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDelayedResult )

SW_TEST_CASE( DelayedResult, SchedulesOnceAndDeliversOnTheDueDay )
{
    using sw::DelayedResultComponent;
    using sw::ResultStep;
    SW_EXPECT_TRUE( DelayedResultComponent::decide( 0, 0, 5 ) == ResultStep::Wait );
    SW_EXPECT_TRUE( DelayedResultComponent::decide( 1, 0, 5 ) == ResultStep::Schedule );
    // 잡은 날은 due + 1 로 적는다: 8 은 7 일에 전달한다. 선택 플래그가 지워져도 잡은 날은 남는다.
    SW_EXPECT_TRUE( DelayedResultComponent::decide( 1, 8, 6 ) == ResultStep::Wait );
    SW_EXPECT_TRUE( DelayedResultComponent::decide( 0, 8, 7 ) == ResultStep::Deliver );
    SW_EXPECT_TRUE( DelayedResultComponent::decide( 1, -1, 100 ) == ResultStep::Wait );
}

SW_TEST_FILE_END()
