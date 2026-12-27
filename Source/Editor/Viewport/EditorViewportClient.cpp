#include "pch.h"

#include "Editor/Viewport/EditorViewportClient.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Config/EditorPreferences.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widgets/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportClientViewModel.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportClientInternal
        {
            static constexpr float32 kWheelDeadZone   = 0.01f;
            static constexpr float32 kTopViewPitch    = 89.9f; ///< 바로 위(90°)는 위 방향이 무너진다
            static constexpr float32 kSideViewYaw     = 90.0f;
            static constexpr int32   kGizmoMatrixSize = 16; ///< ImGuizmo 가 받는 4×4 행렬의 실수 수

            /** @brief 오른쪽 단추를 누른 동안 켜는 비행 레이어입니다(`editor.input.xml`). */
            static constexpr string_view kFlyLayer = "Editor.Viewport.Fly";

            /** @brief 마주 보는 두 비행 키의 축 값입니다(@p positive 만 누르면 1, @p negative 만 누르면 -1, 둘 다거나 둘 다 아니면 0). */
            static float32 readFlyAxis( EditorInputAction positive, EditorInputAction negative )
            {
                const float32 positiveValue = EditorInputGUI::isActionDown( positive ) ? 1.0f : 0.0f;
                const float32 negativeValue = EditorInputGUI::isActionDown( negative ) ? 1.0f : 0.0f;
                return positiveValue - negativeValue;
            }
        };
    } // namespace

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
        const EditorViewportPreferences& preferences = getInEditorScope<EditorPreferencesFile>().get<EditorViewportPreferences>();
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
        _overlayBars._cameraSpeed = getInEditorScope<EditorPreferencesFile>().get<EditorViewportPreferences>()._cameraSpeed;
    }

    void EditorViewportClient::update( float32 deltaTime, bool bWindowFocused, bool bWindowHovered )
    {
        const EditorPointerState pointer = EditorInputGUI::getPointerState();
        // 비행(오른쪽 단추를 누른 채 WASD)은 모드 레이어다 — 누른 동안만 켜서 같은 W 가 기즈모 모드(패널 레이어)와 겹치지 않는다(우선순위가 높고 아래를 막는다).
        const bool bAlt    = pointer.hasModifier( ModifierKey::Alt );
        const bool bFlying = ( bWindowHovered || bWindowFocused ) && bAlt == false && pointer.isDown( EditorMouseButton::Right );
        EditorInputGUI::setModeLayerEnabled( EditorViewportClientInternal::kFlyLayer, bFlying );
        if ( bWindowHovered || bWindowFocused )
        {
            _camera.applyBookmarkRequest( _overlayBars._requestedBookmarkSlot );

            // 키는 `Editor.Panel.scene_view` 레이어의 액션이다(씬 뷰가 포커스이고 글을 치는 중이 아닐 때만 발화한다).
            // 1 ~ 9 는 북마크로 가고 Ctrl+1 ~ 9 는 지금 시점을 저장한다(viewport.bookmarkN · viewport.setBookmarkN).
            // 수정 키는 정확히 맞아야 발화하므로 Shift · Alt 를 누른 숫자는 어느 쪽도 아니다.
            for ( uint32 slot = 0; slot < editorinput::kViewportBookmarkCount; ++slot )
            {
                if ( EditorInputGUI::wasActionTriggered( editorinput::getViewportSetBookmarkAction( slot ) ) )
                    _camera.saveBookmark( slot );
                else if ( EditorInputGUI::wasActionTriggered( editorinput::getViewportBookmarkAction( slot ) ) )
                    _camera.goToBookmark( slot );
            }
            if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportFrameSelected ) )
                _camera.frameSelected();
            if ( bFlying == false )
                processShortcutKeys();

            // 휠은 직교 보기에서 확대 · 축소, 원근 보기에서 궤도 거리 줌(dolly)이다. 가운데 단추 끌기는 팬이다(언리얼 · 유니티 · Godot).
            const bool bWheel = bWindowHovered && MathUtil::abs( pointer._wheel ) > EditorViewportClientInternal::kWheelDeadZone;
            if ( bAlt )
            {
                _camera.processOrbitInput( pointer );
            }
            else if ( bFlying )
            {
                // 이동 키(WASD + QE)는 비행 레이어(`Editor.Viewport.Fly`, 오른쪽 단추를 누른 동안 켜진다)의 액션이다.
                const float3 flyAxes{ EditorViewportClientInternal::readFlyAxis( EditorInputAction::ViewportFlyRight, EditorInputAction::ViewportFlyLeft ),
                                      EditorViewportClientInternal::readFlyAxis( EditorInputAction::ViewportFlyUp, EditorInputAction::ViewportFlyDown ),
                                      EditorViewportClientInternal::readFlyAxis( EditorInputAction::ViewportFlyForward, EditorInputAction::ViewportFlyBack ) };
                _camera.processFlyInput( pointer, flyAxes, deltaTime, _overlayBars._cameraSpeed );
            }
            else
            {
                if ( pointer.isDown( EditorMouseButton::Middle ) && bWindowHovered )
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
        {
            const int32 next = ( static_cast<int32>( EditorViewportClientViewModel::getGizmoOperation() ) + 1 ) % static_cast<int32>( GizmoOperation::Count );
            EditorViewportClientViewModel::setGizmoOperation( static_cast<GizmoOperation>( next ) );
        }
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportToggleMaximize ) )
            toggleMaximize();
        // 직교 보기(Blender, Godot 키패드). 7 은 위, 1 은 앞, 3 은 오른쪽이고, 5 는 직교와 원근을 전환한다.
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewTop ) )
            _camera.setOrthographicView( EditorViewportClientInternal::kTopViewPitch, 0.0f );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewFront ) )
            _camera.setOrthographicView( 0.0f, 0.0f );
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::ViewportViewRight ) )
            _camera.setOrthographicView( 0.0f, -EditorViewportClientInternal::kSideViewYaw );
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
        EditorAutomationTags::record( "sceneView.canvas" ); // 시나리오가 씬 뷰 가운데를 누른다. 뷰포트 피킹과 카메라 비행에 쓴다
        // 캔버스(이미지)의 호버와 클릭은 지금 읽는다. 뒤에서 시각화가 레이블 위치에 항목을 추가하면(빌보드) "마지막 항목" 이 바뀐다.
        const bool bCanvasHovered = ImGui::IsItemHovered();
        const bool bCanvasClicked = EditorInputGUI::wasItemClicked();
        // 씬 뷰(메인 월드)가 포커스면 인스펙터 · 전역 명령이 다시 메인 선택을 겨눈다 — 미리보기 창이 걸어 둔 것을 푼다(`editor::EditorFocusUtil::getFocusedSelection`).
        if ( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) )
            EditorViewportClientViewModel::focusMainSelection();

        const float2        canvasPosition{ imagePosition.x, imagePosition.y };
        const float32       aspect = canvasSize._x / ( canvasSize._y > 0.0f ? canvasSize._y : 1.0f );
        EditorViewportFrame frame{};
        if ( EditorViewportClientViewModel::gatherFrame( aspect, frame ) )
        {
            const float4x4& viewProj = frame._viewProj;

            float32 arrView[EditorViewportClientInternal::kGizmoMatrixSize];
            float32 arrProj[EditorViewportClientInternal::kGizmoMatrixSize];
            EditorViewportProjection::storeGizmoMatrix( arrView, frame._view );
            EditorViewportProjection::storeGizmoMatrix( arrProj, frame._projection );

            // 격자, 시각화, 자, 통계, 방향 큐브는 창의 그리기 목록에 그린다. 캔버스로 자르지 않으면 화면 밖으로 뻗은 선(카메라 절두체 등)이
            // 탭과 툴바 위까지 그려진다. 기즈모는 ImGuizmo 가 같은 사각형(SetRect)으로 자른다.
            ImDrawList*  pCanvasDrawList = ImGui::GetWindowDrawList();
            const ImVec2 canvasMax{ imagePosition.x + canvasSize._x, imagePosition.y + canvasSize._y };
            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            if ( _overlayBars._bShowGrid )
                _canvasOverlay.drawAdaptiveGrid( ImGui::GetWindowDrawList(), canvasPosition, canvasSize, arrView, arrProj, _camera.getPosition(), _overlayBars._viewDimension );

            // 시각화는 씬 전체를 복사하지 않고 매니저의 레지스트리(카메라 · 물리)를 읽는다 — 씬 쪽 입력은 Model 이 채운다.
            EditorViewportToolSubsystem& tools = getInEditorScope<EditorViewportToolSubsystem>();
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
            EditorViewportVisualizer::drawAll( visualizerArgs, _overlayBars._visualizerToggles, _visualizerDrawList, _listScreenBillboard );

            _canvasOverlay.processRulerTool( ImGui::GetWindowDrawList(), canvasPosition, canvasSize, arrView, arrProj, _overlayBars._bShowRuler, _overlayBars._viewDimension );
            pCanvasDrawList->PopClipRect();

            // 피킹과 호버는 기즈모보다 먼저 본다. ImGuizmo::IsOver · IsUsing 은 지난 프레임에 그린 기즈모의 상태다.
            // 방향 큐브는 그리기 목록이라 ImGui 항목이 아니다 — 손잡이 위의 누름은 클릭 선택보다 먼저 받아 선택을 비우지 않는다(배치는 지난 프레임의 HUD 높이 아래다).
            const float2                                      mousePosition{ ImGui::GetMousePos().x, ImGui::GetMousePos().y };
            const EditorViewportGuides::OrientationCubeLayout cubeLayout = EditorViewportGuides::computeOrientationCube( canvasPosition, canvasSize, _orientationCubeTopInset, _camera.getRotation() );
            const optional<uint32>                            cubeHandle = _overlayBars._bShowOrientationCube && bCanvasHovered ? cubeLayout.findHandleAt( mousePosition ) : nullopt;
            const bool                                        bCubePress = cubeHandle.has_value() && EditorInputGUI::getPointerState().wasPressed( EditorMouseButton::Left );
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
            tools.getSelectionBounds()._hoveredObjectID = _picker.getHoveredObjectID();
            processContextMenu( pickInput, bCanvasHovered );

            {
                EditorViewportClientViewModel::flushSceneTransforms();
                // 모양 손잡이나 확장 도구(EditorViewportMouseCapture) 위에서는 기즈모가 마우스를 양보한다 — 손잡이는 기즈모 축 위에 놓인다.
                const bool bGizmoYields = tools.getMouseCapture().isCaptured();
                if ( bGizmoYields == false )
                {
                    // 모으기(Model) → 기즈모(View, 스냅샷만 읽고 명령을 낸다) → 적용 · 되돌리기(Model). 메인 뷰포트는 메인 선택이다.
                    EditorViewportClientViewModel::gatherGizmo( _gizmoState );
                    _gizmo.draw( _gizmoState, arrView, arrProj, canvasPosition, canvasSize, _overlayBars, "sceneView.gizmoCenter" );
                    EditorViewportClientViewModel::applyGizmo( _gizmoViewModel, _gizmo.getCommands() );
                }
            }

            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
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
            pCanvasDrawList->PopClipRect();

            // 배치 고스트도 캔버스 안에만 그린다
            pCanvasDrawList->PushClipRect( imagePosition, canvasMax, true );
            _assetPlacement.process( pCanvasDrawList, canvasPosition, canvasSize, viewProj, _overlayBars );
            pCanvasDrawList->PopClipRect();
        }
    }

    void EditorViewportClient::processContextMenu( const EditorViewportPickInput& pickInput, bool bCanvasHovered )
    {
        // 오른쪽 단추를 끌기 문턱 안에서 떼고 그 누름 동안 날지 않았으면 메뉴다(R1). 끌었거나 WASD 로 날았으면 비행이었다 — 비행과 메뉴는 이 캔버스가 가른다.
        // 오브젝트 위면 오브젝트 메뉴(계층 창과 같은 명령, R4), 빈 곳이면 뷰포트 메뉴(여기 만들기 · 붙여 넣기. 확장이 없어도 열린다).
        const EditorPointerState pointer  = EditorInputGUI::getPointerState();
        const bool               bClicked = pointer.wasClickedWithoutDrag( EditorMouseButton::Right ) && _camera.hasFlownDuringRightDrag() == false;
        const bool               bOpen    = bCanvasHovered && bClicked && pointer.hasModifier( ModifierKey::Alt ) == false;
        if ( bOpen )
        {
            EditorViewportPickHit hit{};
            _contextMenuObjectID = EditorViewportPicker::findObjectUnderMouse( pickInput, hit ) ? hit._objectID : 0;

            Ray mouseRay{}; // 애셋 드롭과 같은 바닥: 2D 는 Z = 0, 3D 는 Y = 0
            _bContextMenuHasWorldPosition = EditorViewportProjectionUtil::makeMouseRay( pickInput._viewProj.inverse(), pickInput._canvasPosition, pickInput._canvasSize, mouseRay ) &&
                                            EditorViewportRayPick::rayHitsGround( mouseRay, _overlayBars._viewDimension, _contextMenuWorldPosition );
        }

        EditorContextMenuSubject subject{};
        subject._pPopupID           = _contextMenuObjectID != 0 ? "##ViewportObjectMenu" : "##ViewportContextMenu";
        subject._kind               = _contextMenuObjectID != 0 ? EditorCommandTargetKind::GameObject : EditorCommandTargetKind::Viewport;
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
} // namespace sw::editor
