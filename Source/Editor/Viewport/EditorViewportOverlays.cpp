#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"
#include "Editor/Shell/Widget/EditorDebugHUDControls.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportClient.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/EditorViewportCamera.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportOverlaysViewModel.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/SceneViewOverlayLayoutSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportOverlaysInternal
        {
            static constexpr float32 kToolbarBackgroundAlpha = 0.88f;
            static constexpr float32 kGripDotTopRatio        = 0.3f;
            static constexpr float32 kGripDotRowRatio        = 0.2f;

            static constexpr EditorPx kSnapDistance{ 16.0f }; ///< 가장자리에 붙는 거리(배율 1)
            static constexpr EditorPx kEdgeMargin{ 6.0f };    ///< 가장자리에 붙은 바와 뷰포트 테두리 사이(배율 1)
            static constexpr EditorPx kBarPaddingX{ 4.0f };   ///< 바 안쪽 여백 · 항목 사이 가로
            static constexpr EditorPx kBarPaddingY{ 3.0f };
            static constexpr EditorPx kBarRounding{ 4.0f };
            static constexpr EditorPx kGripWidth{ 10.0f };
            static constexpr EditorPx kGripDotRadius{ 1.2f };
            static constexpr EditorPx kGripDotLeft{ 3.0f };          ///< 손잡이 왼쪽에서 첫 점 열까지
            static constexpr EditorPx kGripDotPitch{ 4.0f };         ///< 점 열 사이
            static constexpr float32  kViewModeComboColumns = 13.0f; ///< 보기 모드 콤보 폭(숫자 "0" 칸 수)
            static constexpr float32  kCameraSpeedColumns   = 9.0f;  ///< 카메라 속도 슬라이더 폭(칸 수)

            /** @brief 트랜스폼 바의 스냅 간격 고르기 한 칸(값과 그 표시 글)입니다. */
            struct SnapChoice
            {
                float32     _value;
                const utf8* _pLabel;
            };
            static constexpr SnapChoice kArrGridSnap[] = {
                { 0.1f,  "0.1"},
                { 0.5f,  "0.5"},
                { 1.0f,  "1.0"},
                { 5.0f,  "5.0"},
                {10.0f, "10.0"}
            };
            static constexpr SnapChoice kArrRotationSnap[] = {
                { 5.0f,  "5\xc2\xb0"},
                {15.0f, "15\xc2\xb0"},
                {45.0f, "45\xc2\xb0"},
                {90.0f, "90\xc2\xb0"}
            }; // 5° …(UTF-8 도 기호)
            static constexpr SnapChoice kArrScaleSnap[] = {
                { 0.1f,  "0.1"},
                {0.25f, "0.25"},
                { 0.5f,  "0.5"},
                { 1.0f,  "1.0"}
            };

            // 씬 뷰 오버레이 바들의 내용(보기 · 표시 · 도구 · 트랜스폼)이다. 바 창 · 위치는 위 클래스가 정하고, 바가 왼쪽 · 오른쪽에 붙으면 bVertical 이 참이라 항목을 세로로 쌓는다.
            /**
             * @brief 스냅 켜기 아이콘 토글과 간격 콤보를 그립니다.
             * @details 켜기 단추는 그 조작(이동 · 회전 · 크기)의 아이콘이다 — 언리얼 뷰포트 툴바의 스냅 묶음(아이콘 + 값)과 같다. 예전 글 단추("Grid Snap" · "Rot Snap")는
             *          크기 스냅을 더하자 기본 배치(1600 폭)에서 막대가 캔버스 밖으로 잘렸다.
             */
            template <size_t kChoiceCount>
            static void drawSnapToggleCombo( const utf8* pToggleID, const utf8* pIcon, EditorWidgets::WidgetID comboID, bool& bEnabled, float32& value,
                                             const SnapChoice ( &arrChoice )[kChoiceCount], int32 fallbackIndex, bool bVertical, const utf8* pToggleTooltip,
                                             const utf8* pValueTooltip, const utf8* pToggleMark )
            {
                constexpr int32 valueCount = static_cast<int32>( kChoiceCount );
                const utf8*     arrLabel[kChoiceCount]{};
                for ( size_t index = 0; index < kChoiceCount; ++index )
                {
                    arrLabel[index] = arrChoice[index]._pLabel;
                }
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, pToggleID, bEnabled, pIcon, pToggleTooltip } ) )
                    bEnabled = ( bEnabled == false );
                EditorAutomationTags::record( pToggleMark );

                nextItem( bVertical );
                // 폭은 가장 긴 값 글자 + 펼침 화살표다 — 고정 픽셀(60 · 65)은 글꼴이 바뀌자 "15 de" 로 잘렸다.
                float32 labelWidth = 0.0f;
                for ( int32 index = 0; index < valueCount; ++index )
                {
                    labelWidth = MathUtil::max( labelWidth, ImGui::CalcTextSize( arrLabel[index] ).x );
                }
                EditorWidth::measured( labelWidth + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f ).applyToNextItem();

                int32 currentIndex = fallbackIndex;
                for ( int32 index = 0; index < valueCount; ++index )
                {
                    if ( MathUtil::isNearlyEqual( value, arrChoice[index]._value, MathUtil::kCoarseEpsilon ) )
                    {
                        currentIndex = index;
                        break;
                    }
                }

                if ( EditorWidgets::combo( comboID, &currentIndex, arrLabel, valueCount ) )
                {
                    if ( 0 <= currentIndex && currentIndex < valueCount )
                        value = arrChoice[currentIndex]._value;
                }
                EditorWidgets::drawTooltip( pValueTooltip );
            }

            static void nextItem( bool bVertical )
            {
                if ( bVertical == false )
                    ImGui::SameLine();
            }

            /** @brief 보기 모드 항목을 열거(RenderViewMode) 순서로 그리고 이번 프레임에 고른 모드를 돌려줍니다. 자동화 태그는 `<pTagPrefix>.<이름>` 입니다. */
            static optional<RenderViewMode> drawViewModeItems( const EditorViewportOverlayViewState& state, const optional<RenderViewMode>& currentMode, const utf8* pTagPrefix )
            {
                optional<RenderViewMode> pickedMode;
                for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
                {
                    const RenderViewMode mode  = static_cast<RenderViewMode>( modeIndex );
                    const utf8*          pName = EnumNameCache::getEnumName( mode );
                    // 이 디바이스 · 파이프라인이 그리지 못하는 모드(2D 의 노출 False Color 같은)는 회색으로 끈다. 언리얼도 지원하지 않는 버퍼 보기를 메뉴에서 끈다.
                    const bool bSupported = ( state._supportedViewModeMask & ( 1u << modeIndex ) ) != 0u;
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSupported == false );
                        if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeStableLabel( LocalizedText::findEnum( mode ), pName ), currentMode == mode } ) )
                            pickedMode = mode;
                    }
                    EditorAutomationTags::recordFormat( "%#.%#", pTagPrefix, StringUtil::toLower( pName ) );
                }
                return pickedMode;
            }

            /** @brief 두 보기 모드 비교의 단추와 팝업(모드 고르기 · 나눔 자리)을 그립니다. */
            static void drawComparisonControls( EditorViewportOverlayBars& overlayBars, const EditorViewportOverlayViewState& state )
            {
                const bool bComparisonOn = overlayBars._comparisonViewMode.has_value();
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##compare", bComparisonOn, SW_EDITOR_ICON( "Layers" ), SW_LOCKEY( "EdCommon", "CompareViewModes" ) } ) )
                    EditorInputGUI::openPopup( "##ViewportComparePopup" );
                EditorAutomationTags::record( "viewport.compare" );
                const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ViewportComparePopup" );
                if ( popupScope.isOpen() == false )
                    return;
                EditorChrome::setNextItemWidthColumns( kViewModeComboColumns );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##CompareSplit" ), &overlayBars._comparisonSplit, 0.0f, 1.0f, "%.2f" );
                EditorAutomationTags::record( "viewport.compareSplit" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "CompareSplit" ) );
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdCommon", "CompareOff" ), bComparisonOn == false } ) )
                    overlayBars._comparisonViewMode.reset();
                EditorAutomationTags::record( "viewport.compareOff" );
                if ( const optional<RenderViewMode> pickedMode = drawViewModeItems( state, overlayBars._comparisonViewMode, "viewport.compare" ) )
                    overlayBars._comparisonViewMode = pickedMode;
            }

            static void drawViewBar( EditorViewportOverlayBars& overlayBars, bool bVertical, const EditorViewportOverlayViewState& state )
            {
                {
                    // 씬 뷰의 보기 모드다(`FrameRenderer::setSceneViewMode`) — 게임 뷰는 늘 주 출력 모드(Lit)로 그린다(언리얼 뷰포트마다의 View Mode).
                    // 값이 아니라 렌더러 상태가 원본이므로 프레임마다 모은 값(`EditorViewportOverlayViewState::_sceneViewMode`)을 표시하고, 고르면 요청 칸에 적는다. 항목 목록은 보기 모드 열거(RenderViewMode)를 돈다.
                    // 렌더러가 없는 호스트(테스트 하네스)에서는 값이 비어 콤보를 막는다.
                    const bool           bHasRenderer = state._sceneViewMode.has_value();
                    const RenderViewMode currentMode  = bHasRenderer ? *state._sceneViewMode : RenderViewMode::Lit;

                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasRenderer == false );
                        EditorChrome::setNextItemWidthColumns( kViewModeComboColumns );
                        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##ViewMode", LocalizedText::findEnum( currentMode ) );
                        EditorAutomationTags::record( "viewport.viewMode" ); // 시나리오가 콤보를 열고 항목(`viewport.viewMode.<이름>`)을 누른다
                        if ( combo.isOpen() )
                        {
                            const optional<RenderViewMode> pickedMode = drawViewModeItems( state, currentMode, "viewport.viewMode" );
                            if ( pickedMode.has_value() && bHasRenderer )
                                overlayBars._requestedViewMode = pickedMode;
                        }
                    }
                    const utf8* pViewModeTooltip = SW_LOCKEY( "EdCommon", "ViewModeNoRenderer" );
                    if ( bHasRenderer )
                        pViewModeTooltip = SW_LOCKEY( "EdCommon", "ViewMode" );
                    EditorWidgets::drawTooltip( pViewModeTooltip );
                }

                nextItem( bVertical );
                drawComparisonControls( overlayBars, state );

                nextItem( bVertical );
                {
                    const bool b2D = overlayBars._viewDimension == ViewDimension::Flat2D;
                    if ( EditorWidgets::drawButton( { EditorButtonType::StateIcon, "##viewDimension", b2D, SW_EDITOR_ICON( "Sprite" ), SW_LOCKEY( "EdCommon", "View2D" ),
                                                      SW_EDITOR_ICON( "Cube" ), SW_LOCKEY( "EdCommon", "View3D" ) } ) )
                        overlayBars._viewDimension = b2D ? ViewDimension::Scene3D : ViewDimension::Flat2D;
                    EditorAutomationTags::record( "viewport.dimension" );
                }

                nextItem( bVertical );
                EditorChrome::setNextItemWidthColumns( kCameraSpeedColumns );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##CamSpeed" ), &overlayBars._cameraSpeed, EditorViewportCamera::kFlySpeedMin, EditorViewportCamera::kFlySpeedMax, "%.1f" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "CameraSpeed" ) );
            }

            /** @brief 렌더 표시 플래그 단추와 목록 팝업입니다. 하나라도 껐으면 단추가 켜진 모양이다(그림이 평소와 다른 까닭이 보이게). 이름은 `-gv_hiddenShowFlags` 에 적는 그대로다. */
            static void drawShowFlagsButton( const EditorViewportOverlayViewState& state )
            {
                bool bAnyHidden = false;
                for ( const EditorViewportOverlayViewState::ShowFlagRow& flag : state._listShowFlag )
                {
                    bAnyHidden = bAnyHidden || flag._bShown == false;
                }
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##showFlags", bAnyHidden, SW_EDITOR_ICON( "Filter" ), SW_LOCKEY( "EdCommon", "ViewportShowFlags" ) } ) )
                    EditorInputGUI::openPopup( "##ViewportShowFlagsPopup" );
                EditorAutomationTags::record( "viewport.showFlags" );
                if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ViewportShowFlagsPopup" ) )
                {
                    for ( uint32 flagIndex = 0; flagIndex < static_cast<uint32>( state._listShowFlag.size() ); ++flagIndex )
                    {
                        const EditorViewportOverlayViewState::ShowFlagRow& flag   = state._listShowFlag[flagIndex];
                        bool                                               bShown = flag._bShown;
                        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, flag._pName, &bShown } ) )
                            EditorViewportOverlaysViewModel::setRenderFlagShown( flagIndex, bShown );
                        EditorAutomationTags::recordFormat( "viewport.showFlag.%#", StringUtil::toLower( flag._pName ) );
                    }
                }
            }

            static void drawDisplayBar( EditorViewportOverlayBars& overlayBars, bool bVertical, const EditorViewportOverlayViewState& state )
            {
                // 씬 뷰 HUD — 게임 HUD 와 같은 섹션(언리얼 뷰포트 stat 에 해당). 켜고 끄기는 뷰마다, 섹션은 오른쪽 클릭 팝업(게임 HUD 와 같은 설정).
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##hud", overlayBars._bShowHUD, SW_EDITOR_ICON( "Chart" ), SW_LOCKEY( "EdCommon", "ViewportHUD" ) } ) )
                    overlayBars._bShowHUD = ( overlayBars._bShowHUD == false );
                EditorAutomationTags::record( "viewport.hud" );
                EditorDebugHUDControls::drawSectionPopupOnRightClick( "##sceneHUDSections" );
                nextItem( bVertical );
                drawShowFlagsButton( state );
                nextItem( bVertical );
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##grid", overlayBars._bShowGrid, SW_EDITOR_ICON( "Grid" ), SW_LOCKEY( "EdCommon", "ViewportGrid" ) } ) )
                    overlayBars._bShowGrid = ( overlayBars._bShowGrid == false );
                nextItem( bVertical );
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##cube", overlayBars._bShowOrientationCube, SW_EDITOR_ICON( "Axes" ),
                                                  SW_LOCKEY( "EdCommon", "ViewportOrientationCube" ) } ) )
                    overlayBars._bShowOrientationCube = ( overlayBars._bShowOrientationCube == false );

                // 컴포넌트 시각화 토글은 시각화 레지스트리에서 만든다. 시각화를 더해도 여기는 그대로다.
                for ( uint32 index = 0; index < EditorViewportVisualizer::getCount(); ++index )
                {
                    const EditorVisualizerRegistration& visualizer = EditorViewportVisualizer::getAt( index );
                    const bool                          bOn        = overlayBars._visualizerToggles.isOn( visualizer );

                    nextItem( bVertical );
                    const ScopedEditorID idScope( visualizer._pID );
                    // 등록은 키(`SW_LOCKEYREF`)를 든다 — 지금 언어로 풀어 보이고, 버튼 ID 는 시각화 id 로 고정한다.
                    const utf8* const pLabel = LocalizedText::find( visualizer._pToggleLabel, visualizer._pToggleLabel );
                    const bool        bPressed =
                        visualizer._pIconName.isEmpty() == false
                            ? EditorWidgets::drawButton( { EditorButtonType::Icon, "##visualizer", bOn, EditorIconGlyphTable::findGlyphByName( visualizer._pIconName ) } )
                            : EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( pLabel, visualizer._pID ), bOn } );
                    if ( EditorWidgets::isTooltipHovered() ) // 글은 머문 프레임에만 짓는다(단추가 시각화 수만큼이다)
                    {
                        fixed_string<constant::buffer::kMax256> tooltip;
                        formatstring( tooltip, "%#: %#", pLabel, LocalizedText::find( visualizer._pTooltip, visualizer._pTooltip ) );
                        EditorWidgets::drawTooltip( tooltip.c_str() );
                    }
                    if ( bPressed )
                        overlayBars._visualizerToggles.setOn( visualizer, bOn == false );
                    EditorAutomationTags::recordFormat( "viewport.visualizer.%#", visualizer._pID );
                }

                nextItem( bVertical );
                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##surfaceSnap", overlayBars._bSurfaceSnap, SW_EDITOR_ICON( "Magnet" ), SW_LOCKEY( "EdCommon", "SurfaceSnap" ) } ) )
                    overlayBars._bSurfaceSnap = ( overlayBars._bSurfaceSnap == false );
            }

            /** @brief 북마크 칸 @p slot 의 툴팁입니다. 저장한 자리와 지금 시점을 저장하는 키를 줄로 적는다(가는 키는 메뉴 오른쪽 칸에 보인다). */
            static string makeBookmarkTooltip( const EditorViewportOverlayViewState::BookmarkRow& bookmark, uint32 slot )
            {
                string tooltip;
                if ( bookmark._bValid )
                {
                    fixed_string<constant::buffer::kMax128> positionText;
                    formatstring( positionText, "(%.1f, %.1f, %.1f)", static_cast<float64>( bookmark._position._x ),
                                  static_cast<float64>( bookmark._position._y ), static_cast<float64>( bookmark._position._z ) );
                    tooltip = SW_LOCKEYFORMAT( "EdCommon", "CameraBookmarkPosition", TextArgumentList().addText( "position", positionText.c_str() ) );
                }
                const string storeKey = EditorButtonShortcut::ofAction( EditorShortcutMap::getViewportSetBookmarkAction( slot ) ).makeLabel();
                if ( storeKey.empty() )
                    return tooltip;
                if ( tooltip.empty() == false )
                    tooltip += "\n";
                tooltip += SW_LOCKEYFORMAT( "EdCommon", "CameraBookmarkStoreKey", TextArgumentList().addText( "keys", storeKey.c_str() ) );
                return tooltip;
            }

            static void drawToolsBar( EditorViewportOverlayBars& overlayBars, bool bVertical, const EditorViewportOverlayViewState& state )
            {
                // 도구 모드 — 하나만 켜진다. 단추는 등록 줄(`SW_EDITOR_TOOL_MODE`)에서 나오므로 모드를 더해도 여기는 그대로다.
                const EditorViewportToolSubsystem& tools = EditorSubsystem::getInEditorScope<EditorViewportToolSubsystem>();
                for ( uint32 index = 0; index < NamedEntryRegistry<EditorToolModeRegistration>::getCount(); ++index )
                {
                    const utf8* const pModeID = NamedEntryRegistry<EditorToolModeRegistration>::getAt( index )._pID;
                    EditorCommandGUI::drawCommandIcon( pModeID, tools.isModeActive( pModeID ) );
                    nextItem( bVertical );
                }

                if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##bookmarks", false, SW_EDITOR_ICON( "Bookmark" ), SW_LOCKEY( "EdCommon", "CameraBookmarks" ) } ) )
                    EditorInputGUI::openPopup( "##ViewportBookmarksPopup" );

                if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ViewportBookmarksPopup" ) )
                {
                    ImGui::TextUnformatted( SW_LOCKEY( "EdText", "CameraBookmarks" ) );
                    ImGui::Separator();
                    for ( uint32 slot = 0; slot < EditorViewportOverlayViewState::kBookmarkSlotCount; ++slot )
                    {
                        const EditorViewportOverlayViewState::BookmarkRow& bookmark = state._arrBookmark[slot];
                        fixed_string<constant::buffer::kMax64>             arrLabel;
                        formatstring( arrLabel, "Slot %#: %#", slot + 1, bookmark._bValid ? bookmark._name.c_str() : "<Empty>" );
                        if ( EditorWidgets::drawMenuItem( { arrLabel.c_str(), false, bookmark._bValid ? nullptr : "", EditorButtonShortcut::ofAction( EditorShortcutMap::getViewportBookmarkAction( slot ) ) } ) )
                            overlayBars._requestedBookmarkSlot = slot;
                        if ( EditorWidgets::isTooltipHovered() )
                            EditorWidgets::showTooltip( makeBookmarkTooltip( bookmark, slot ) );
                    }
                }

                // 정렬은 둘 이상 골랐을 때만 쓴다 — 단추는 늘 두고 막아 둔다(바 크기가 선택마다 바뀌지 않게).
                const bool bCanAlign = state._selectedObjectCount >= 2;
                nextItem( bVertical );
                EditorWidgets::ButtonDesc alignButton{ EditorButtonType::Icon, "##align", false, SW_EDITOR_ICON( "Align" ), SW_LOCKEY( "EdCommon", "AlignSelected" ) };
                alignButton._pDisabledReason = bCanAlign ? nullptr : ""; // 막혀도 정렬이 무엇인지 툴팁은 보인다
                if ( EditorWidgets::drawButton( alignButton ) )
                    EditorInputGUI::openPopup( "##ViewportAlignPopup" );
                if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ViewportAlignPopup" ) )
                {
                    ImGui::TextUnformatted( SW_LOCKEY( "EdText", "MultiObjectAlignment" ) );
                    ImGui::Separator();
                    EditorCommandGUI::drawMenuItems( EditorMenuType::ViewportAlign ); // 항목 · 구분선은 명령의 등록 줄에서 나온다
                }
            }

            static void drawTransformBar( EditorViewportOverlayBars& overlayBars, bool bVertical, const EditorViewportOverlayViewState& toolbarState )
            {
                {
                    const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( toolbarState._selectedObjectCount == 0 );
                    if ( const optional<GizmoToolState> changed = EditorWidgets::drawGizmoOperationControls( "gizmo", toolbarState._gizmoTool, bVertical ) )
                        overlayBars._requestedGizmoTool = *changed;

                    nextItem( bVertical );
                    drawSnapToggleCombo( "##gridSnap", SW_EDITOR_ICON( "Grid" ), SW_WIDGET_ID( "##GridSnapVal" ), overlayBars._bGridSnap, overlayBars._gridSnapValue, kArrGridSnap, 2, bVertical,
                                         SW_LOCKEY( "EdCommon", "GridSnap" ),
                                         SW_LOCKEY( "EdCommon", "GridSnapSize" ), "viewport.gridSnap" );

                    nextItem( bVertical );
                    drawSnapToggleCombo( "##rotationSnap", SW_EDITOR_ICON( "Rotate" ), SW_WIDGET_ID( "##RotSnapVal" ), overlayBars._bRotationSnap, overlayBars._rotationSnapValue, kArrRotationSnap, 1, bVertical,
                                         SW_LOCKEY( "EdCommon", "RotationSnap" ),
                                         SW_LOCKEY( "EdCommon", "RotationSnapSize" ), "viewport.rotationSnap" );

                    // 크기 스냅 — 설정 · 기즈모는 이미 값을 읽는데 켤 단추가 없었다(언리얼 뷰포트 툴바 · Godot 스냅 설정은 이동 · 회전 · 크기 셋을 나란히 둔다).
                    nextItem( bVertical );
                    drawSnapToggleCombo( "##scaleSnap", SW_EDITOR_ICON( "Scale" ), SW_WIDGET_ID( "##ScaleSnapVal" ), overlayBars._bScaleSnap, overlayBars._scaleSnapValue, kArrScaleSnap, 0, bVertical,
                                         SW_LOCKEY( "EdCommon", "ScaleSnap" ),
                                         SW_LOCKEY( "EdCommon", "ScaleSnapSize" ), "viewport.scaleSnap" );
                }
            }
        };
    } // namespace

    EditorViewportClient::Overlays::Overlays()
        : _listBarState{}
        , _listBarInstance{}
        , _listPlaced{}
    {
    }

    EditorViewportClient::Overlays::BarInstance& EditorViewportClient::Overlays::getBarInstance( string_view barID )
    {
        BarInstance* pFound = VectorUtil::findBy<&BarInstance::_id>( _listBarInstance, barID );
        if ( pFound != nullptr )
            return *pFound;
        BarInstance instance{};
        instance._id = string{ barID };
        _listBarInstance.push_back( instance );
        return _listBarInstance.back();
    }

    const EditorViewportClient::Overlays::BarInstance* EditorViewportClient::Overlays::findBarInstance( string_view barID ) const
    {
        return VectorUtil::findBy<&BarInstance::_id>( _listBarInstance, barID );
    }

    void EditorViewportClient::Overlays::drawBarMenuItems()
    {
        for ( const SceneViewOverlayLayoutSubsystem::BarDesc& desc : SceneViewOverlayLayoutSubsystem::kArrBar )
        {
            const EditorOverlayBarState* pState = VectorUtil::findBy<&EditorOverlayBarState::_id>( _listBarState, string_view{ desc._pID } );
            if ( pState != nullptr && EditorWidgets::drawMenuItem( { desc._pTitle, pState->_bVisible } ) )
                EditorViewportOverlaysViewModel::setBarVisible( desc._pID, pState->_bVisible == false );
        }
        ImGui::Separator();
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ResetOverlays" ) } ) )
            EditorViewportOverlaysViewModel::resetToDefault();
    }

    void EditorViewportClient::Overlays::drawOverlaysMenu()
    {
        EditorViewportOverlaysViewModel::gather( _listBarState ); // 툴바는 바를 그리기 전에 그린다 — 메뉴의 보임 표시가 이번 프레임 값이다
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Layout" ), SW_LOCKEY( "EdButton", "Overlays" ), "Overlays" ) } ) )
            EditorInputGUI::openPopup( "##ViewportOverlaysMenu" );
        EditorAutomationTags::record( "sceneView.overlays" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "OverlaysMenu" ) );
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##ViewportOverlaysMenu" ) )
            drawBarMenuItems();
    }

    void EditorViewportClient::Overlays::draw( const float2& canvasMin, const float2& canvasSize, EditorViewportOverlayBars& overlayBars, const EditorViewportOverlayViewState& toolbarState )
    {
        EditorViewportOverlaysViewModel::gather( _listBarState );
        if ( canvasSize._x <= 1.0f || canvasSize._y <= 1.0f )
            return;
        _listPlaced.clear();
        for ( const EditorOverlayBarState& state : _listBarState )
        {
            if ( state._bVisible )
                drawBar( state, canvasMin, canvasSize, overlayBars, toolbarState );
        }
    }

    float2 EditorViewportClient::Overlays::moveOutOfPlacedBars( EditorOverlayDock dock, const float2& position, const float2& size ) const
    {
        constexpr EditorPx kBarSpacing{ 4.0f };
        const float32      spacing = kBarSpacing.toScreen();
        float2             moved   = position;
        // 바 수만큼만 되풀이한다 — 한 번 밀 때마다 겹친 바 하나를 넘는다.
        for ( size_t pass = 0; pass <= _listPlaced.size(); ++pass )
        {
            bool bOverlapped = false;
            for ( const PlacedBar& placed : _listPlaced )
            {
                const bool bOverlap = moved._x < placed._position._x + placed._size._x && placed._position._x < moved._x + size._x &&
                                      moved._y < placed._position._y + placed._size._y && placed._position._y < moved._y + size._y;
                if ( bOverlap == false )
                    continue;
                bOverlapped = true;
                switch ( dock )
                {
                    case EditorOverlayDock::Top:
                    {
                        moved._y = placed._position._y + placed._size._y + spacing;
                        break;
                    }
                    case EditorOverlayDock::Bottom:
                    {
                        moved._y = placed._position._y - size._y - spacing;
                        break;
                    }
                    case EditorOverlayDock::Left:
                    {
                        moved._x = placed._position._x + placed._size._x + spacing;
                        break;
                    }
                    case EditorOverlayDock::Right:
                    {
                        moved._x = placed._position._x - size._x - spacing;
                        break;
                    }
                    case EditorOverlayDock::Free:
                    {
                        break;
                    }
                }
            }
            if ( bOverlapped == false )
                break;
        }
        return moved;
    }

    void EditorViewportClient::Overlays::drawBar( const EditorOverlayBarState& state, const float2& canvasMin, const float2& canvasSize, EditorViewportOverlayBars& overlayBars,
                                                  const EditorViewportOverlayViewState& toolbarState )
    {
        const SceneViewOverlayLayoutSubsystem::BarDesc* pDesc    = SceneViewOverlayLayoutSubsystem::findBarDesc( state._id );
        BarInstance&                                    instance = getBarInstance( state._id );
        // 가장자리에 붙은 바는 테두리에서 조금 띄운다 — 뷰포트 안쪽 영역(여백을 뺀 크기)에서 위치를 계산한다.
        const float32 margin = EditorViewportOverlaysInternal::kEdgeMargin.toScreen();
        const float2  innerSize{ MathUtil::max( canvasSize._x - margin * 2.0f, 1.0f ), MathUtil::max( canvasSize._y - margin * 2.0f, 1.0f ) };
        float2        position = EditorViewportOverlayLayout::computePosition( state, instance._lastSize, innerSize );
        position               = float2{ position._x + margin, position._y + margin };
        // 같은 가장자리에 붙은 바끼리 겹치면 가장자리에서 먼 쪽으로 한 줄씩 밀어 낸다(유니티 Overlays 가 같은 쪽 바를 줄 세우듯).
        if ( state._dock != EditorOverlayDock::Free && instance._bDragging == false )
            position = moveOutOfPlacedBars( state._dock, position, instance._lastSize );
        if ( instance._bDragging )
            position = instance._dragPosition;
        instance._lastPosition = position;
        _listPlaced.push_back( PlacedBar{ state._dock, position, instance._lastSize } );

        const bool bVertical = EditorViewportOverlayLayout::isVertical( state );
        ImGui::SetCursorScreenPos( ImVec2{ canvasMin._x + position._x, canvasMin._y + position._y } );
        const Color             background = EditorColorUtil::fromImVec4( ImGui::GetStyleColorVec4( ImGuiCol_WindowBg ) );
        const ScopedEditorStyle barStyle( {
                                              { ImGuiCol_ChildBg, background.withAlpha( EditorViewportOverlaysInternal::kToolbarBackgroundAlpha ) }
        },
                                          { { ImGuiStyleVar_WindowPadding, EditorViewportOverlaysInternal::kBarPaddingX, EditorViewportOverlaysInternal::kBarPaddingY }, { ImGuiStyleVar_ItemSpacing, EditorViewportOverlaysInternal::kBarPaddingX, EditorViewportOverlaysInternal::kBarPaddingY }, { ImGuiStyleVar_ChildRounding, EditorViewportOverlaysInternal::kBarRounding } } );

        StringBuilder<constant::buffer::kMax128> childID;
        childID.appendFormat( "##overlay.%#", state._id );
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( childID.c_str(), EditorSize::inherit(),
                                                                            ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                                                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings );
            drawBarGrip( state, instance, position, canvasSize, innerSize, margin );

            // 접기 · 펴기(접으면 손잡이와 이름만)
            ImGui::SameLine();
            // 손잡이 옆 작은 접기 화살표다 — 상자 없이 흐린 글자로(띠마다 앞에 빈 상자가 하나씩 보였다).
            bool bToggle = false;
            {
                const ScopedEditorStyle colors{
                    { ImGuiCol_Button, Color::kTransparent },
                    { ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) }
                };
                bToggle = EditorWidgets::drawButton( EditorWidgets::ButtonDesc::arrow( "##collapse", state._bCollapsed ? ImGuiDir_Right : ImGuiDir_Down ) );
            }
            if ( bToggle )
                EditorViewportOverlaysViewModel::setBarCollapsed( state._id, state._bCollapsed == false );
            EditorAutomationTags::recordFormat( "overlay.collapse.%#", state._id );
            EditorWidgets::drawTooltip( state._bCollapsed ? SW_LOCKEY( "EdCommon", "OverlayExpand" ) : SW_LOCKEY( "EdCommon", "OverlayCollapse" ) );
            if ( state._bCollapsed )
            {
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled( "%s", pDesc != nullptr ? pDesc->_pTitle : state._id.c_str() );
            }
            else if ( pDesc != nullptr )
            {
                EditorViewportOverlaysInternal::nextItem( bVertical );
                switch ( pDesc->_bar )
                {
                    case SceneViewOverlayBar::View:
                        EditorViewportOverlaysInternal::drawViewBar( overlayBars, bVertical, toolbarState );
                        break;
                    case SceneViewOverlayBar::Transform:
                        EditorViewportOverlaysInternal::drawTransformBar( overlayBars, bVertical, toolbarState );
                        break;
                    case SceneViewOverlayBar::Display:
                        EditorViewportOverlaysInternal::drawDisplayBar( overlayBars, bVertical, toolbarState );
                        break;
                    case SceneViewOverlayBar::Tools:
                        EditorViewportOverlaysInternal::drawToolsBar( overlayBars, bVertical, toolbarState );
                        break;
                }
            }

            const ImVec2 size  = ImGui::GetWindowSize();
            instance._lastSize = float2{ size.x, size.y };
        }
    }

    void EditorViewportClient::Overlays::drawBarGrip( const EditorOverlayBarState& state, BarInstance& instance, const float2& position, const float2& canvasSize,
                                                      const float2& innerSize, float32 margin )
    {
        using Internal = EditorViewportOverlaysInternal;
        // 손잡이: 끌면 옮기고, 놓으면 가까운 가장자리에 붙인다. 오른쪽 클릭은 바 메뉴.
        const ImVec2 gripSize{ Internal::kGripWidth.toScreen(), ImGui::GetFrameHeight() };
        EditorWidgets::invisibleButton( "##grip", EditorSize::measured( gripSize ) );
        {
            const ImVec2  gripMin   = ImGui::GetItemRectMin();
            const ImU32   dotColor  = ImGui::GetColorU32( ImGui::IsItemHovered() || ImGui::IsItemActive() ? ImGuiCol_Text : ImGuiCol_TextDisabled );
            ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
            const float32 dotRadius = Internal::kGripDotRadius.toScreen();
            for ( uint32 row = 0; row < 3; ++row )
            {
                for ( uint32 column = 0; column < 2; ++column )
                {
                    pDrawList->AddCircleFilled( ImVec2{ gripMin.x + Internal::kGripDotLeft.toScreen() + Internal::kGripDotPitch.toScreen() * static_cast<float32>( column ), gripMin.y + gripSize.y * ( EditorViewportOverlaysInternal::kGripDotTopRatio + EditorViewportOverlaysInternal::kGripDotRowRatio * static_cast<float32>( row ) ) },
                                                dotRadius, dotColor );
                }
            }
        }
        EditorAutomationTags::recordFormat( "overlay.grip.%#", state._id );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "OverlayGrip" ) );
        if ( ImGui::IsItemActivated() )
        {
            instance._bDragging    = SW_TRUE;
            instance._dragPosition = position;
        }
        if ( instance._bDragging && ImGui::IsItemActive() )
        {
            // 끄는 동안에도 뷰포트 밖으로는 나가지 않는다.
            const ImVec2 delta     = ImVec2{ EditorInputGUI::getPointerState()._delta._x, EditorInputGUI::getPointerState()._delta._y };
            instance._dragPosition = float2{ MathUtil::clamp( instance._dragPosition._x + delta.x, 0.0f, MathUtil::max( canvasSize._x - instance._lastSize._x, 0.0f ) ),
                                             MathUtil::clamp( instance._dragPosition._y + delta.y, 0.0f, MathUtil::max( canvasSize._y - instance._lastSize._y, 0.0f ) ) };
        }
        if ( instance._bDragging && ImGui::IsItemDeactivated() )
        {
            instance._bDragging = SW_FALSE;
            // 놓은 위치(여백 안쪽 기준)로 붙은 쪽 · 비율을 정한다.
            EditorViewportOverlaysViewModel::dropBar( state._id, float2{ instance._dragPosition._x - margin, instance._dragPosition._y - margin }, instance._lastSize, innerSize,
                                                      EditorViewportOverlaysInternal::kSnapDistance.toScreen() );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginItemContextMenu( "##overlayMenu" ) )
            drawBarMenuItems();
    }

    float2 EditorViewportClient::Overlays::computeTopRightInset() const
    {
        float2 inset{};
        for ( const EditorOverlayBarState& state : _listBarState ) // 지난 프레임에 모은 배치(위치도 지난 프레임 값이다)
        {
            const BarInstance* pInstance = findBarInstance( state._id );
            if ( state._bVisible == false || pInstance == nullptr )
                continue;
            if ( state._dock == EditorOverlayDock::Top )
                inset._y = MathUtil::max( inset._y, pInstance->_lastPosition._y + pInstance->_lastSize._y );
            else if ( state._dock == EditorOverlayDock::Right )
                inset._x = MathUtil::max( inset._x, pInstance->_lastSize._x );
        }
        return inset;
    }
} // namespace sw::editor
