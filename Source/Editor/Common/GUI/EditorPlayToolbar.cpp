#include "pch.h"

#include "Editor/Common/GUI/EditorPlayToolbar.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Config/GameAutoplay.h"
#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Model/EditorPlayToolbarViewModel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorNetModeCombo.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorPlayToolbarInternal
        {
            using Section = EditorPlayToolbarSection;

            static constexpr const utf8* kUnsavedPopupID  = "##UnsavedScenePlay";
            static constexpr const utf8* kOverflowPopupID = "##EditorPlayToolbarOverflow";

            static EditorPlayToolbarUIState& getState() { return EditorPlayToolbarViewModel::get().editUIState(); }

            /**
             * @brief Net Mode 가 Standalone 이 아니면 멀티 프로세스 재생의 Play · Stop 을 그리고 true 입니다(에디터 안 재생 단추는 그리지 않는다).
             * @details 언리얼 PIE 의 Net Mode 드롭다운에 해당한다 — Play 가 서버 · 클라이언트 프로세스를 띄우고 Stop 이 모두 끈다.
             */
            static bool drawNetPlayControls( const EditorPlayToolbarViewState& state )
            {
                // Net Mode 위젯은 제자리에서 고친다 — ViewState 는 읽기 전용이라 UIState 의 편집 버퍼에 대입한다(칸을 다시 써 할당하지 않는다).
                EditorNetPlayParams& playParams = getState()._netParamsEdit;
                playParams                      = state._netPlayParams;
                if ( EditorNetModeCombo::draw( playParams, state._bNetRunning != SW_FALSE, "toolbar.netMode" ) )
                    EditorPlayToolbarViewModel::get().setNetPlayParams( playParams ); // 바뀐 구성은 다음 Play 에 쓰인다
                // 툴바는 한 줄 높이다 — 뒤 단추(Standalone 이면 에디터 안 Play)가 다음 줄로 내려가면 잘려 눌리지 않는다.
                ImGui::SameLine();
                if ( playParams._mode == EditorNetMode::Standalone && state._bNetRunning == SW_FALSE )
                    return false;
                if ( state._bNetRunning == SW_FALSE )
                {
                    {
                        const EditorChromeScope disabledScope = EditorChrome::beginDisabled( state._bNetStopping != SW_FALSE ); // 앞 세션을 거두는 동안은 `start` 가 거절한다
                        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdVerb", "Play" ), "Play" ) } ) )
                            EditorPlayToolbarViewModel::get().startNetPlay();
                    }
                    EditorAutomationMarks::record( "toolbar.netPlay" );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "NetPlayStart" ) );
                    return true;
                }
                fixed_string<constant::buffer::kMax64> chip;
                formatstring( chip, "Net %#/%#", state._netConnectedClients, state._netProcessCount - 1 );
                EditorWidgets::drawChip( chip.c_str(), SW_THEME_COLOR( "Signal", "Success" ) );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "NetPlayClients" ) );
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Stop" ), SW_LOCKEY( "EdVerb", "Stop" ), "Stop" ) } ) )
                    EditorPlayToolbarViewModel::get().stopNetPlay();
                EditorAutomationMarks::record( "toolbar.netStop" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "NetPlayStop" ) );
                return true;
            }

            /** @brief Play/Sim/Pause/Step/Stop 단추를 그립니다. */
            static void drawTransportControls( const EditorPlayToolbarViewState& state )
            {
                // Net Mode 고르기는 에디터 안 재생이 멈췄을 때만 — 재생 중에 바꾸면 Stop 단추가 사라진다.
                const bool bNetPlayControlsHandled = state._bStopped != SW_FALSE && drawNetPlayControls( state );
                if ( bNetPlayControlsHandled )
                    return;
                if ( state._bPlayQueued != SW_FALSE )
                {
                    EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Starting" ), SW_THEME_COLOR( "Signal", "Warning" ) );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStarting" ) );
                    ImGui::SameLine();
                }
                if ( state._bPlaying != SW_FALSE )
                {
                    EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Playing" ), SW_THEME_COLOR( "Signal", "Success" ) );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayRunning" ) );
                }
                else
                {
                    if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdVerb", "Play" ), "Play" ) } ) )
                        EditorPlayToolbarViewModel::get().requestSession( EditorPlaySessionKind::Play );
                    EditorAutomationMarks::record( "toolbar.play" );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStart" ) );
                }

                ImGui::SameLine();
                if ( state._bSimulating != SW_FALSE )
                {
                    EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Simulating" ), SW_THEME_COLOR( "Signal", "Success" ) );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "SimulateRunning" ) );
                }
                else
                {
                    if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Globe" ), SW_LOCKEY( "EdButton", "Simulate" ), "Simulate" ) } ) )
                        EditorPlayToolbarViewModel::get().requestSession( EditorPlaySessionKind::Simulate );
                    EditorAutomationMarks::record( "toolbar.simulate" );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "SimulateStart" ) );
                }

                ImGui::SameLine();
                if ( state._bPaused != SW_FALSE )
                {
                    EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Paused" ), SW_THEME_COLOR( "Signal", "Warning" ) );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayPaused" ) );
                }
                else
                {
                    if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Pause" ), SW_LOCKEY( "EdButton", "Pause" ), "Pause" ) } ) )
                        EditorPlayToolbarViewModel::get().pause();
                    EditorAutomationMarks::record( "toolbar.pause" );
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayPause" ) );
                }

                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "StepForward" ), SW_LOCKEY( "EdButton", "Step" ), "Step" ) } ) )
                    EditorPlayToolbarViewModel::get().stepOnce();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStepOnce" ) );

                ImGui::SameLine();
                ImGui::SetNextItemWidth( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "FieldTinyEm" ) ) );
                EditorWidgets::inputInt( SW_WIDGET_ID( "##StepFrameCount" ), &getState()._stepFrameCount, 0, 0 );
                EditorPlayToolbarViewModel::get().clampStepFrameCount();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStepFrameCount" ) );
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "StepForward" ), SW_LOCKEY( "EdButton", "StepN" ), "Step N" ) } ) )
                    EditorPlayToolbarViewModel::get().stepFrames();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStepFrames" ) );

                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Stop" ), SW_LOCKEY( "EdVerb", "Stop" ), "Stop" ) } ) )
                    EditorPlayToolbarViewModel::get().stop();
                EditorAutomationMarks::record( "toolbar.stop" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayStop" ) );
            }

            /** @brief 카메라에서 시작 · 시간 배율을 그립니다. */
            static void drawSessionParams( const EditorPlayToolbarViewState& state )
            {
                // 예전 "Cam" 체크 상자 — 빈 상자와 줄임말만 보였다. 카메라 아이콘 토글(켜면 중립 바탕)로 두고 뜻은 툴팁이 말한다.
                if ( EditorWidgets::drawButton( { EditorButtonShape::Icon, "##startAtCamera", getState()._bStartAtCamera != SW_FALSE, SW_EDITOR_ICON( "Camera" ), SW_LOCKEY( "EdCommon", "PlayStartAtCamera" ) } ) )
                    getState()._bStartAtCamera = getState()._bStartAtCamera != SW_FALSE ? SW_FALSE : SW_TRUE;

                ImGui::SameLine();
                float32 timeScale = state._timeScale;
                ImGui::SetNextItemWidth( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "FieldShortEm" ) ) );
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##TimeScale" ), &timeScale, 0.01f, GameTimeScaleSubsystem::kMinScale, GameTimeScaleSubsystem::kMaxScale, "x%.2f" ) )
                    EditorPlayToolbarViewModel::get().setTimeScale( timeScale );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PlayTimeScale" ) );
                // 되돌리기는 메뉴에 드러내 숨은 오른쪽 클릭 동작이 되지 않게 한다.
                if ( const EditorPopupScope popupScope = EditorInputGUI::beginItemContextMenu( "##TimeScaleMenu" ) )
                {
                    if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ResetToX100" ), false, ( timeScale != 1.0f ) ? nullptr : "" } ) )
                        EditorPlayToolbarViewModel::get().setTimeScale( 1.0f );
                    EditorAutomationMarks::record( "toolbar.timeScale.reset" );
                }
            }

            /** @brief 게임이 자동 플레이를 등록했으면(`SW_GAME_AUTOPLAY`) 켜고 끄는 단추를 그립니다. */
            static void drawAutoplayButton()
            {
                const GameAutoplayRegistration* pActive = GameAutoplay::findActive();
                if ( pActive == nullptr )
                    return;
                ImGui::SameLine();
                const bool bOn = GameAutoplay::isOn();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Auto" ), "Auto" ), bOn } ) )
                    (void)GameAutoplay::setOn( bOn == false ); // 등록은 위에서 확인했다
                if ( EditorWidgets::isTooltipHovered() )       // 글은 머문 프레임에만 짓는다
                {
                    const string tooltip = SW_LOCKEYFORMAT( "EdCommon", "AutoplayToggle", TextArgumentList().addText( "game", pActive->_pGameName ).addText( "description", pActive->_pDescription ).addText( "variable", pActive->_pVariableName ) );
                    EditorWidgets::drawTooltip( tooltip.c_str() );
                }
                getState()._bAutoplayOffered = SW_TRUE;
            }

            /**
             * @brief RenderDoc 캡처 단추를 그립니다 — 다음 프레임 전체(씬 뷰 · 게임 뷰 · 에디터 UI)를 캡처한다.
             * @details RenderDoc 이 붙어 있지 않으면 회색이고, 툴팁은 회색 단추 위에서도 이유를 보인다(`AllowWhenDisabled`).
             */
            static void drawRenderDocButton()
            {
                const bool bAvailable = RenderDocCapture::isAvailable();
                {
                    const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bAvailable == false );
                    if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Bug" ), SW_LOCKEY( "EdButton", "Renderdoc" ), "RenderDoc" ) } ) )
                        RenderDocCapture::triggerCapture();
                }
                EditorAutomationMarks::record( "toolbar.renderDoc" );
                EditorWidgets::drawTooltip( bAvailable ? SW_LOCKEY( "EdCommon", "RenderDocCapture" ) : SW_LOCKEY( "EdCommon", "RenderDocUnavailable" ) );
            }

            /** @brief 묶음 하나를 그리고 그 폭을 다음 프레임의 넘침 판정에 남깁니다. */
            static void drawSection( const EditorPlayToolbarViewState& state, Section section )
            {
                {
                    const EditorChromeScope groupScope = EditorChrome::beginGroup();
                    if ( section == Section::SessionParams )
                    {
                        drawSessionParams( state );
                        drawAutoplayButton();
                    }
                    else
                    {
                        drawRenderDocButton();
                    }
                }
                getState()._arrSectionWidth[section] = ImGui::GetItemRectSize().x;
            }

            /**
             * @brief 재생 단추 뒤의 묶음을 그립니다. 줄에 들지 않는 묶음부터는 "»" 단추의 펼침에 넣는다.
             * @details 툴바는 한 줄 높이라 넘친 단추는 잘려 눌리지 않는다 — 언리얼 SToolBar 의 넘침 펼침과 같다. 폭은 앞 프레임에 잰 값이다(처음 한 프레임은 모두 줄에 둔다).
             */
            static void drawTrailingSections( const EditorPlayToolbarViewState& state )
            {
                getState()._bAutoplayOffered     = SW_FALSE;
                constexpr size_t  kSectionCount  = kEnumCount<Section>;
                const ImGuiStyle& style          = ImGui::GetStyle();
                const float32     separatorWidth = style.ItemSpacing.x * 2.0f + ImGui::CalcTextSize( "|" ).x;
                const float32     overflowWidth  = style.ItemSpacing.x + ImGui::CalcTextSize( ">>" ).x + style.FramePadding.x * 2.0f;
                const float32     rightX         = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                float32           endX           = ImGui::GetItemRectMax().x;
                float32           allEndX        = endX;
                for ( const float32 width : getState()._arrSectionWidth )
                {
                    allEndX += separatorWidth + width;
                }
                size_t firstOverflow = kSectionCount;
                if ( allEndX > rightX )
                {
                    // 넘치면 "»" 단추 자리를 남기고 든 데까지만 줄에 둔다.
                    firstOverflow = 0;
                    while ( firstOverflow < kSectionCount && endX + separatorWidth + getState()._arrSectionWidth[static_cast<Section>( firstOverflow )] + overflowWidth <= rightX )
                    {
                        endX += separatorWidth + getState()._arrSectionWidth[static_cast<Section>( firstOverflow++ )];
                    }
                }
                for ( size_t i = 0; i < firstOverflow; ++i )
                {
                    EditorWidgets::drawToolbarSeparator();
                    drawSection( state, static_cast<Section>( i ) );
                }
                if ( firstOverflow == kSectionCount )
                    return;
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, ">>" } ) )
                    EditorInputGUI::openPopup( kOverflowPopupID );
                EditorAutomationMarks::record( "toolbar.overflow" );
                // 접힌 펼침 안의 단추도 내놓은 것이다 — 기본 배율(모니터 DPI)이 크면 세션 옵션이 펼침에 들어 자체 테스트가 "단추 없음" 으로 졌다.
                if ( firstOverflow <= static_cast<size_t>( Section::SessionParams ) )
                    getState()._bAutoplayOffered = GameAutoplay::findActive() != nullptr ? SW_TRUE : SW_FALSE;
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ToolbarOverflow" ) );
                const EditorPopupScope popupScope = EditorInputGUI::beginPopup( kOverflowPopupID );
                if ( popupScope.isOpen() == false )
                    return;
                for ( size_t i = firstOverflow; i < kSectionCount; ++i )
                {
                    drawSection( state, static_cast<Section>( i ) );
                }
            }

            /** @brief 미저장 씬에서 Play 를 눌렀을 때의 확인 모달입니다. */
            static void drawUnsavedPlayPopup()
            {
                if ( getState()._bConfirmUnsavedPlay != SW_FALSE )
                {
                    EditorInputGUI::openPopup( kUnsavedPopupID );
                    getState()._bConfirmUnsavedPlay = SW_FALSE;
                }
                const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( kUnsavedPopupID );
                if ( popupScope.isOpen() == false )
                    return;
                ImGui::TextUnformatted( SW_LOCKEY( "EdText", "SceneHasUnsavedChangesPlayAnyway" ) );
                if ( EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Play" ), "toolbar.playAnyway" } ) == EditorWidgets::ConfirmChoice::Confirm )
                    EditorPlayToolbarViewModel::get().startSession( getState()._pendingSession );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorPlayToolbar::draw()
    {
        // 멀티 프로세스 재생의 로그 · 종료 알림은 툴바가 프레임마다 모은다(Multiplayer 창을 닫아도).
        EditorPlayToolbarViewModel& model = EditorPlayToolbarViewModel::get();
        model.updateNetPlay();
        const EditorPlayToolbarViewState& state = model.gather();

        ImGuiViewport*             pViewport = ImGui::GetMainViewport();
        const ImGuiStyle&          style     = ImGui::GetStyle();
        const float32              height    = ImGui::GetFrameHeight() + style.WindowPadding.y * 2.0f;
        constexpr ImGuiWindowFlags kFlags    = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
        if ( ImGui::BeginViewportSideBar( "##EditorPlayToolbar", pViewport, ImGuiDir_Up, height, kFlags ) )
        {
            EditorPlayToolbarInternal::drawTransportControls( state );
            EditorPlayToolbarInternal::drawTrailingSections( state );
        }
        ImGui::End();
        EditorPlayToolbarInternal::drawUnsavedPlayPopup();
    }

    bool EditorPlayToolbar::wasAutoplayButtonOffered()
    {
        return EditorPlayToolbarInternal::getState()._bAutoplayOffered != SW_FALSE;
    }
} // namespace sw::editor
