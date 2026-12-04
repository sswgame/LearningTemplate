/**
 * @file ViewportWatches.cpp
 * @brief 씬 뷰 · 게임 뷰 패널의 자동화 감시 값입니다 — 카메라, 렌더 타깃 요청, 격자, 시각화, 오버레이 바, 선택 상자, 기즈모, 보기 모드.
 * @details 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorViewSurface.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Panels/Scene/Model/GameViewModel.h"
#include "Editor/Panels/Scene/Model/SceneViewModel.h"
#include "Editor/Panels/Scene/SceneViewPanel.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorGridLevel.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportOverlayLayout.h"
#include "Editor/Viewport/Model/EditorViewportOverlaysViewModel.h"
#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

#include "Engine/Graphics/View/RenderViewMode.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 씬 뷰 클라이언트를 반환합니다. 씬 뷰 패널이 없으면 nullptr 입니다. */
        const EditorViewportClient* findSceneViewClient()
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            const SceneViewPanel*               pPanel  = pPanels != nullptr ? pPanels->findPanel<SceneViewPanel>() : nullptr;
            return pPanel != nullptr ? &pPanel->getViewportClient() : nullptr;
        }

        /** @brief 뷰포트 격자가 이번 프레임이나 지난 프레임에 그려졌는지 확인합니다. 그려지지 않았으면 격자 감시 값은 값을 내지 않습니다. 격자를 끈 뷰나 다른 탭이 해당합니다. */
        [[nodiscard]] const EditorGridStats* findRecentGridStats()
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return nullptr;
            const EditorGridStats& stats = pClient->getGridStats();
            return stats._frame.has_value() && ImGui::GetFrameCount() - *stats._frame <= 1 ? &stats : nullptr;
        }

        /** @brief 물리 셰이프 시각화가 지난 프레임에 그린 선분 수입니다. 씬 뷰 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetPhysicsShapeSegments( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = static_cast<float64>( pClient->getVisualizerStats()._shape._physicsSegmentCount );
            return true;
        }

        /** @brief 씬 뷰 애셋 배치의 기록입니다. 씬 뷰 패널이 없으면 nullptr 입니다. */
        [[nodiscard]] const EditorPlacementStats* findPlacementStats()
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            return pClient != nullptr ? &pClient->getPlacementStats() : nullptr;
        }

        /** @brief 배치 고스트가 이번 · 지난 프레임에 그려졌으면 1 입니다(끄는 애셋이 캔버스 위에 있다). */
        [[nodiscard]] bool tryGetPlacementGhostShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue = pStats->_ghostFrame.has_value() && ImGui::GetFrameCount() - *pStats->_ghostFrame <= 1 ? 1.0 : 0.0;
            return true;
        }

        /** @brief 마지막 고스트 · 놓기가 찾은 표면입니다(`EditorPlacementSurface` 이름). */
        [[nodiscard]] bool tryGetPlacementSurface( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue.setEnum( pStats->_surface );
            return true;
        }

        [[nodiscard]] bool tryGetPlacedCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_placedCount );
            return true;
        }

        [[nodiscard]] bool tryGetPlacementRefusedCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_refusedCount );
            return true;
        }

        [[nodiscard]] bool tryGetPlacementOpenedCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_openedCount );
            return true;
        }

        [[nodiscard]] bool tryGetPlacementY( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr || pStats->_placedCount == 0 )
                return false;
            outValue = static_cast<float64>( pStats->_lastPosition._y );
            return true;
        }

        /** @brief 끄는 동안 고른 놓기 전 회전(도)입니다. 끌기가 끝나면 0 입니다. */
        [[nodiscard]] bool tryGetPlacementYaw( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( MathUtil::round( MathUtil::toDegree( pStats->_yaw ) ) );
            return true;
        }

        /** @brief 메인 씬에서 고른 첫 오브젝트의 로컬 요 회전(도)입니다 — 놓기 전 회전이 실제 오브젝트에 들어갔는지 본다. 고른 것이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetSelectedYaw( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 rotation{};
            if ( readSelectedObjectLocalRotation( rotation ) == false )
                return false;
            outValue = static_cast<float64>( MathUtil::round( MathUtil::toDegree( rotation._y ) ) );
            return true;
        }

        /** @brief 내비메시 시각화가 지난 프레임에 그린 선분 수입니다. 씬 뷰 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetNavMeshSegments( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = static_cast<float64>( pClient->getVisualizerStats()._shape._navMeshSegmentCount );
            return true;
        }

        [[nodiscard]] bool tryGetGridStep( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorGridStats* pStats = findRecentGridStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_step );
            return true;
        }

        [[nodiscard]] bool tryGetGridMajorLines( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorGridStats* pStats = findRecentGridStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_majorLineCount );
            return true;
        }

        [[nodiscard]] bool tryGetGridMisplacedMajorLines( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorGridStats* pStats = findRecentGridStats();
            if ( pStats == nullptr )
                return false;
            outValue = static_cast<float64>( pStats->_misplacedMajorCount );
            return true;
        }

        /** @brief 씬 뷰 카메라가 오빗 중심에서 떨어진 거리(m)입니다. 휠 돌리가 줄인다. */
        [[nodiscard]] bool tryGetSceneViewOrbitDistance( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = pClient->getCameraOrbitDistance();
            return true;
        }

        [[nodiscard]] bool tryGetSceneViewCameraX( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( SceneViewModel::findCameraPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._x );
            return true;
        }

        [[nodiscard]] bool tryGetSceneViewCameraY( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( SceneViewModel::findCameraPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._y );
            return true;
        }

        [[nodiscard]] bool tryGetGameViewCameraX( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( GameViewModel::findCameraPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._x );
            return true;
        }

        [[nodiscard]] bool tryGetGameViewCameraY( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( GameViewModel::findCameraPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._y );
            return true;
        }

        /** @brief 이번 UI 프레임에 셸이 호스트에 그 뷰의 렌더 타깃을 알렸는지 확인합니다. `ImGuiEditor::getSceneViewport` 와 `getGameViewport` 가 쓰는 판정과 같습니다. */
        [[nodiscard]] bool tryGetViewRequested( EditorViewKind kind, float64& outValue )
        {
            if ( getWatchPanelManager( __func__ ) == nullptr )
                return false;
            outValue = EditorViewSurface::isViewRequested( kind ) ? 1.0 : 0.0;
            return true;
        }

        [[nodiscard]] bool tryGetSceneViewRequested( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetViewRequested( EditorViewKind::Scene, outValue );
        }

        [[nodiscard]] bool tryGetGameViewRequested( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetViewRequested( EditorViewKind::Game, outValue );
        }

        /** @brief 이번 UI 프레임에 Scene 패널이 씬 뷰를 그렸는지 확인합니다. 앞 탭으로 보이는 경우입니다. 두 뷰가 모두 가려져도 `Editor.SceneViewRequested` 는 1 입니다. */
        [[nodiscard]] bool tryGetSceneViewDrawn( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            if ( getWatchPanelManager( __func__ ) == nullptr )
                return false;
            outValue = EditorViewSurface::wasViewDrawn( EditorViewKind::Scene ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief 씬 뷰가 `-gv_editorWatchVisualizer` 의 시각화를 켜 두었으면 1 입니다. 패널이나 그 id 의 시각화가 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetVisualizerOn( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            if ( pPanels == nullptr )
                return false;
            const SceneViewPanel*               pPanel        = pPanels->findPanel<SceneViewPanel>();
            const EditorVisualizerRegistration* pRegistration = EditorExtensionRegistry<EditorVisualizerRegistration>::find( gv_editorWatchVisualizer.get() );
            if ( pPanel == nullptr || pRegistration == nullptr )
                return false;
            outValue = pPanel->getViewportClient().getOverlayBars()._visualizerToggles.isOn( *pRegistration ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchObject` 이름의 오브젝트에 씬 뷰가 지난 그리기에서 넘긴 빌보드 글리프의 코드 포인트입니다. 쓰레기 문자열이면 0 입니다. */
        [[nodiscard]] bool tryGetBillboardIcon( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const uint64                objectID = findWatchedObjectID();
            const EditorViewportClient* pClient  = findSceneViewClient();
            if ( objectID == 0 || pClient == nullptr )
                return false;
            outValue = static_cast<float64>( pClient->findDrawnBillboardGlyph( objectID ) );
            return true;
        }

        /** @brief 씬 뷰가 직교 보기면 1 입니다. */
        [[nodiscard]] bool tryGetSceneViewOrthographic( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = pClient->isOrthographicView() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 씬 뷰 기즈모의 크기 스냅 간격입니다. 스냅이 꺼져 있으면 0 입니다. */
        [[nodiscard]] bool tryGetScaleSnapStep( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            const EditorViewportOverlayBars& overlayBars = pClient->getOverlayBars();
            outValue                                     = overlayBars._bScaleSnap ? static_cast<float64>( overlayBars._scaleSnapValue ) : 0.0;
            return true;
        }

        /** @brief 씬 뷰를 최대화했으면 1 입니다. */
        [[nodiscard]] bool tryGetSceneViewMaximized( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = pClient->isMaximized() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 씬 뷰 HUD 박스가 지난 프레임에 그린 섹션 수입니다. 박스를 껐으면 0 입니다. */
        [[nodiscard]] bool tryGetSceneViewHUDSections( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            outValue = pClient->getOverlayBars()._bShowHUD ? static_cast<float64>( pClient->getHUDView().getDrawnSectionCount() ) : 0.0;
            return true;
        }

        /** @brief 씬 뷰의 호버 오브젝트를 구분합니다. `-gv_editorWatchObject` 오브젝트이면 1, 없으면 0, 다른 오브젝트이면 -1 입니다. */
        [[nodiscard]] bool tryGetHoveredObject( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const uint64 hoveredID = SelectionBoundsVisualizer::getHoveredObjectID();
            if ( hoveredID == 0 )
                outValue.setEnum( AutomationObjectMatch::None );
            else
                outValue.setEnum( findWatchedObjectID() == hoveredID ? AutomationObjectMatch::Same : AutomationObjectMatch::Other );
            return true;
        }

        /** @brief 선택 상자 시각화가 지난 프레임에 그린 상자 수입니다. */
        [[nodiscard]] bool tryGetSelectionOutlineBoxes( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( SelectionBoundsVisualizer::getDrawnBoxCount() );
            return true;
        }

        /**
         * @brief `-gv_editorWatchOverlay` 바의 배치(`SceneViewOverlayLayoutSubsystem` 의 사본)와 이번 실행 위치(씬 뷰 런타임, 씬 뷰가 없으면 nullptr)를 읽습니다. 그 바가 없으면 false 입니다.
         * @details 배치는 씬 뷰 창이 그려지지 않아도(가려진 탭 · 닫힘) 읽힌다 — 명령이 서브시스템을 바로 고친다.
         */
        [[nodiscard]] bool findWatchedOverlay( EditorOverlayBarState& outState, const EditorOverlayBarRuntime*& pOutRuntime )
        {
            if ( EditorViewportOverlaysViewModel::findBar( gv_editorWatchOverlay.get(), outState ) == false )
                return false;
            const EditorViewportClient* pClient = findSceneViewClient();
            pOutRuntime                         = pClient != nullptr ? pClient->getOverlays().findRuntime( gv_editorWatchOverlay.get() ) : nullptr;
            return true;
        }

        /** @brief 바가 붙은 쪽입니다. 0 은 떠 있음, 1 은 위, 2 는 아래, 3 은 왼쪽, 4 는 오른쪽입니다. */
        [[nodiscard]] bool tryGetOverlayDock( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            EditorOverlayBarState          state{};
            const EditorOverlayBarRuntime* pRuntime = nullptr;
            if ( findWatchedOverlay( state, pRuntime ) == false )
                return false;
            outValue.setEnum( state._dock );
            return true;
        }

        /** @brief 바의 왼쪽 위 X 입니다. 뷰포트 왼쪽 기준 픽셀이며 지난 프레임 값입니다. */
        [[nodiscard]] bool tryGetOverlayX( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState          state{};
            const EditorOverlayBarRuntime* pRuntime = nullptr;
            if ( findWatchedOverlay( state, pRuntime ) == false || pRuntime == nullptr )
                return false;
            outValue = static_cast<float64>( pRuntime->_lastPosition._x );
            return true;
        }

        /** @brief 바의 왼쪽 위 Y 입니다. 뷰포트 위쪽 기준 픽셀이며 지난 프레임 값입니다. */
        [[nodiscard]] bool tryGetOverlayY( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState          state{};
            const EditorOverlayBarRuntime* pRuntime = nullptr;
            if ( findWatchedOverlay( state, pRuntime ) == false || pRuntime == nullptr )
                return false;
            outValue = static_cast<float64>( pRuntime->_lastPosition._y );
            return true;
        }

        /** @brief 바가 항목을 세로로 쌓으면(왼쪽 · 오른쪽에 붙음) 1 입니다. 그린 크기가 아니라 배치 상태를 읽는다 — 항목이 적은 바는 세로로 쌓아도 폭이 높이보다 크다. */
        [[nodiscard]] bool tryGetOverlayVertical( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState          state{};
            const EditorOverlayBarRuntime* pRuntime = nullptr;
            if ( findWatchedOverlay( state, pRuntime ) == false || pRuntime == nullptr )
                return false;
            outValue = EditorViewportOverlayLayout::isVertical( state ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief 바가 보이면 1, 숨겨져 있으면 0 이고, 접혀 있으면 10 을 더합니다. 씬 뷰 창이 그려지지 않아도 값이 있다. */
        [[nodiscard]] bool tryGetOverlayFlags( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState          state{};
            const EditorOverlayBarRuntime* pRuntime = nullptr;
            if ( findWatchedOverlay( state, pRuntime ) == false )
                return false;
            outValue = ( state._bVisible ? 1.0 : 0.0 ) + ( state._bCollapsed ? 10.0 : 0.0 );
            return true;
        }

        /** @brief 기즈모 조작 모드입니다. 0 은 이동, 1 은 회전, 2 는 크기입니다. */
        [[nodiscard]] bool tryGetGizmoOperation( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            if ( getWatchPanelManager( __func__ ) == nullptr )
                return false;
            outValue.setEnum( SceneViewModel::getGizmoOperation() );
            return true;
        }

        /** @brief 씬 뷰(툴바)나 주 출력(게임 뷰)의 보기 모드(`RenderViewMode` 이름)를 읽습니다. 렌더러가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetViewMode( bool bSceneView, AutomationWatchValue& outValue )
        {
            RenderViewMode mode   = RenderViewMode::Lit;
            const bool     bFound = bSceneView ? SceneViewModel::findViewMode( mode ) : GameViewModel::findViewMode( mode );
            if ( bFound == false )
                return false;
            outValue.setEnum( mode );
            return true;
        }

        [[nodiscard]] bool tryGetSceneViewMode( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return tryGetViewMode( true, outValue );
        }

        [[nodiscard]] bool tryGetGameViewMode( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return tryGetViewMode( false, outValue );
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorGridStep, "Editor.GridStep", "Fine line spacing of the viewport grid in meters (1, 10 or 100)",
                         &tryGetGridStep, Simulation );
    SW_AUTOMATION_WATCH( editorGridMajorLines, "Editor.GridMajorLines", "Major lines the viewport grid drew in the last frame",
                         &tryGetGridMajorLines, Render );
    SW_AUTOMATION_WATCH( editorGridMisplacedMajorLines, "Editor.GridMisplacedMajorLines",
                         "Major grid lines drawn off a world multiple of 5 x spacing (0 unless major lines slide with the camera)",
                         &tryGetGridMisplacedMajorLines, Render );
    SW_AUTOMATION_WATCH( editorPhysicsShapeSegments, "Editor.PhysicsShapeSegments", "Line segments the physics_shapes visualizer drew in the last frame",
                         &tryGetPhysicsShapeSegments, Render );
    SW_AUTOMATION_WATCH( editorNavMeshSegments, "Editor.NavMeshSegments", "Line segments the navmesh visualizer drew in the last frame",
                         &tryGetNavMeshSegments, Render );
    SW_AUTOMATION_WATCH( editorSceneViewCameraX, "Editor.SceneViewCameraX", "Scene view (editor) camera world X", &tryGetSceneViewCameraX, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewCameraY, "Editor.SceneViewCameraY", "Scene view (editor) camera world Y", &tryGetSceneViewCameraY, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewOrbitDistance, "Editor.SceneViewOrbitDistance",
                         "Distance in meters from the scene view camera to its orbit center (wheel dolly shrinks it)", &tryGetSceneViewOrbitDistance, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewCameraX, "Editor.GameViewCameraX", "Game view camera (the active scene's game camera) world X",
                         &tryGetGameViewCameraX, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewCameraY, "Editor.GameViewCameraY", "Game view camera (the active scene's game camera) world Y",
                         &tryGetGameViewCameraY, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewRequested, "Editor.SceneViewRequested", "1 when the editor asked the host to render the scene view this frame",
                         &tryGetSceneViewRequested, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewRequested, "Editor.GameViewRequested", "1 when the editor asked the host to render the game view this frame (0 while its panel is hidden)",
                         &tryGetGameViewRequested, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewDrawn, "Editor.SceneViewDrawn", "1 when the Scene panel drew the scene view this UI frame (its tab is in front)",
                         &tryGetSceneViewDrawn, Render );
    SW_AUTOMATION_WATCH( editorVisualizerOn, "Editor.VisualizerOn", "1 when the scene view shows the visualizer named by gv_editorWatchVisualizer",
                         &tryGetVisualizerOn, Simulation );
    SW_AUTOMATION_WATCH( editorBillboardIcon, "Editor.BillboardIcon",
                         "Icon code point the scene view billboard of the object named by gv_editorWatchObject drew last frame (0 when not drawn or not one glyph)",
                         &tryGetBillboardIcon, Render );
    SW_AUTOMATION_WATCH( editorSceneViewOrthographic, "Editor.SceneViewOrthographic", "1 when the scene view uses an orthographic axis view",
                         &tryGetSceneViewOrthographic, Simulation );
    SW_AUTOMATION_WATCH( editorScaleSnapStep, "Editor.ScaleSnapStep", "Scene view gizmo scale snap step (0 while scale snap is off)", &tryGetScaleSnapStep, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewMaximized, "Editor.SceneViewMaximized", "1 while the scene view is maximized (Shift+Space)",
                         &tryGetSceneViewMaximized, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewHUDSections, "Editor.SceneViewHUDSections", "Debug HUD sections the scene view HUD box drew (0 when the box is off)",
                         &tryGetSceneViewHUDSections, Simulation );
    SW_AUTOMATION_WATCH( editorHoveredObject, "Editor.HoveredObject",
                         "AutomationObjectMatch name of the scene view hover against the object named by gv_editorWatchObject (None when nothing is hovered)",
                         &tryGetHoveredObject, Render );
    SW_AUTOMATION_WATCH( editorSelectionOutlineBoxes, "Editor.SelectionOutlineBoxes", "Selection boxes the scene view drew in the last frame",
                         &tryGetSelectionOutlineBoxes, Render );
    SW_AUTOMATION_WATCH( editorOverlayDock, "Editor.OverlayDock", "EditorOverlayDock name of the docked side of the scene view overlay bar gv_editorWatchOverlay",
                         &tryGetOverlayDock, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayX, "Editor.OverlayX", "Left of the overlay bar gv_editorWatchOverlay, pixels from the scene view's left", &tryGetOverlayX, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayY, "Editor.OverlayY", "Top of the overlay bar gv_editorWatchOverlay, pixels from the scene view's top", &tryGetOverlayY, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayVertical, "Editor.OverlayVertical", "1 when the overlay bar gv_editorWatchOverlay stacks its items vertically (docked left or right)",
                         &tryGetOverlayVertical, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayFlags, "Editor.OverlayFlags", "Overlay bar gv_editorWatchOverlay: 1 when visible, plus 10 when collapsed",
                         &tryGetOverlayFlags, Simulation );
    SW_AUTOMATION_WATCH( editorGizmoOperation, "Editor.GizmoOperation", "GizmoOperation name of the scene view gizmo", &tryGetGizmoOperation, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewMode, "Editor.SceneViewMode", "RenderViewMode name of the scene view",
                         &tryGetSceneViewMode, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewMode, "Editor.GameViewMode", "RenderViewMode name of the main output (game view) - stays Lit while the scene view changes",
                         &tryGetGameViewMode, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementGhostShown, "Editor.PlacementGhostShown", "1 while an asset dragged over the scene view draws its placement ghost",
                         &tryGetPlacementGhostShown, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementSurface, "Editor.PlacementSurface",
                         "EditorPlacementSurface name of the surface the last placement ghost or drop found (None: nothing is placed)", &tryGetPlacementSurface, Simulation );
    SW_AUTOMATION_WATCH( editorPlacedCount, "Editor.PlacedCount", "Assets the scene view placed on a surface this session", &tryGetPlacedCount, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementRefusedCount, "Editor.PlacementRefusedCount", "Asset drops the scene view refused because no surface was under the cursor",
                         &tryGetPlacementRefusedCount, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementOpenedCount, "Editor.PlacementOpenedCount", "Asset drops on the scene view that opened the asset because its type cannot be placed",
                         &tryGetPlacementOpenedCount, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementY, "Editor.PlacementY", "Height (m) of the last asset the scene view placed (no value before the first)", &tryGetPlacementY, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementYaw, "Editor.PlacementYaw", "Rotation (degrees) the rotate keys gave the asset being dragged over the scene view (0 after the drag ends)", &tryGetPlacementYaw, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedYaw, "Editor.SelectedYaw", "Local yaw (degrees) of the first object selected in the main scene", &tryGetSelectedYaw, Simulation );
} // namespace sw::editor
