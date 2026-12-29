#include "pch.h"

#include "Engine/Rendering/Visual/2D/SpriteFlashComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSpriteFlash )
using namespace sw;

namespace
{
    /** @struct SpriteFlashComponentTestAccess @brief `SpriteFlashComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SpriteFlashComponentTestAccess
    {
        static constexpr const utf8* kComputeAmount = "computeAmount";

        static float32 computeAmount( float32 elapsed, Duration duration ) { return test::ReflectedMethod<float32( float32, Duration )>::callStatic<SpriteFlashComponent>( kComputeAmount, elapsed, duration ); }
    };
} // namespace

// SpriteFlashTest — 타격 번쩍임의 세기 식. 디바이스 없음(nogpu).

/**
 * @brief [SpriteFlashTest] 번쩍임은 시작에 1, 선형으로 줄어 길이가 지나면 0 이고, 길이 0 은 계속 켜져 있다
 */
SW_TEST_CASE( SpriteFlashTest, AmountFadesLinearlyAndZeroDurationHolds )
{
    const sw::Duration duration = sw::Duration::fromSeconds( 0.12f );
    SW_EXPECT_NEAR( 1.0f, SpriteFlashComponentTestAccess::computeAmount( 0.0f, duration ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, SpriteFlashComponentTestAccess::computeAmount( 0.06f, duration ), 1e-5f );
    SW_EXPECT_NEAR( 0.0f, SpriteFlashComponentTestAccess::computeAmount( 0.2f, duration ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, SpriteFlashComponentTestAccess::computeAmount( 10.0f, sw::Duration::zero() ), 1e-6f );
}

SW_TEST_FILE_END()
