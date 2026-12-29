#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TelekinesisComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace sw
{
    /** @struct TelekinesisComponentTestAccess @brief `TelekinesisComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TelekinesisComponentTestAccess
    {
        static optional<float3> computePushVelocity( const float3& origin, const float3& forward, const float3& target, float32 range, float32 cosHalf, float32 speed ) { return TelekinesisComponent::computePushVelocity( origin, forward, target, range, cosHalf, speed ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( ForcePowerTest )

SW_TEST_CASE( ForcePowerTest, PushVelocityOnlyInsideTheCone )
{
    const float3 origin{ 0.0f, 0.0f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };

    const optional<float3> ahead = TelekinesisComponentTestAccess::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, 3.0f }, 6.0f, 0.7f, 8.0f );
    SW_EXPECT_TRUE( ahead.has_value() );
    SW_EXPECT_TRUE( ahead.has_value() && ahead->_z > 7.9f );
    SW_EXPECT_FALSE( TelekinesisComponentTestAccess::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, -3.0f }, 6.0f, 0.7f, 8.0f ).has_value() );
    SW_EXPECT_FALSE( TelekinesisComponentTestAccess::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, 9.0f }, 6.0f, 0.7f, 8.0f ).has_value() );
}

SW_TEST_FILE_END()
