#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/HologramComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

using namespace sw;

SW_TEST_FILE_BEGIN( HologramTest )
using namespace sw;

namespace
{
    /** @struct HologramComponentTestAccess @brief `HologramComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HologramComponentTestAccess
    {
        static constexpr const utf8* kAdvanceReveal = "advanceReveal";

        static float32 advanceReveal( float32 reveal, bool bShow, float32 step ) { return test::ReflectedMethod<float32( float32, bool, float32 )>::callStatic<HologramComponent>( kAdvanceReveal, reveal, bShow, step ); }
    };
} // namespace

SW_TEST_CASE( HologramTest, RevealStaysWithinZeroAndOne )
{
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.0f, true, 0.25f ) == 0.25f );
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.9f, true, 0.25f ) == 1.0f );
    SW_EXPECT_TRUE( HologramComponentTestAccess::advanceReveal( 0.1f, false, 0.25f ) == 0.0f );
}

SW_TEST_FILE_END()
