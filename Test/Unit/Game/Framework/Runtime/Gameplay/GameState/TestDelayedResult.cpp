#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/DelayedResultComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDelayedResult )
using namespace sw;

namespace
{
    /** @struct DelayedResultComponentTestAccess @brief `DelayedResultComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DelayedResultComponentTestAccess
    {
        static constexpr const utf8* kDecide = "decide";

        static ResultStep decide( int32 trigger, int32 state, int32 day ) { return test::ReflectedMethod<ResultStep( int32, int32, int32 )>::callStatic<DelayedResultComponent>( kDecide, trigger, state, day ); }
    };
} // namespace

SW_TEST_CASE( DelayedResult, SchedulesOnceAndDeliversOnTheDueDay )
{
    using sw::DelayedResultComponent;
    using sw::ResultStep;
    SW_EXPECT_TRUE( DelayedResultComponentTestAccess::decide( 0, 0, 5 ) == ResultStep::Wait );
    SW_EXPECT_TRUE( DelayedResultComponentTestAccess::decide( 1, 0, 5 ) == ResultStep::Schedule );
    // 잡은 날은 due + 1 로 적는다: 8 은 7 일에 전달한다. 선택 플래그가 지워져도 잡은 날은 남는다.
    SW_EXPECT_TRUE( DelayedResultComponentTestAccess::decide( 1, 8, 6 ) == ResultStep::Wait );
    SW_EXPECT_TRUE( DelayedResultComponentTestAccess::decide( 0, 8, 7 ) == ResultStep::Deliver );
    SW_EXPECT_TRUE( DelayedResultComponentTestAccess::decide( 1, -1, 100 ) == ResultStep::Wait );
}

SW_TEST_FILE_END()
