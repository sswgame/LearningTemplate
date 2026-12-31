#include "pch.h"

#include "Editor/Viewport/EditorViewportClient.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"

#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Config/EditorPreferences.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/EditorViewportClientViewModel.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kWheelDeadZone           = 0.01f;
        constexpr float32 kTopViewPitch            = 89.9f; ///< 바로 위(90°)는 위 방향이 무너진다
        constexpr float32 kSideViewYaw             = 90.0f;
        constexpr int32   kViewportGizmoMatrixSize = 16; ///< ImGuizmo 가 받는 4×4 행렬의 실수 수

        // 디버그 HUD 상자
        constexpr float32 kBoxCornerRadius = 6.0f;
        constexpr float32 kMinGraphMax     = 0.001f;

        /** @brief 상자 여백 · 열 간격 · 바깥 여백입니다. */
        constexpr EditorPx kHUDPadding{ 8.0f };
        constexpr EditorPx kHUDColumnGap{ 12.0f };
        constexpr EditorPx kHUDMargin{ 12.0f };

        /** @brief 그래프 높이입니다. */
        constexpr EditorPx kViewportGraphHeight{ 24.0f };

        /** @brief 고스트 고리의 반지름(m)과 점 수입니다. 놓일 자리를 보이는 표시일 뿐 오브젝트 크기가 아니다. */
        constexpr float32 kGhostRingRadius   = 0.5f;
        constexpr uint32  kGhostRingSegments = 24;

        /** @brief 고스트 법선 선의 길이(m)입니다. */
        constexpr float32 kGhostNormalLength = 0.75f;

        constexpr float32 kMarqueeFillAlpha = 0.15f;

        constexpr Duration kSlowHoverPick         = Duration::fromMilliseconds( 2 );   ///< 이보다 오래 걸린 호버 피킹은 비싸다고 판단한다
        constexpr Duration kSlowHoverPickInterval = Duration::fromMilliseconds( 100 ); ///< 비싸면 이만큼 간격을 둔다

        /** @brief 마주 보는 두 비행 키의 축 값입니다(@p positive 만 누르면 1, @p negative 만 누르면 -1, 둘 다거나 둘 다 아니면 0). */
        float32 readFlyAxis( EditorInputAction positive, EditorInputAction negative )
        {
            const float32 positiveValue = EditorInputGUI::isActionDown( positive ) ? 1.0f : 0.0f;
            const float32 negativeValue = EditorInputGUI::isActionDown( negative ) ? 1.0f : 0.0f;
            return positiveValue - negativeValue;
        }
    } // namespace

    // 선택 모드 — 변환 기즈모는 이 파일의 `draw` 가 그리므로 도구 함수가 없다.
    SW_EDITOR_TOOL_MODE( EditorGizmoViewModel, "Select", "Selects objects and moves, rotates and scales them with the gizmo", 100, nullptr,
                         EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Cursor" ) ).inScope( EditorKeyScope::panel( editorpanel::kSceneView ) ).withKey( Key::Digit1, ModifierKey::Shift ) );

    EditorViewportClient::EditorViewportClient()
        : _overlayBars{}
        , _toolbarState{}
        , _canvasHeight{ 0.0f }
        , _orientationCubeTopInset{ 0.0f }
        , _camera{}
        , _picker{}
        , _gizmo{}
        , _gizmoViewModel{}
        , _gizmoState{}
        , _canvasOverlay{}
        , _overlays{}
        , _hudModel{}
        , _hudView{}
        , _visualizerStats{}
        , _visualizerDrawList{}
        , _listScreenBillboard{}
        , _assetPlacement{}
        , _contextMenuObjectID{ 0 }
        , _contextMenuWorldPosition{}
        , _bContextMenuHasWorldPosition{ SW_FALSE }
        , _bMaximized{ SW_FALSE }
        , _reserved{ 0 }
    {
        // 어떤 시각화가 기본으로 켜지는지는 시각화 등록 항목이 정한다. 스냅, 카메라 속도, 표시 기본값은 환경설정(Editor/Viewport)에서 온다.
        const EditorViewportPreferences& preferences = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorViewportPreferences>();
        _overlayBars._cameraSpeed                    = preferences._cameraSpeed;
        _overlayBars._gridSnapValue                  = preferences._gridSnapValue;
        _overlayBars._rotationSnapValue              = preferences._rotationSnapValue.degrees(); // 도구 막대 · ImGuizmo 는 도
        _overlayBars._scaleSnapValue                 = preferences._scaleSnapValue;
        _overlayBars._bShowHUD                       = preferences._bShowHUD;
        _overlayBars._bShowGrid                      = preferences._bShowGrid;
        _overlayBars._bShowOrientationCube           = preferences._bShowOrientationCube;
    }

    uint32 EditorViewportClient::findDrawnBillboardGlyph( uint64 objectID ) const
    {
        for ( const EditorVisualizerScreenBillboard& badge : _listScreenBillboard )
        {
            if ( badge._objectID == objectID )
                return badge._codePoint;
        }
        return 0;
    }

    void EditorViewportClient::resetCameraToDefault()
    {
        _camera.resetToDefault();
        _overlayBars._cameraSpeed = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorViewportPreferences>()._cameraSpeed;
    }

    void EditorViewportClient::update( float32 deltaTime, bool bWindowFocused, bool bWindowHovered )
    {
        const EditorPointerState pointer = EditorInputGUI::getPointerState();
        // 비행(오른쪽 단추를 누른 채 WASD)은 모드 레이어다 — 누른 동안만 켜서 같은 W 가 기즈모 모드(패널 레이어)와 겹치지 않는다(우선순위가 높고 아래를 막는다).
        const bool bAlt    = pointer.hasModifier( ModifierKey::Alt );
        const bool bFlying = ( bWindowHovered || bWindowFocused ) && bAlt == false && pointer.isDown( MouseButton::Right );
        EditorInputGUI::setScopeEnabled( EditorKeyScope::viewportFlight(), bFlying );
        EditorInputGUI::setToolMode( EditorSubsystem::getInEditorScope<EditorViewportToolSubsystem>().getActiveModeID() );
        if ( bWindowHovered || bWindowFocused )
        {
            _camera.applyBookmarkRequest( _overlayBars._requestedBookmarkSlot );

            // 키는 `Editor.Panel.scene_view` 레이어의 액션이다(씬 뷰가 포커스이고 글을 치는 중이 아닐 때만 발화한다).
            // 1 ~ 9 는 북마크로 가고 Ctrl+1 ~ 9 는 지금 시점을 저장한다(viewport.bookmarkN · viewport.setBookmarkN).
            // 수정 키는 정확히 맞아야 발화하므로 Shift · Alt 를 누른 숫자는 어느 쪽도 아니다 — Shift+숫자는 도구 모드, Alt+숫자는 그 모드의 하위 도구다.
            for ( uint32 slot = 0; slot < editorinput::kViewportBookmarkCount; ++slot )
            {
                if ( EditorInputGUI::wasActionTriggered( EditorShortcutMap::getViewportSetBookmarkAction( slot ) ) )
                    _camera.saveBookmark( slot );
                else if ( EditorInputGUI::wasActionTriggered( EditorShortcutMap::getViewportBookmarkAction( slot ) ) )
                    _camera.goToBookmark( slot );
            }
            if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportFrameSelected ) )
                _camera.frameSelected();
            if ( bFlying == false )
                processShortcutKeys();

            // 휠은 직교 보기에서 확대 · 축소, 원근 보기에서 궤도 거리 줌(dolly)이다. 가운데 단추 끌기는 팬이다(언리얼 · 유니티 · Godot).
            const bool bWheel = bWindowHovered && MathUtil::abs( pointer._wheel ) > kWheelDeadZone;
            if ( bAlt )
            {
                _camera.processOrbitInput( pointer );
            }
            else if ( bFlying )
            {
                // 이동 키(WASD + QE)는 비행 레이어(`Editor.Viewport.Fly`, 오른쪽 단추를 누른 동안 켜진다)의 액션이다.
                const float3 flyAxes{ readFlyAxis( EditorInputAction::ViewportFlyRight, EditorInputAction::ViewportFlyLeft ),
                                      readFlyAxis( EditorInputAction::ViewportFlyUp, EditorInputAction::ViewportFlyDown ),
                                      readFlyAxis( EditorInputAction::ViewportFlyForward, EditorInputAction::ViewportFlyBack ) };
                _camera.processFlyInput( pointer, flyAxes, deltaTime, _overlayBars._cameraSpeed );
            }
            else
            {
                if ( pointer.isDown( MouseButton::Middle ) && bWindowHovered )
                    _camera.pan( pointer._delta._x, pointer._delta._y, _canvasHeight );
                if ( bWheel )
                {
                    if ( _camera.isOrthographicView() )
                        _camera.zoomOrthographic( pointer._wheel );
                    else
                        _camera.dolly( pointer._wheel );
                }
            }
        }

        EditorViewportClientViewModel::applyCamera( _camera );
    }

    void EditorViewportClient::processShortcutKeys()
    {
        // 기즈모 모드는 유니티, 언리얼, Godot 모두 W, E, R 이다. Q 와 Space 는 다음 모드로 순환한다(Space 는 언리얼). Shift+Space 는 씬 뷰 최대화다.
        // 키는 `Editor.Panel.scene_view` 레이어가 정한다 — 수정 키는 정확히 맞아야 발화하므로 Ctrl+R 이 R 이 되지 않는다.
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportGizmoTranslate ) )
            EditorViewportClientViewModel::setGizmoOperation( GizmoOperation::Translate );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportGizmoRotate ) )
            EditorViewportClientViewModel::setGizmoOperation( GizmoOperation::Rotate );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportGizmoScale ) )
            EditorViewportClientViewModel::setGizmoOperation( GizmoOperation::Scale );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportGizmoCycle ) )
            EditorViewportClientViewModel::setGizmoOperation( EnumRange<GizmoOperation>::getNextWrapped( EditorViewportClientViewModel::getGizmoOperation() ) );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportToggleMaximize ) )
            toggleMaximize();
        // 직교 보기(Blender, Godot 키패드). 7 은 위, 1 은 앞, 3 은 오른쪽이고, 5 는 직교와 원근을 전환한다.
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewTop ) )
            _camera.setOrthographicView( kTopViewPitch, 0.0f );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewFront ) )
            _camera.setOrthographicView( 0.0f, 0.0f );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewRight ) )
            _camera.setOrthographicView( 0.0f, -kSideViewYaw );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportToggleOrthographic ) )
            _camera.toggleOrthographic();
    }

    void EditorViewportClient::toggleMaximize()
    {
        if ( _bMaximized == SW_TRUE )
        {
            _bMaximized = SW_FALSE;
            if ( EditorViewportClientViewModel::restoreMaximizedLayout() == false )
                SW_LOG_WARNING_ID( "EditorViewportClient.LayoutBeforeMaximizingGone", "The layout before maximizing is gone - use Panel > Reset Layout" );
            return;
        }
        if ( EditorViewportClientViewModel::maximizeSceneView() )
            _bMaximized = SW_TRUE;
    }

    void EditorViewportClient::drawOverlays( const float2& canvasMin, const float2& canvasSize )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.overlayBars" );
        // 모으기(Model) → 바 그리기(View, 값만 본다) → 바가 적은 요청 실행.
        EditorViewportOverlayViewState::gather( _toolbarState );
        _overlays.draw( canvasMin, canvasSize, _overlayBars, _toolbarState );
        _overlayBars.applyViewModeRequest();
        _overlayBars.applyGizmoToolRequest();
    }

    void EditorViewportClient::draw( const void* pTextureID, const float2& canvasSize )
    {
        _canvasHeight              = canvasSize._y; // 팬이 마우스 픽셀을 월드 길이로 바꾸는 데 쓴다(다음 프레임의 update)
        const ImVec2 imagePosition = ImGui::GetCursorScreenPos();
        if ( pTextureID != nullptr )
            EditorWidgets::image( pTextureID, EditorSize::measured( canvasSize._x, canvasSize._y ) );
        else
            EditorWidgets::dummy( EditorSize::measured( canvasSize._x, canvasSize._y ) );
        if ( void* const pComparisonID = _overlayBars.updateComparison( canvasSize ) ) // 격자 · 기즈모보다 먼저 그려 그 위에 보조선이 양쪽 모두 보인다
        {
            const float32     split  = _overlayBars._comparisonSplit;
            const float32     splitX = imagePosition.x + canvasSize._x * split;
            const ImVec2      imageMax{ imagePosition.x + canvasSize._x, imagePosition.y + canvasSize._y };
            ImDrawList* const pDrawList = ImGui::GetWindowDrawList();
            pDrawList->AddImage( reinterpret_cast<ImTextureID>( pComparisonID ), ImVec2{ splitX, imagePosition.y }, imageMax, ImVec2{ split, 0.0f }, ImVec2{ 1.0f, 1.0f } );
            pDrawList->AddLine( ImVec2{ splitX, imagePosition.y }, ImVec2{ splitX, imageMax.y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
        }
        EditorAutomationTags::record( "sceneView.canvas" ); // 시나리오가 씬 뷰 가운데를 누른다. 뷰포트 피킹과 카메라 비행에 쓴다
        // 캔버스(이미지)의 호버와 클릭은 지금 읽는다. 뒤에서 시각화가 레이블 위치에 항목을 추가하면(빌보드) "마지막 항목" 이 바뀐다.
        const bool bCanvasHovered = ImGui::IsItemHovered();
        const bool bCanvasClicked = EditorInputGUI::wasItemClicked();
        // 씬 뷰(메인 월드)가 포커스면 인스펙터 · 전역 명령이 다시 메인 선택을 겨눈다 — 미리보기 창이 걸어 둔 것을 푼다(`editor::EditorFocusUtil::getFocusedSelection`).
        if ( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) )
            EditorViewportClientViewModel::focusMainSelection();

        const float2                         canvasPosition{ imagePosition.x, imagePosition.y };
        const float32                        aspect = canvasSize._x / ( canvasSize._y > 0.0f ? canvasSize._y : 1.0f );
        EditorViewportClientViewModel::Frame frame{};
        if ( EditorViewportClientViewModel::gatherFrame( aspect, frame ) )
        {
            const float4x4& viewProj = frame._viewProj;

            float32 arrView[kViewportGizmoMatrixSize];
            float32 arrProj[kViewportGizmoMatrixSize];
            EditorViewportProjection::storeGizmoMatrix( arrView, frame._view );
            EditorViewportProjection::storeGizmoMatrix( arrProj, frame._projection );

            // 격자, 시각화, 자, 통계, 방향 큐브는 창의 그리기 목록에 그린다. 캔버스로 자르지 않으면 화면 밖으로 뻗은 선(카메라 절두체 등)이
            // 탭과 툴바 위까지 그려진다. 기즈모는 ImGuizmo 가 같은 사각형(SetRect)으로 자른다.
            ImDrawList*  pCanvasDrawList = ImGui::GetWindowDrawList();
            const ImVec2 canvasMax{ imagePosition.x + canvasSize._x, imagePosition.y + canvasSize._y };
            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            if ( _overlayBars._bShowGrid )
            {
                SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.grid" );
                _canvasOverlay.drawAdaptiveGrid( ImGui::GetWindowDrawList(), canvasPosition, canvasSize, arrView, arrProj, _camera.getPosition(), _overlayBars._viewDimension );
            }

            // 시각화는 씬 전체를 복사하지 않고 매니저의 레지스트리(카메라 · 물리)를 읽는다 — 씬 쪽 입력은 Model 이 채운다.
            EditorViewportToolSubsystem& tools = EditorSubsystem::getInEditorScope<EditorViewportToolSubsystem>();
            EditorViewportVisualizerArgs visualizerArgs{};
            EditorViewportClientViewModel::fillVisualizerScene( visualizerArgs );
            visualizerArgs._pDrawList       = ImGui::GetWindowDrawList();
            visualizerArgs._pViewProj       = &viewProj;
            visualizerArgs._canvasPosition  = canvasPosition;
            visualizerArgs._canvasSize      = canvasSize;
            visualizerArgs._bGizmoDragging  = _gizmo.isDragging();
            visualizerArgs._cameraDimension = frame._cameraDimension;
            visualizerArgs._pStats          = &_visualizerStats;
            visualizerArgs._pTools          = &tools;
            // 마우스 양보는 시각화가 매 프레임 다시 잡아야 유지된다(끄는 중에 토글을 꺼 그리기 함수가 안 돌아도 풀린다). 클릭 선택은 이 그리기 뒤라 같은 프레임의 첫 클릭도 양보를 본다.
            tools.getMouseCapture().beginFrame( static_cast<uint64>( ImGui::GetFrameCount() ) );
            // 모으기(Model, 씬을 읽는다) → 그리기(View, 값만 본다) — 언리얼 컴포넌트 비주얼라이저가 FPrimitiveDrawInterface 에 값을 넘기는 가름.
            // 선택 상자는 변환 세대가 오른 프레임에 다시 모은다 — 밀린 변환을 먼저 반영해야 새 세대에 옛 상자를 담지 않는다.
            EditorViewportClientViewModel::flushSceneTransforms();
            _visualizerDrawList.gatherAll( visualizerArgs, _overlayBars._visualizerToggles );
            {
                SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.visualizerDraw" );
                EditorViewportVisualizer::drawAll( visualizerArgs, _overlayBars._visualizerToggles, _visualizerDrawList, _listScreenBillboard );
            }

            _canvasOverlay.processRulerTool( ImGui::GetWindowDrawList(), canvasPosition, canvasSize, arrView, arrProj, _overlayBars._bShowRuler, _overlayBars._viewDimension );
            pCanvasDrawList->PopClipRect();

            // 피킹과 호버는 기즈모보다 먼저 본다. ImGuizmo::IsOver · IsUsing 은 지난 프레임에 그린 기즈모의 상태다.
            // 방향 큐브는 그리기 목록이라 ImGui 항목이 아니다 — 손잡이 위의 누름은 클릭 선택보다 먼저 받아 선택을 비우지 않는다(배치는 지난 프레임의 HUD 높이 아래다).
            const float2                                      mousePosition{ ImGui::GetMousePos().x, ImGui::GetMousePos().y };
            const EditorViewportGuides::OrientationCubeLayout cubeLayout = EditorViewportGuides::computeOrientationCube( canvasPosition, canvasSize, _orientationCubeTopInset, _camera.getRotation() );
            const optional<uint32>                            cubeHandle = _overlayBars._bShowOrientationCube && bCanvasHovered ? cubeLayout.findHandleAt( mousePosition ) : nullopt;
            const bool                                        bCubePress = cubeHandle.has_value() && EditorInputGUI::getPointerState().wasPressed( MouseButton::Left );
            if ( bCubePress )
                _camera.orbitTo( cubeLayout._arrHandle[*cubeHandle]._targetRotation );
            const bool              bGizmoBusy = _gizmo.isMouseOverDrawnGizmo();
            EditorViewportPickInput pickInput{};
            pickInput._viewProj             = viewProj;
            pickInput._canvasPosition       = canvasPosition;
            pickInput._canvasSize           = canvasSize;
            pickInput._skipObjectID         = frame._cameraObjectID;
            pickInput._pListScreenBillboard = &_listScreenBillboard;
            pickInput._viewDimension        = _overlayBars._viewDimension;
            _picker.processClick( pickInput, bCanvasClicked && tools.getMouseCapture().isCaptured() == false && cubeHandle.has_value() == false, bGizmoBusy );
            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            _picker.processMarquee( pickInput, pCanvasDrawList );
            pCanvasDrawList->PopClipRect();
            _picker.processHover( pickInput, bCanvasHovered, bGizmoBusy );
            tools.getSelectionBounds().setHoveredObjectID( _picker.getHoveredObjectID() );
            processContextMenu( pickInput, bCanvasHovered );

            {
                SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.gizmo" );
                EditorViewportClientViewModel::flushSceneTransforms();
                // 변환 기즈모는 선택 모드의 도구다. 그 모드에서도 모양 손잡이나 확장 도구(EditorViewportMouseCapture) 위에서는 마우스를 양보한다 — 손잡이는 기즈모 축 위에 놓인다.
                const bool bGizmoYields = tools.isModeActive( EditorGizmoViewModel::kModeID ) == false || tools.getMouseCapture().isCaptured();
                if ( bGizmoYields == false )
                {
                    // 모으기(Model) → 기즈모(View, 스냅샷만 읽고 명령을 낸다) → 적용 · 되돌리기(Model). 메인 뷰포트는 메인 선택이다.
                    EditorViewportClientViewModel::gatherGizmo( _gizmoState );
                    _gizmo.draw( _gizmoState, arrView, arrProj, canvasPosition, canvasSize, _overlayBars, "sceneView.gizmoCenter" );
                    EditorViewportClientViewModel::applyGizmo( _gizmoViewModel, _gizmo.getCommands() );
                }
            }

            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            {
                SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.hud" );
                // 위쪽이나 오른쪽에 붙은 오버레이 바 아래에 둔다(지난 프레임 위치). 방향 큐브는 HUD 박스 아래다.
                const float2 topRightInset = _overlays.computeTopRightInset();
                if ( _overlayBars._bShowHUD )
                    _hudModel.update( ImGui::GetIO().DeltaTime );
                const float32 hudBoxHeight = _overlayBars._bShowHUD ? _hudView.draw( ImGui::GetWindowDrawList(), canvasPosition, canvasSize, topRightInset, _hudModel ) : topRightInset._y;

                _orientationCubeTopInset = hudBoxHeight;
                if ( _overlayBars._bShowOrientationCube )
                {
                    const EditorViewportGuides::OrientationCubeLayout drawnCube = EditorViewportGuides::computeOrientationCube( canvasPosition, canvasSize, hudBoxHeight, _camera.getRotation() );
                    EditorViewportGuides::drawOrientationCube( ImGui::GetWindowDrawList(), drawnCube, mousePosition );
                }
            }
            pCanvasDrawList->PopClipRect();

            // 배치 고스트도 캔버스 안에만 그린다
            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            _assetPlacement.process( pCanvasDrawList, canvasPosition, canvasSize, viewProj, _overlayBars );
            pCanvasDrawList->PopClipRect();
        }

        // 모드는 도구 · 기즈모를 모두 그린 뒤, 끄는 중이 아닐 때 바꾼다 — 단추를 놓은 프레임의 놓기 명령(되돌리기 하나)이 사라지지 않는다.
        if ( EditorInputGUI::getPointerState().isDown( MouseButton::Left ) == false )
            EditorSubsystem::getInEditorScope<EditorViewportToolSubsystem>().applyRequestedMode();
    }

    void EditorViewportClient::processContextMenu( const EditorViewportPickInput& pickInput, bool bCanvasHovered )
    {
        // 오른쪽 단추를 끌기 문턱 안에서 떼고 그 누름 동안 날지 않았으면 메뉴다(R1). 끌었거나 WASD 로 날았으면 비행이었다 — 비행과 메뉴는 이 캔버스가 가른다.
        // 오브젝트 위면 오브젝트 메뉴(계층 창과 같은 명령, R4), 빈 곳이면 뷰포트 메뉴(여기 만들기 · 붙여 넣기. 확장이 없어도 열린다).
        const EditorPointerState pointer  = EditorInputGUI::getPointerState();
        const bool               bClicked = pointer.wasClickedWithoutDrag( MouseButton::Right ) && _camera.hasFlownDuringRightDrag() == false;
        const bool               bOpen    = bCanvasHovered && bClicked && pointer.hasModifier( ModifierKey::Alt ) == false;
        if ( bOpen )
        {
            EditorViewportPickHit hit{};
            _contextMenuObjectID = Picker::tryGetObjectUnderMouse( pickInput, hit ) ? hit._objectID : 0;

            Ray mouseRay{}; // 애셋 드롭과 같은 바닥: 2D 는 Z = 0, 3D 는 Y = 0
            _bContextMenuHasWorldPosition = EditorViewportProjectionUtil::tryMakeMouseRay( pickInput._viewProj.inverse(), pickInput._canvasPosition, pickInput._canvasSize, mouseRay ) &&
                                            EditorViewportRayPick::rayHitsGround( mouseRay, _overlayBars._viewDimension, _contextMenuWorldPosition );
        }

        EditorInputGUI::ContextMenuSubject subject{};
        subject._pPopupID           = _contextMenuObjectID != 0 ? "##ViewportObjectMenu" : "##ViewportContextMenu";
        subject._type               = _contextMenuObjectID != 0 ? EditorCommandTargetType::GameObject : EditorCommandTargetType::Viewport;
        subject._hoveredID          = _contextMenuObjectID;
        subject._worldPosition      = _contextMenuWorldPosition;
        subject._bHasWorldPosition  = _bContextMenuHasWorldPosition;
        subject._bCallerDecidesOpen = true;
        subject._bOpenRequested     = bOpen;
        // 메뉴를 여는 프레임에만 선택 id 를 모은다 — 열린 뒤의 대상은 `drawContextMenu` 가 든다.
        vector<uint64> listSelectedID;
        if ( bOpen )
            EditorViewportPickViewModel::getSelectedIDs( listSelectedID );
        subject._pListSelectedID = &listSelectedID;
        subject._selectOnly      = &EditorViewportPickViewModel::selectOnly;
        (void)EditorInputGUI::drawContextMenu( subject ); // 열렸는지는 쓰지 않는다
    }

    float32 EditorViewportClient::DebugHUDView::draw( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float2& topRightInset, const EditorDebugHUDViewModel& model )
    {
        using SectionSlot  = EditorDebugHUDViewModel::SectionSlot;
        _drawnSectionCount = 0;
        if ( pDrawList == nullptr )
            return 0.0f;
        const vector<SectionSlot>& listSlot                    = model.getSlots();
        const uint32               skippedProfilerSectionCount = model.getSkippedProfilerSectionCount();

        // 크기를 먼저 측정한다 — 제목 줄 · 이름 열 · 값 열 · 그래프.
        const float32                          lineHeight = ImGui::GetTextLineHeight();
        const float32                          padding    = kHUDPadding.toScreen();
        fixed_string<constant::buffer::kMax64> viewLine;
        formatstring( viewLine, "%.0f x %.0f", static_cast<float64>( canvasSize._x ),
                      static_cast<float64>( canvasSize._y ) );
        float32 labelWidth = ImGui::CalcTextSize( "view" ).x;
        float32 valueWidth = ImGui::CalcTextSize( viewLine.c_str() ).x;
        float32 height     = lineHeight;
        for ( const SectionSlot& slot : listSlot )
        {
            const DebugHUDSectionWriter& writer = *slot._pWriter;
            if ( writer.getLineCount() == 0 && writer.hasGraph() == false )
                continue;
            ++_drawnSectionCount;
            valueWidth = MathUtil::max( valueWidth, ImGui::CalcTextSize( slot._pRegistration->_pTitle ).x - labelWidth );
            height += lineHeight;
            for ( uint32 index = 0; index < writer.getLineCount(); ++index )
            {
                labelWidth = MathUtil::max( labelWidth, ImGui::CalcTextSize( writer.getLineAt( index )._label.c_str() ).x );
                valueWidth = MathUtil::max( valueWidth, ImGui::CalcTextSize( writer.getLineAt( index )._value.c_str() ).x );
                height += lineHeight;
            }
            height += writer.hasGraph() ? kViewportGraphHeight.toScreen() : 0.0f;
        }
        if ( skippedProfilerSectionCount > 0 )
            height += lineHeight;
        const float32 width = padding * 2.0f + labelWidth + kHUDColumnGap.toScreen() + valueWidth;
        const float32 x0    = canvasPosition._x + canvasSize._x - topRightInset._x - width - kHUDMargin.toScreen();
        const float32 y0    = canvasPosition._y + topRightInset._y + kHUDMargin.toScreen();
        const float32 boxH  = height + padding * 2.0f;
        pDrawList->AddRectFilled( ImVec2{ x0, y0 }, ImVec2{ x0 + width, y0 + boxH }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ), kBoxCornerRadius );
        pDrawList->AddRect( ImVec2{ x0, y0 }, ImVec2{ x0 + width, y0 + boxH }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBorder" ) ), kBoxCornerRadius );

        const float32 valueX = x0 + padding + labelWidth + kHUDColumnGap.toScreen();
        float32       y      = y0 + padding;
        pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), "view" );
        pDrawList->AddText( ImVec2{ valueX, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), viewLine.c_str() );
        y += lineHeight;
        for ( const SectionSlot& slot : listSlot )
        {
            const DebugHUDSectionWriter& writer = *slot._pWriter;
            if ( writer.getLineCount() == 0 && writer.hasGraph() == false )
                continue;
            pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ), slot._pRegistration->_pTitle );
            y += lineHeight;
            for ( uint32 index = 0; index < writer.getLineCount(); ++index )
            {
                const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
                pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Info" ) ), line._label.c_str() );
                pDrawList->AddText( ImVec2{ valueX, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), line._value.c_str() );
                y += lineHeight;
            }
            if ( writer.hasGraph() )
            {
                // 막대 그래프 — 값이 끝(getGraphMax)을 넘으면 꽉 찬 막대다.
                const vector<float32>& listValue = writer.getGraph();
                const float32          graphH    = kViewportGraphHeight.toScreen();
                const float32          barWidth  = ( width - padding * 2.0f ) / static_cast<float32>( MathUtil::max( listValue.size(), size_t{ 1 } ) );
                const float32          maxValue  = MathUtil::max( writer.getGraphMax(), kMinGraphMax );
                for ( size_t index = 0; index < listValue.size(); ++index )
                {
                    const float32 ratio = MathUtil::clamp( listValue[index] / maxValue, 0.0f, 1.0f );
                    const float32 bx    = x0 + padding + barWidth * static_cast<float32>( index );
                    pDrawList->AddRectFilled( ImVec2{ bx, y + graphH * ( 1.0f - ratio ) }, ImVec2{ bx + MathUtil::max( barWidth - 0.5f, 1.0f ), y + graphH },
                                              EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ) );
                }
                y += graphH;
            }
        }
        if ( skippedProfilerSectionCount > 0 )
        {
            fixed_string<constant::buffer::kMax64> note;
            formatstring( note, "%# section(s) need the profiler", skippedProfilerSectionCount );
            pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), note.c_str() );
        }
        return topRightInset._y + boxH + kHUDMargin.toScreen();
    }

    EditorViewportClient::AssetPlacement::AssetPlacement()
        : _drag{}
        , _stats{}
    {
    }

    void EditorViewportClient::AssetPlacement::process( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float4x4& viewProj, const EditorViewportOverlayBars& overlayBars )
    {
        EditorDragPayload inFlight{};
        if ( EditorInputGUI::peekPayload( EditorPayloadTypeSet{ EditorPayloadType::Asset }, inFlight ) == false )
        {
            _drag.end();        // 끌기가 끝났다 — 사본을 버린다
            _stats._yaw = 0.0f; // 다음 끌기는 회전 없이 시작한다
            return;
        }

        // 캔버스 사각형 전체가 타깃이다 — 캔버스 위에 그린 오버레이 · 기즈모 · HUD 아이템이 "마지막 아이템" 이 되어 놓은 것을 가로채지 않는다.
        EditorInputGUI::DropTargetDesc desc{ EditorPayloadTypeSet{ EditorPayloadType::Asset } };
        desc._phase   = EditorDropPhase::Hover;
        desc._pRectID = "##ViewportAssetDrop";
        desc._rectMin = canvasPosition;
        desc._rectMax = float2{ canvasPosition._x + canvasSize._x, canvasPosition._y + canvasSize._y };
        EditorInputGUI::DropResult drop{};
        if ( EditorInputGUI::acceptDrop( desc, drop ) == false )
            return;
        const string& assetPath  = drop._name;
        const bool    bDelivered = drop._bDelivered;

        // 판정 · 놓기(Model) — 커서 레이와 스냅 간격만 넘긴다.
        Ray                  mouseRay{};
        const bool           bRay = EditorViewportProjectionUtil::tryMakeMouseRay( viewProj.inverse(), canvasPosition, canvasSize, mouseRay );
        EditorPlacementGhost ghost{};
        if ( _drag.query( assetPath, bRay ? &mouseRay : nullptr, overlayBars._viewDimension, overlayBars._bGridSnap ? overlayBars._gridSnapValue : 0.0f, ghost ) == false )
            return;
        if ( ghost._bPlaceable )
            updateDragYaw();

        if ( bDelivered == false )
        {
            drawGhost( pDrawList, canvasPosition, canvasSize, viewProj, assetPath, ghost );
            _stats._ghostFrame = ImGui::GetFrameCount();
            _stats._surface    = ghost._hit._surface;
            return;
        }
        EditorPlacementDrag::recordDrop( _drag.drop( assetPath, ghost, _stats._yaw, overlayBars._viewDimension ), ghost, _stats );
    }

    void EditorViewportClient::AssetPlacement::updateDragYaw()
    {
        const float32 step = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorViewportPreferences>()._placementRotateStep.radians();
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportPlacementRotate ) )
            _stats._yaw = EditorPlacementDrag::stepYaw( _stats._yaw, step, 1 );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportPlacementRotateBack ) )
            _stats._yaw = EditorPlacementDrag::stepYaw( _stats._yaw, step, -1 );
    }

    void EditorViewportClient::AssetPlacement::drawGhost( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float4x4& viewProj, const string& assetPath,
                                                          const EditorPlacementGhost& ghost ) const
    {
        const EditorPlacementHit& hit           = ghost._hit;
        const ImVec2              mousePosition = ImGui::GetMousePos();
        constexpr EditorPx        kLabelOffset{ 16.0f };
        const float32             labelOffset = kLabelOffset.toScreen();
        const ImVec2              labelPosition{ mousePosition.x + labelOffset, mousePosition.y + labelOffset };
        const string              fileName{ PathUtil::getFileNamePart( assetPath ) };
        EditorAutomationTags::record( "sceneView.placementGhost" );

        if ( ghost._bPlaceable == false )
        {
            const string text = SW_LOCKEYFORMAT( "EdFormat", "PlacementOpensInstead", TextArgumentList().addText( "asset", fileName.c_str() ) );
            pDrawList->AddText( labelPosition, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ), text.c_str() );
            return;
        }
        if ( ghost._bFound == false )
        {
            // 색만으로 알리지 않는다 — 이유와 할 일을 글로 적는다
            const string text = SW_LOCKEYFORMAT( "EdFormat", "PlacementNoSurface", TextArgumentList().addText( "asset", fileName.c_str() ) );
            pDrawList->AddText( labelPosition, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Error" ) ), text.c_str() );
            return;
        }

        // 놓일 자리: 표면에 눕힌 고리 + 법선 선. 고리는 투영한 점을 잇는다(원근에 따라 타원이 된다)
        float3 tangent{};
        float3 bitangent{};
        float3::makeTangentBasis( hit._normal, tangent, bitangent );
        const ImU32        markerColor = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Marker" ) );
        constexpr EditorPx kMarkerLineWidth{ 2.0f };
        const float32      lineWidth = kMarkerLineWidth.toScreen();
        ImVec2             arrRing[kGhostRingSegments];
        uint32             ringCount = 0;
        for ( uint32 index = 0; index < kGhostRingSegments; ++index )
        {
            const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( kGhostRingSegments );
            const float3  point = hit._position + ( tangent * MathUtil::cos( angle ) + bitangent * MathUtil::sin( angle ) ) * kGhostRingRadius;
            if ( EditorViewportProjectionUtil::projectPoint( viewProj, point, canvasPosition, canvasSize, arrRing[ringCount] ) )
                ++ringCount;
        }
        if ( ringCount == kGhostRingSegments )
            pDrawList->AddPolyline( arrRing, static_cast<int32>( ringCount ), markerColor, ImDrawFlags_Closed, lineWidth );
        ImVec2 base{};
        ImVec2 tip{};
        if ( EditorViewportProjectionUtil::projectSegment( viewProj, hit._position, hit._position + hit._normal * kGhostNormalLength, canvasPosition, canvasSize, base, tip ) )
        {
            pDrawList->AddLine( base, tip, markerColor, lineWidth );
            constexpr EditorPx kMarkerRadius{ 3.0f };
            pDrawList->AddCircleFilled( base, kMarkerRadius.toScreen(), markerColor );
        }

        // 앞쪽 화살표: 놓기 전에 고른 회전(요)이 어디를 보게 하는지 — 고리 면 위에서 회전만큼 돈 접선 방향이다.
        const float3 facing = tangent * MathUtil::cos( _stats._yaw ) + bitangent * MathUtil::sin( _stats._yaw );
        (void)EditorViewportProjectionUtil::drawSegment( pDrawList, viewProj, hit._position, hit._position + facing * kGhostRingRadius, canvasPosition, canvasSize, markerColor, lineWidth ); // 카메라 뒤면 그릴 것이 없다

        const string text       = SW_LOCKEYFORMAT( "EdFormat", "PlacementOnSurface",
                                                   TextArgumentList().addText( "asset", fileName.c_str() ).addText( "surface", ghost._pSurfaceName ) );
        const ImU32  labelColor = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) );
        pDrawList->AddText( labelPosition, labelColor, text.c_str() );
        const string rotation = SW_LOCKEYFORMAT( "EdFormat", "PlacementRotation", TextArgumentList().addInteger( "degrees", MathUtil::roundToInt<int64>( MathUtil::toDegree( _stats._yaw ) ) ) );
        pDrawList->AddText( ImVec2{ labelPosition.x, labelPosition.y + ImGui::GetTextLineHeightWithSpacing() }, labelColor, rotation.c_str() );
    }

    EditorViewportClient::Picker::Picker()
        : _hoveredObjectID{ 0 }
        , _hoverPickDuration{}
        , _lastHoverPickTime{ 0.0 }
        , _hoverMousePosition{ -1.0f, -1.0f }
        , _marqueeStart{ 0.0f, 0.0f }
        , _marqueeMode{ SelectionMode::Replace }
        , _bMarqueeArmed{ SW_FALSE }
    {
    }

    void EditorViewportClient::Picker::processClick( const EditorViewportPickInput& input, bool bCanvasClicked, bool bGizmoBusy )
    {
        if ( bCanvasClicked == false )
            return;
        if ( bGizmoBusy )
            return;
        if ( EnumUtil::hasAnyFlag( EditorInputGUI::getModifierMask(), ModifierKey::Alt ) )
            return;
        // 씬 오브젝트는 순서가 없어 Shift(범위)는 더하기다(언리얼 뷰포트의 Shift 클릭).
        const SelectionMode   mode = SelectionModeInfo::fromModifiers( EditorInputGUI::getModifierMask() );
        EditorViewportPickHit hit{};
        const bool            bHit = tryGetObjectUnderMouse( input, hit );
        EditorViewportPickViewModel::applyClick( hit, mode );
        if ( bHit )
            return;
        _bMarqueeArmed = SW_TRUE;
        _marqueeStart  = EditorInputGUI::getPointerState()._position;
        _marqueeMode   = mode;
    }

    void EditorViewportClient::Picker::processMarquee( const EditorViewportPickInput& input, ImDrawList* pDrawList )
    {
        if ( _bMarqueeArmed == SW_FALSE )
            return;
        const EditorPointerState pointer = EditorInputGUI::getPointerState();
        const float2             minPosition{ MathUtil::min( _marqueeStart._x, pointer._position._x ), MathUtil::min( _marqueeStart._y, pointer._position._y ) };
        const float2             maxPosition{ MathUtil::max( _marqueeStart._x, pointer._position._x ), MathUtil::max( _marqueeStart._y, pointer._position._y ) };
        if ( pointer.isDown( MouseButton::Left ) )
        {
            // 끌기 문턱 안이면 아직 클릭이다 — 상자를 보이지 않는다(누를 때의 손떨림이 상자로 보이지 않게).
            if ( pointer.isDragging( MouseButton::Left ) )
            {
                const Color accent = SW_THEME_COLOR( "Base", "Accent" ); // 선택을 나타내는 상자라 강조색이다(앱 화면 규칙 — 강조색은 선택에)
                pDrawList->AddRectFilled( ImVec2{ minPosition._x, minPosition._y }, ImVec2{ maxPosition._x, maxPosition._y }, EditorColorUtil::toImU32( Color{ accent._r, accent._g, accent._b, kMarqueeFillAlpha } ) );
                pDrawList->AddRect( ImVec2{ minPosition._x, minPosition._y }, ImVec2{ maxPosition._x, maxPosition._y }, EditorColorUtil::toImU32( accent ) );
            }
            return;
        }
        _bMarqueeArmed         = SW_FALSE;
        const bool bWasDragged = pointer.wasClickedWithoutDrag( MouseButton::Left ) == false;
        if ( bWasDragged )
            EditorViewportPickViewModel::selectInRect( input, minPosition, maxPosition, _marqueeMode );
    }

    void EditorViewportClient::Picker::processHover( const EditorViewportPickInput& input, bool bCanvasHovered, bool bGizmoBusy )
    {
        // 호버는 마우스가 씬 뷰 위에만 있고(다른 패널이나 팝업이 마우스를 가지고 있지 않고) 드래그, 비행, 궤도, 기즈모 위가 아닐 때만 처리한다(언리얼과 유니티의 호버 강조).
        const EditorPointerState pointer     = EditorInputGUI::getPointerState();
        const bool               bAnyButton  = pointer.isDown( MouseButton::Left ) || pointer.isDown( MouseButton::Right ) || pointer.isDown( MouseButton::Middle );
        const bool               bNavigating = pointer.hasModifier( ModifierKey::Alt ) || bAnyButton;
        const bool               bBlocked    = bCanvasHovered == false || bNavigating || ImGui::IsAnyItemActive() || bGizmoBusy;
        if ( bBlocked )
        {
            _hoveredObjectID    = 0;
            _hoverMousePosition = float2{ -1.0f, -1.0f };
            return;
        }
        // 마우스가 그대로면 지난 결과를 쓴다. 프레임당 많아야 한 번이고 대개는 0번이다. 카메라를 움직이는 동안은 위에서 막힌다.
        const float2 mouse = pointer._position;
        if ( mouse._x == _hoverMousePosition._x && mouse._y == _hoverMousePosition._y )
            return;
        // 피킹이 비싼 씬은 마우스가 움직이는 동안 0.1초에 한 번만 찾는다. 레이 피킹은 오브젝트 수에 비례하며, 8000개이면 Debug 에서 약 20 ms 가 걸린다.
        // 이때 마우스 위치를 기록하지 않고 반환하므로, 마우스가 멈춘 뒤 다음 기회에 마지막 위치로 다시 찾는다.
        const float64 now = ImGui::GetTime();
        if ( _hoverPickDuration > kSlowHoverPick && Duration::fromSeconds( now - _lastHoverPickTime ) < kSlowHoverPickInterval )
            return;
        _hoverMousePosition              = mouse;
        const MonotonicNanoseconds start = MonotonicClock::now();
        EditorViewportPickHit      hit{};
        _hoveredObjectID = tryGetObjectUnderMouse( input, hit ) ? hit._objectID : 0;
        // 이미 선택한 오브젝트는 호버로 취급하지 않는다. 선택 상자와 기즈모가 이미 있다. 그 위의 기즈모 핸들과 겹치는 판정도 여기서 없어진다.
        if ( _hoveredObjectID != 0 && EditorViewportPickViewModel::isSelected( _hoveredObjectID ) )
            _hoveredObjectID = 0;
        _hoverPickDuration = MonotonicClock::now() - start;
        _lastHoverPickTime = now;
    }

    bool EditorViewportClient::Picker::tryGetObjectUnderMouse( const EditorViewportPickInput& input, EditorViewportPickHit& outHit )
    {
        Ray          pickRay{};
        const bool   bRay  = EditorViewportProjectionUtil::tryMakeMouseRay( input._viewProj.inverse(), input._canvasPosition, input._canvasSize, pickRay );
        const ImVec2 mouse = ImGui::GetMousePos();
        return EditorViewportPickViewModel::tryGetUnderMouse( input, float2{ mouse.x, mouse.y }, bRay ? &pickRay : nullptr, outHit );
    }
} // namespace sw::editor
