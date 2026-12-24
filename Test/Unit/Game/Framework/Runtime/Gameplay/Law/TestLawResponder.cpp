#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawResponderComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLawResponder )

// LawResponderTest — 신고된 곳으로 걷는 한 걸음(nogpu).

SW_TEST_CASE( LawResponderTest, WalksFlatTowardTheGoalAndStopsShortOfIt )
{
    using Component = sw::LawResponderComponent;
    const sw::float3 step = Component::computeStep( sw::float3{ 0.0f, 1.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 2.0f, 3.0f );
    SW_EXPECT_EQUAL( step._x, 2.0f );
    SW_EXPECT_EQUAL( step._y, 1.0f );
    SW_EXPECT_EQUAL( Component::computeStep( sw::float3{ 6.0f, 0.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 5.0f, 3.0f )._x, 7.0f );
    SW_EXPECT_EQUAL( Component::computeStep( sw::float3{ 8.0f, 0.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 5.0f, 3.0f )._x, 8.0f );
}

SW_TEST_FILE_END()
