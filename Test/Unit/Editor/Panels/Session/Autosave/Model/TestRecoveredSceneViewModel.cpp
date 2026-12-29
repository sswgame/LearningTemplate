#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Panels/Session/Autosave/Model/RecoveredSceneViewModel.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::editor
{
    /** @struct RecoveredSceneViewModelTestAccess @brief `RecoveredSceneViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RecoveredSceneViewModelTestAccess
    {
        static string formatSavedAge( int64 savedTicks, int64 nowTicks ) { return RecoveredSceneViewModel::formatSavedAge( savedTicks, nowTicks ); }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestRecoveredSceneViewModel )

// RecoveredSceneViewModelTest — 복구 창 줄의 "언제" 글. 시각을 모르면 회색 대시, 미래 시각(시계가 뒤로 간 기계)은 0 초다.

/**
 * @brief [RecoveredSceneViewModelTest] 지난 시간은 초 · 분 · 시 단위로 내리고, 모르는 시각은 대시다
 */
SW_TEST_CASE( RecoveredSceneViewModelTest, SavedAgeReadsInTheLargestWholeUnit )
{
    constexpr int64 kSecond = sw::FileUtil::kFileTimeTicksPerSecond;
    constexpr int64 kNow    = 1000000 * kSecond;
    SW_EXPECT_TRUE( sw::editor::RecoveredSceneViewModelTestAccess::formatSavedAge( 0, kNow ) == "-" );
    SW_EXPECT_TRUE( sw::editor::RecoveredSceneViewModelTestAccess::formatSavedAge( kNow - 59 * kSecond, kNow ) == "59 s ago" );
    SW_EXPECT_TRUE( sw::editor::RecoveredSceneViewModelTestAccess::formatSavedAge( kNow - 61 * kSecond, kNow ) == "1 min ago" );
    SW_EXPECT_TRUE( sw::editor::RecoveredSceneViewModelTestAccess::formatSavedAge( kNow - 7200 * kSecond, kNow ) == "2 h ago" );
    SW_EXPECT_TRUE( sw::editor::RecoveredSceneViewModelTestAccess::formatSavedAge( kNow + 5 * kSecond, kNow ) == "0 s ago" );
}

SW_TEST_FILE_END()
