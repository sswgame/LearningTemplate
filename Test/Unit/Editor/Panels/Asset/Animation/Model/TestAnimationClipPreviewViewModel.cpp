// AnimationClipPreviewViewModelTest — 클립 미리보기의 문지르기 막대가 읽는 재생 시각(상태 시간을 클립 안으로 접기).
#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationClipPreviewViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAnimationClipPreviewViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AnimationClipPreviewViewModelTestAccess @brief `AnimationClipPreviewViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationClipPreviewViewModelTestAccess
    {
        static constexpr const utf8* kWrapPlayTime = "wrapPlayTime";

        static float32 wrapPlayTime( float32 stateTime, float32 length, LoopMode loopMode ) { return test::ReflectedMethod<float32( float32, float32, LoopMode )>::callStatic<AnimationClipPreviewViewModel>( kWrapPlayTime, stateTime, length, loopMode ); }
    };
} // namespace

/**
 * @brief [AnimationClipPreviewViewModelTest] 한 번 재생은 끝에 머물고 반복은 길이로 감는다
 * @details 반복 방식과 무관하게 길이로 감으면, 끝난 한 번 재생의 막대가 처음 근처로 돌아가 클립이 다시 도는 것처럼 보였다.
 */
SW_TEST_CASE( AnimationClipPreviewViewModelTest, FoldPlayTimeFollowsTheLoopMode )
{
    SW_EXPECT_NEAR( 2.0f, AnimationClipPreviewViewModelTestAccess::wrapPlayTime( 2.5f, 2.0f, LoopMode::Once ), 1e-5f );
    SW_EXPECT_NEAR( 2.0f, AnimationClipPreviewViewModelTestAccess::wrapPlayTime( 2.0f, 2.0f, LoopMode::Once ), 1e-5f );
    SW_EXPECT_NEAR( 0.5f, AnimationClipPreviewViewModelTestAccess::wrapPlayTime( 0.5f, 2.0f, LoopMode::Once ), 1e-5f );
    SW_EXPECT_NEAR( 0.5f, AnimationClipPreviewViewModelTestAccess::wrapPlayTime( 2.5f, 2.0f, LoopMode::Loop ), 1e-5f );
    SW_EXPECT_NEAR( 0.0f, AnimationClipPreviewViewModelTestAccess::wrapPlayTime( 4.0f, 2.0f, LoopMode::Loop ), 1e-5f );
}

SW_TEST_FILE_END()
