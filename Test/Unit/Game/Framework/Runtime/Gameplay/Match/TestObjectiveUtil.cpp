#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Match/ObjectiveUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/PayloadComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct ObjectiveUtilTestAccess @brief `ObjectiveUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ObjectiveUtilTestAccess
    {
        static float32 computeCrowdScale( int32 count ) { return ObjectiveUtil::computeCrowdScale( count ); }
    };

    /** @struct PayloadComponentTestAccess @brief `PayloadComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PayloadComponentTestAccess
    {
        static float3  samplePath( const vector<float3>& listPoint, float32 distance ) { return PayloadComponent::samplePath( listPoint, distance ); }
        static float32 computePathLength( const vector<float3>& listPoint ) { return PayloadComponent::computePathLength( listPoint ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestObjectiveUtil )

SW_TEST_CASE( ObjectiveRulesTest, CaptureNeedsOneSideAlone )
{
    sw::ObjectiveUtil::CaptureProgress state{};
    SW_EXPECT_FALSE( sw::ObjectiveUtil::advanceCapture( state, 1, 1, 10.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_EQUAL( 0.0f, state._progress );
    SW_EXPECT_FALSE( sw::ObjectiveUtil::advanceCapture( state, 1, 0, 2.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_TRUE( sw::ObjectiveUtil::advanceCapture( state, 1, 0, 2.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_EQUAL( 0, state._owner );
}

SW_TEST_CASE( ObjectiveRulesTest, MorePeopleCaptureFasterUpToCap )
{
    SW_EXPECT_EQUAL( 0.0f, sw::ObjectiveUtilTestAccess::computeCrowdScale( 0 ) );
    SW_EXPECT_EQUAL( 1.0f, sw::ObjectiveUtilTestAccess::computeCrowdScale( 1 ) );
    SW_EXPECT_EQUAL( 1.5f, sw::ObjectiveUtilTestAccess::computeCrowdScale( 3 ) );
    SW_EXPECT_EQUAL( 1.5f, sw::ObjectiveUtilTestAccess::computeCrowdScale( 9 ) );
}

SW_TEST_CASE( ObjectiveRulesTest, EnemyDrainsOwnProgressBeforeFilling )
{
    sw::ObjectiveUtil::CaptureProgress state{};
    SW_EXPECT_FALSE( sw::ObjectiveUtil::advanceCapture( state, 1, 0, 2.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_FALSE( sw::ObjectiveUtil::advanceCapture( state, 0, 1, 1.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_EQUAL( 0.25f, state._progress );
    SW_EXPECT_EQUAL( 0, state._capturing );
    SW_EXPECT_FALSE( sw::ObjectiveUtil::advanceCapture( state, 0, 1, 1.0f, sw::Duration::fromSeconds( 4 ) ) );
    SW_EXPECT_EQUAL( sw::kNoTeam, state._capturing );
}

SW_TEST_CASE( ObjectiveRulesTest, PayloadStopsForBlockerAndRollsBackWhenLeft )
{
    sw::Duration idle{};
    SW_EXPECT_EQUAL( 1.0f, sw::ObjectiveUtil::computePayloadStep( 1, 0, idle, 1.0f, 1.0f, 0.5f ) );
    SW_EXPECT_EQUAL( 0.0f, sw::ObjectiveUtil::computePayloadStep( 1, 1, idle, 1.0f, 1.0f, 0.5f ) );
    SW_EXPECT_EQUAL( 0.0f, sw::ObjectiveUtil::computePayloadStep( 0, 0, idle, 9.0f, 1.0f, 0.5f ) );
    SW_EXPECT_EQUAL( -1.0f, sw::ObjectiveUtil::computePayloadStep( 0, 0, idle, 2.0f, 1.0f, 0.5f ) );
}

SW_TEST_CASE( ObjectiveRulesTest, PayloadPathFollowsSegments )
{
    const sw::vector<sw::float3> listPoint{
        sw::float3{2.0f, 0.0f, 0.0f},
        sw::float3{2.0f, 0.0f, 2.0f}
    };
    SW_EXPECT_EQUAL( 4.0f, sw::PayloadComponentTestAccess::computePathLength( listPoint ) );
    const sw::float3 middle = sw::PayloadComponentTestAccess::samplePath( listPoint, 3.0f );
    SW_EXPECT_EQUAL( 2.0f, middle._x );
    SW_EXPECT_EQUAL( 1.0f, middle._z );
    SW_EXPECT_EQUAL( 2.0f, sw::PayloadComponentTestAccess::samplePath( listPoint, 100.0f )._z );
}

SW_TEST_FILE_END()
