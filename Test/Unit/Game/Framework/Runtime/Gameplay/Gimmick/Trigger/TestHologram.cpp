#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/HologramComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace sw
{
    /** @struct HologramComponentTestAccess @brief `HologramComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HologramComponentTestAccess
    {
        static float32 advanceReveal( float32 reveal, bool bShow, float32 step ) { return HologramComponent::advanceReveal( reveal, bShow, step ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( HologramTest )

SW_TEST_CASE( HologramTest, RevealStaysWithinZeroAndOne )
{
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.0f, true, 0.25f ) == 0.25f );
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.9f, true, 0.25f ) == 1.0f );
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.1f, false, 0.25f ) == 0.0f );
}

SW_TEST_FILE_END()
