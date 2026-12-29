/**
 * @file EditorThemeSelfTests.cpp
 * @brief 테마 대화상자를 흉내 낸 클릭으로 확인하는 에디터 자체 테스트입니다(input.themeSwatch).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/EditorMenuBar.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "sw/config/ConfigConstants.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Unit/Editor/Shell/GUI/Theme/EditorThemeUtilTestAccess.h"
#include "Unit/Editor/Shell/Input/EditorAutomationInputTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorThemeSelfTests )

    namespace
    {
        struct EditorThemeSelfTestsInternal
        {
            /** @brief 제목에 @p pTitlePart 가 들어 있는 창을 찾습니다. 아이콘 문자가 붙은 제목도 찾습니다. 없으면 nullptr 입니다. */
            static ImGuiWindow* findWindowByTitlePart( const utf8* pTitlePart )
            {
                const ImGuiContext* pImGui = ImGui::GetCurrentContext();
                if ( pImGui == nullptr )
                    return nullptr;
                for ( ImGuiWindow* pWindow : pImGui->Windows )
                {
                    const bool bTitleMatchesWindow = pWindow != nullptr && pWindow->Name != nullptr && StringUtil::contains( pWindow->Name, pTitlePart );
                    if ( bTitleMatchesWindow )
                        return pWindow;
                }
                return nullptr;
            }

            // --------------------------------------------------------------------------------------------------
            // input.themeSwatch: 기본이 아닌 테마(라이트)에서 테마 대화상자의 스와치를 누르면 액센트가 바뀐다. 끝나면 원래 테마로 되돌린다
            // --------------------------------------------------------------------------------------------------
            /** @brief 테스트 앞의 테마와 에디터 설정 파일 바이트입니다. 스와치 클릭은 설정 파일을 다시 쓰므로(saveToConfig), 끝나면 바이트째 되돌립니다. */
            struct SwatchTestState
            {
                SwatchTestState()
                    : _theme{}
                    , _configBytes{}
                    , _hoverSteps{ 0 }
                    , _bConfigExisted{ SW_FALSE }
                {
                }

                static test::TestStep runThemeSwatch( test::TestStepContext& context )
                {
                    using PressStep = EditorSelfTestUtil::PressStep;
                    // 세 번째 스와치(Neon Violet)의 색은 대화상자와 같은 토큰에서 읽는다 — 숫자를 따로 적으면 토큰 값(#RRGGBB 반올림)이 바뀔 때 어긋났다.
                    const Color violet = SW_THEME_COLOR( "AccentSwatch", "NeonViolet" );
                    // 스와치를 조준하는 동안(`pressOnMark` 가 Hovering) 같은 단계에 머문다 — 조준에 쓴 프레임만큼 단계 번호를 뺀다.
                    SwatchTestState& stepTestState = context.getTestState<SwatchTestState>();
                    switch ( context.getStepIndex() - stepTestState._hoverSteps )
                    {
                        case 0:
                        {
                            SwatchTestState& testState = context.getTestState<SwatchTestState>();
                            testState._theme           = EditorThemeUtil::getActiveTheme();
                            // 파일이 없을 수 있다. State/Editor 는 git 이 무시하므로 새 체크아웃에는 없다. 없으면 읽지 않는다. readFile 은 없는 파일을 오류로 남기기 때문이다.
                            const AbsolutePath configPath = EditorPreferencesStore::getDefaultFilePath();
                            testState._bConfigExisted         = ( FileUtil::isRegularFile( configPath ) && FileUtil::readFile( configPath, testState._configBytes ).has_value() ) ? SW_TRUE : SW_FALSE;
                            (void)context.expect( EditorThemeUtil::applyThemeByName( "light" ), "the light theme token set is missing" );
                            EditorMenuBar::openThemeDialog();
                            return test::TestStep::Continue;
                        }
                        case 1:
                        {
                            // 대화상자가 한 번 그려져서 레이블이 생겼다. 떠 있는 창(자기 플랫폼 창)이어도 레이블의 뷰포트를 함께 넣으므로 클릭이 닿는다.
                            (void)context.expect( findWindowByTitlePart( "Theme & Look and Feel" ) != nullptr, "the theme dialog did not open" );
                            return test::TestStep::Continue;
                        }
                        case 2:
                        {
                            return test::TestStep::Continue;
                        }
                        case 3:
                        {
                            if ( EditorSelfTestUtil::pressOnMark( context, "theme.swatch.violet", stepTestState._hoverSteps ) == PressStep::Failed )
                                break;
                            return test::TestStep::Continue;
                        }
                        case 4:
                        {
                            EditorSelfTestUtil::releaseOnMark( "theme.swatch.violet" ); // 버튼은 놓을 때 눌린다. 놓는 위치도 스와치 위여야 한다
                            return test::TestStep::Continue;
                        }
                        case 5:
                        {
                            return test::TestStep::Continue;
                        }
                        default:
                        {
                            const Color& accent       = SW_THEME_COLOR( "Base", "Accent" );
                            const bool   bIsVioletNow = accent._r == violet._r && accent._g == violet._g && accent._b == violet._b;
                            (void)context.expect( bIsVioletNow, "clicking a swatch in the light theme dialog did not change the accent" );
                            (void)context.expect( EditorThemeUtil::getActiveTheme()._name == "light", "the swatch switched the theme away from light" );
                            break;
                        }
                    }
                    // 되돌린다. 사용자의 에디터 설정에 테스트의 테마가 남지 않게 하기 위해서다. 메모리(활성 설정)는 저장으로, 파일은 원래 바이트로 되돌린다. 저장기가 줄 끝과 마지막 줄바꿈을 바꾸기 때문이다.
                    SwatchTestState& testState = context.getTestState<SwatchTestState>();
                    EditorSubsystem::getInEditorScope<EditorMainFrameSubsystem>().getMenuBarState()._bShowThemePreferences = false;
                    EditorThemeUtil::applyTheme( testState._theme );
                    sw::editor::EditorThemeUtilTestAccess::saveToConfig();
                    if ( testState._bConfigExisted && FileUtil::writeFile( EditorPreferencesStore::getDefaultFilePath(), testState._configBytes.data(), testState._configBytes.size() ).has_value() == false )
                        (void)context.expect( false, "could not restore the editor config file" );
                    // 원래 없던 파일은 지운다. 지우지 못하면 테스트 테마가 사용자 설정에 남으므로 위의 쓰기 실패처럼 테스트 실패로 알린다.
                    if ( testState._bConfigExisted == false && FileUtil::removeFile( EditorPreferencesStore::getDefaultFilePath() ).has_value() == false )
                        (void)context.expect( false, "could not remove the editor config file the test created" );
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }

            private:
                EditorThemeConfig _theme;
                vector<uint8>     _configBytes;
                uint32            _hoverSteps; ///< 스와치 조준에 쓴 프레임 수(`pressOnMark`) — 단계 번호에서 뺀다
                uint8             _bConfigExisted : 1;
            };
        };
    } // namespace

    SW_EDITOR_SELF_TEST( input, themeSwatch, &EditorThemeSelfTestsInternal::SwatchTestState::runThemeSwatch )

    SW_TEST_FILE_END()
} // namespace sw::editor
