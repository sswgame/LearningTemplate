// EditorThemeUtil::chooseUIScale — 기동과 프레임이 함께 쓰는 UI 배율 고르기(스위치 → 환경설정 → 모니터 DPI).
#include "pch.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorThemeUtil )

using sw::editor::EditorThemeUtil;

/**
 * @brief [EditorThemeUtilTest] 스위치가 0 이고 환경설정 배율이 이미 걸려 있으면 다음 프레임도 그대로 두는지
 * @details 프레임 쪽이 스위치만 보던 때는 이 상태를 "모드가 바뀌었다" 로 읽어 모니터 DPI(여기서는 1.25)로 덮었다.
 */
SW_TEST_CASE( EditorThemeUtilTest, PreferenceScaleSurvivesTheNextFrame )
{
    const EditorThemeUtil::UIScaleChoice choice = EditorThemeUtil::chooseUIScale( 0.0f, 1.5f, 1.25f, false, 1.5f );
    SW_EXPECT_TRUE( choice._bFixed );
    SW_EXPECT_NEAR( 1.5f, choice._scale, 1e-6f );
    SW_EXPECT_FALSE( choice._bChanged );
}

/** @brief [EditorThemeUtilTest] 차례는 스위치 → 환경설정 → 모니터 DPI 이고, 고정을 풀면 모니터 DPI 로 돌아가는지 */
SW_TEST_CASE( EditorThemeUtilTest, SwitchThenPreferenceThenMonitor )
{
    const EditorThemeUtil::UIScaleChoice bySwitch = EditorThemeUtil::chooseUIScale( 2.0f, 1.5f, 1.25f, false, 1.5f );
    SW_EXPECT_TRUE( bySwitch._bFixed );
    SW_EXPECT_NEAR( 2.0f, bySwitch._scale, 1e-6f );
    SW_EXPECT_TRUE( bySwitch._bChanged );

    const EditorThemeUtil::UIScaleChoice byMonitor = EditorThemeUtil::chooseUIScale( 0.0f, 0.0f, 1.25f, false, 1.5f );
    SW_EXPECT_FALSE( byMonitor._bFixed );
    SW_EXPECT_NEAR( 1.25f, byMonitor._scale, 1e-6f );
    SW_EXPECT_TRUE( byMonitor._bChanged ); // 고정에서 모니터 따라가기로

    const EditorThemeUtil::UIScaleChoice following = EditorThemeUtil::chooseUIScale( 0.0f, 0.0f, 1.25f, true, 1.25f );
    SW_EXPECT_FALSE( following._bChanged );
}

SW_TEST_FILE_END()
