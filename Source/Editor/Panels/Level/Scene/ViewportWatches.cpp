/**
 * @file ViewportWatches.cpp
 * @brief 씬 뷰 · 게임 뷰 패널의 자동화 감시 값입니다 — 카메라, 렌더 타깃 요청, 격자, 시각화, 오버레이 바, 선택 상자, 기즈모, 보기 모드.
 * @details 감시 값 레지스트리(`Dev/Tools/Automation/Interface/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchUtil.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/View/EditorViewRect.h"
#include "Editor/Panels/Level/Scene/Model/GameViewModel.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewModel.h"
#include "Editor/Panels/Level/Scene/SceneViewPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"
#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorGridLevel.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportOverlayLayout.h"
#include "Editor/Viewport/Model/EditorViewportOverlaysViewModel.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

#include "Engine/Rendering/Graphics/View/RenderViewMode.h"

namespace sw::editor
{
    namespace
    {
        constexpr float64 kCollapsedWatchValue = 10.0; ///< 감시 값의 십의 자리 — 접힘(일의 자리는 보임)

        /** @brief 씬 뷰 클라이언트를 반환합니다. 씬 뷰 패널이 없으면 nullptr 입니다. */
        const EditorViewportClient* findSceneViewClient()
        {
            const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
            const SceneViewPanel* const                 pPanel  = pPanels != nullptr ? pPanels->findPanel<SceneViewPanel>() : nullptr;
            return pPanel != nullptr ? &pPanel->getViewportClient() : nullptr;
        }

        /** @brief 뷰포트 격자가 이번 프레임이나 지난 프레임에 그려졌는지 확인합니다. 그려지지 않았으면 격자 감시 값은 값을 내지 않습니다. 격자를 끈 뷰나 다른 탭이 해당합니다. */
        [[nodiscard]] const EditorGridStats* findRecentGridStats()
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return nullptr;
            const EditorGridStats& stats = pClient->getGridStats();
            return EditorWidgets::isCurrentOrPreviousFrame( stats._frame ) ? &stats : nullptr;
        }

        /** @brief 씬 뷰 클라이언트의 인자 없는 const 게터 @p TGetter 값입니다. 씬 뷰 패널이 없으면 값을 내지 않습니다. */
        template <auto TGetter>
        [[nodiscard]] bool tryGetSceneView( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            EditorPanelWatch::write( ( pClient->*TGetter )(), outValue );
            return true;
        }

        /** @brief 시각화가 지난 프레임에 그린 선 · 글자 가운데 칸 @p TSlot 의 수입니다. 씬 뷰 패널이 없으면 값을 내지 않습니다. */
        template <EditorVisualizerStatSlot TSlot>
        [[nodiscard]] bool tryGetShapeVisualizer( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorViewportClient* pClient = findSceneViewClient();
            if ( pClient == nullptr )
                return false;
            EditorPanelWatch::write( pClient->getVisualizerStats()._arrDrawnCount[TSlot], outValue );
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
            outValue = EditorWidgets::isCurrentOrPreviousFrame( pStats->_ghostFrame ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief 애셋 배치 기록의 칸 @p TField 입니다(열거는 이름). 씬 뷰 패널이 없으면 값을 내지 않습니다. */
        template <auto TField>
        [[nodiscard]] bool tryGetPlacementStat( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorPlacementStats* pStats = findPlacementStats();
            if ( pStats == nullptr )
                return false;
            EditorPanelWatch::write( pStats->*TField, outValue );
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
            if ( EditorWatchUtil::tryGetSelectedObjectLocalRotation( rotation ) == false )
                return false;
            outValue = static_cast<float64>( MathUtil::round( MathUtil::toDegree( rotation._y ) ) );
            return true;
        }

        /** @brief 격자가 이번 · 지난 프레임에 그린 결과의 칸 @p TField 입니다. 그리지 않았으면 값을 내지 않습니다(`findRecentGridStats`). */
        template <auto TField>
        [[nodiscard]] bool tryGetRecentGrid( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorGridStats* pStats = findRecentGridStats();
            if ( pStats == nullptr )
                return false;
            EditorPanelWatch::write( pStats->*TField, outValue );
            return true;
        }

        /** @brief 뷰 모델의 카메라 위치 읽기 @p TFind(`bool( float3& )`)가 낸 위치의 축 @p TAxis 입니다. */
        template <auto TFind, auto TAxis>
        [[nodiscard]] bool tryGetCameraAxis( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            float3 position{};
            if ( TFind( position ) == false )
                return false;
            EditorPanelWatch::write( position.*TAxis, outValue );
            return true;
        }

        /** @brief 이번 UI 프레임에 셸이 호스트에 그 뷰의 렌더 타깃을 알렸는지 확인합니다. `ImGuiEditor::getSceneViewport` 와 `getGameViewport` 가 쓰는 판정과 같습니다. */
        template <EditorViewType TViewType>
        [[nodiscard]] bool tryGetViewRequested( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            EditorPanelWatch::write( EditorViewSurface::isViewRequested( TViewType ), outValue ); // 에디터 범위가 없으면 0 이다
            return true;
        }

        /** @brief 이번 UI 프레임에 Scene 패널이 씬 뷰를 그렸는지 확인합니다. 앞 탭으로 보이는 경우입니다. 두 뷰가 모두 가려져도 `Editor.SceneViewRequested` 는 1 입니다. */
        [[nodiscard]] bool tryGetSceneViewDrawn( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorViewSurface::wasViewDrawn( EditorViewType::Scene ) ? 1.0 : 0.0; // 에디터 범위가 없으면 0 이다
            return true;
        }

        /** @brief 씬 뷰가 `-gv_editorWatchVisualizer` 의 시각화를 켜 두었으면 1 입니다. 패널이나 그 id 의 시각화가 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetVisualizerOn( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient*         pClient       = findSceneViewClient();
            const EditorVisualizerRegistration* pRegistration = NamedEntryRegistry<EditorVisualizerRegistration>::find( gv_editorWatchVisualizer.get() );
            if ( pClient == nullptr || pRegistration == nullptr )
                return false;
            outValue = pClient->getOverlayBars()._visualizerToggles.isOn( *pRegistration ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchVisualizer` 의 시각화가 지난 그리기에 모은 선분 수입니다. 껐으면 0 입니다. 화면 도구(`_pTool`)가 바로 그은 것은 들지 않습니다. */
        [[nodiscard]] bool tryGetVisualizerSegments( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportClient*         pClient       = findSceneViewClient();
            const EditorVisualizerRegistration* pRegistration = NamedEntryRegistry<EditorVisualizerRegistration>::find( gv_editorWatchVisualizer.get() );
            if ( pClient == nullptr || pRegistration == nullptr )
                return false;
            const vector<uint32>& listLineCount = pClient->getVisualizerDrawList()._listGatheredLineCount;
            for ( uint32 index = 0; index < static_cast<uint32>( listLineCount.size() ) && index < EditorViewportVisualizer::getCount(); ++index )
            {
                if ( &EditorViewportVisualizer::getAt( index ) != pRegistration )
                    continue;
                outValue = static_cast<float64>( listLineCount[index] );
                return true;
            }
            return false; // 아직 그리지 않았다
        }

        /** @brief `-gv_editorWatchObject` 이름의 오브젝트에 씬 뷰가 지난 그리기에서 넘긴 빌보드 글리프의 코드 포인트입니다. 쓰레기 문자열이면 0 입니다. */
        [[nodiscard]] bool tryGetBillboardIcon( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const uint64                objectID = EditorWatchUtil::findWatchedObjectID();
            const EditorViewportClient* pClient  = findSceneViewClient();
            if ( objectID == 0 || pClient == nullptr )
                return false;
            outValue = static_cast<float64>( pClient->findDrawnBillboardGlyph( objectID ) );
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
            const EditorViewportToolSubsystem* pTools = EditorSubsystem::findInEditorScope<EditorViewportToolSubsystem>();
            if ( pTools == nullptr )
                return false;
            const uint64 hoveredID = pTools->getSelectionBounds().getHoveredObjectID();
            if ( hoveredID == 0 )
                outValue.setEnum( AutomationObjectMatch::None );
            else
                outValue.setEnum( EditorWatchUtil::findWatchedObjectID() == hoveredID ? AutomationObjectMatch::Same : AutomationObjectMatch::Other );
            return true;
        }

        /** @brief 선택 상자 시각화가 지난 프레임에 그린 상자 수입니다. */
        [[nodiscard]] bool tryGetSelectionOutlineBoxes( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorViewportToolSubsystem* pTools = EditorSubsystem::findInEditorScope<EditorViewportToolSubsystem>();
            if ( pTools == nullptr )
                return false;
            outValue = static_cast<float64>( pTools->getSelectionBounds().getDrawnBoxCount() );
            return true;
        }

        /**
         * @brief `-gv_editorWatchOverlay` 바의 배치(`SceneViewOverlayLayoutSubsystem` 의 사본)와 이번 실행 위치(씬 뷰 런타임, 씬 뷰가 없으면 nullptr)를 읽습니다. 그 바가 없으면 false 입니다.
         * @details 배치는 씬 뷰 창이 그려지지 않아도(가려진 탭 · 닫힘) 읽힌다 — 명령이 서브시스템을 바로 고친다.
         */
        [[nodiscard]] bool tryGetWatchedOverlay( EditorOverlayBarState& outState, const EditorViewportClient::Overlays::BarInstance*& pOutInstance )
        {
            if ( EditorViewportOverlaysViewModel::tryGetBar( gv_editorWatchOverlay.get(), outState ) == false )
                return false;
            const EditorViewportClient* pClient = findSceneViewClient();
            pOutInstance                        = pClient != nullptr ? pClient->getOverlays().findBarInstance( gv_editorWatchOverlay.get() ) : nullptr;
            return true;
        }

        /** @brief 바가 붙은 쪽입니다. 0 은 떠 있음, 1 은 위, 2 는 아래, 3 은 왼쪽, 4 는 오른쪽입니다. */
        [[nodiscard]] bool tryGetOverlayDock( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            EditorOverlayBarState                              state{};
            const EditorViewportClient::Overlays::BarInstance* pInstance = nullptr;
            if ( tryGetWatchedOverlay( state, pInstance ) == false )
                return false;
            outValue.setEnum( state._dock );
            return true;
        }

        /** @brief 바 왼쪽 위의 축 @p TAxis 입니다. 뷰포트 왼쪽 · 위쪽 기준 픽셀이며 지난 프레임 값입니다. 씬 뷰가 없으면 값을 내지 않습니다. */
        template <auto TAxis>
        [[nodiscard]] bool tryGetOverlayPosition( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            EditorOverlayBarState                              state{};
            const EditorViewportClient::Overlays::BarInstance* pInstance = nullptr;
            if ( tryGetWatchedOverlay( state, pInstance ) == false || pInstance == nullptr )
                return false;
            EditorPanelWatch::write( pInstance->_lastPosition.*TAxis, outValue );
            return true;
        }

        /** @brief 바가 항목을 세로로 쌓으면(왼쪽 · 오른쪽에 붙음) 1 입니다. 그린 크기가 아니라 배치 상태를 읽는다 — 항목이 적은 바는 세로로 쌓아도 폭이 높이보다 크다. */
        [[nodiscard]] bool tryGetOverlayVertical( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState                              state{};
            const EditorViewportClient::Overlays::BarInstance* pInstance = nullptr;
            if ( tryGetWatchedOverlay( state, pInstance ) == false || pInstance == nullptr )
                return false;
            outValue = EditorViewportOverlayLayout::isVertical( state ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief 바가 보이면 1, 숨겨져 있으면 0 이고, 접혀 있으면 10 을 더합니다. 씬 뷰 창이 그려지지 않아도 값이 있다. */
        [[nodiscard]] bool tryGetOverlayFlags( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            EditorOverlayBarState                              state{};
            const EditorViewportClient::Overlays::BarInstance* pInstance = nullptr;
            if ( tryGetWatchedOverlay( state, pInstance ) == false )
                return false;
            outValue = ( state._bVisible ? 1.0 : 0.0 ) + ( state._bCollapsed ? kCollapsedWatchValue : 0.0 );
            return true;
        }

        /** @brief 기즈모 조작 모드입니다. 0 은 이동, 1 은 회전, 2 는 크기입니다. */
        [[nodiscard]] bool tryGetGizmoOperation( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            GizmoOperation operation{};
            if ( SceneViewModel::tryGetGizmoOperation( operation ) == false )
                return false;
            outValue.setEnum( operation );
            return true;
        }

        /** @brief 뷰 @p TViewType(씬 뷰는 툴바, 게임 뷰는 주 출력)의 보기 모드(`RenderViewMode` 이름)를 읽습니다. 렌더러가 없으면 false 입니다. */
        template <EditorViewType TViewType>
        [[nodiscard]] bool tryGetViewMode( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            RenderViewMode mode = RenderViewMode::Lit;
            if ( SceneViewModel::tryGetViewMode( TViewType, mode ) == false )
                return false;
            outValue.setEnum( mode );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorGridStep, "Editor.GridStep", "Fine line spacing of the viewport grid in meters (1, 10 or 100)",
                         &tryGetRecentGrid<&EditorGridStats::_step>, Simulation );
    SW_AUTOMATION_WATCH( editorGridMajorLines, "Editor.GridMajorLines", "Major lines the viewport grid drew in the last frame",
                         &tryGetRecentGrid<&EditorGridStats::_majorLineCount>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorGridMisplacedMajorLines, "Editor.GridMisplacedMajorLines",
                         "Major grid lines drawn off a world multiple of 5 x spacing (0 unless major lines slide with the camera)",
                         &tryGetRecentGrid<&EditorGridStats::_misplacedMajorCount>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorPhysicsShapeSegments, "Editor.PhysicsShapeSegments", "Line segments the physics_shapes visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::PhysicsShape>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorNavMeshSegments, "Editor.NavMeshSegments", "Line segments the navmesh visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::NavMesh>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorBoneSegments, "Editor.BoneSegments", "Bone segments the skeleton visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::Bone>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorSocketSegments, "Editor.SocketSegments", "Socket axis segments the skeleton visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::Socket>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorAISenseSegments, "Editor.AISenseSegments", "Sight, noise and memory segments the AI visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::AISense>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorAIPathSegments, "Editor.AIPathSegments", "Path segments the AI visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::AIPath>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorAIStateTexts, "Editor.AIStateTexts", "Decision state labels the AI visualizer drew in the last frame",
                         &tryGetShapeVisualizer<EditorVisualizerStatSlot::AIState>, DrawnFrame );
    SW_AUTOMATION_WATCH( editorSceneViewCameraX, "Editor.SceneViewCameraX", "Scene view (editor) camera world X",
                         (&tryGetCameraAxis<&SceneViewModel::tryGetCameraPosition, &float3::_x>), Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewCameraY, "Editor.SceneViewCameraY", "Scene view (editor) camera world Y",
                         (&tryGetCameraAxis<&SceneViewModel::tryGetCameraPosition, &float3::_y>), Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewOrbitDistance, "Editor.SceneViewOrbitDistance",
                         "Distance in meters from the scene view camera to its orbit center (wheel dolly shrinks it)", &tryGetSceneView<&EditorViewportClient::getCameraOrbitDistance>, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewCameraX, "Editor.GameViewCameraX", "Game view camera (the active scene's game camera) world X",
                         (&tryGetCameraAxis<&GameViewModel::tryGetCameraPosition, &float3::_x>), Simulation );
    SW_AUTOMATION_WATCH( editorGameViewCameraY, "Editor.GameViewCameraY", "Game view camera (the active scene's game camera) world Y",
                         (&tryGetCameraAxis<&GameViewModel::tryGetCameraPosition, &float3::_y>), Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewRequested, "Editor.SceneViewRequested", "1 when the editor asked the host to render the scene view this frame",
                         &tryGetViewRequested<EditorViewType::Scene>, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewRequested, "Editor.GameViewRequested", "1 when the editor asked the host to render the game view this frame (0 while its panel is hidden)",
                         &tryGetViewRequested<EditorViewType::Game>, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewDrawn, "Editor.SceneViewDrawn", "1 when the Scene panel drew the scene view this UI frame (its tab is in front)",
                         &tryGetSceneViewDrawn, DrawnFrame );
    SW_AUTOMATION_WATCH( editorVisualizerOn, "Editor.VisualizerOn", "1 when the scene view shows the visualizer named by gv_editorWatchVisualizer",
                         &tryGetVisualizerOn, Simulation );
    SW_AUTOMATION_WATCH( editorVisualizerSegments, "Editor.VisualizerSegments", "Line segments the visualizer named by gv_editorWatchVisualizer gathered in the last frame (0 when off)",
                         &tryGetVisualizerSegments, DrawnFrame );
    SW_AUTOMATION_WATCH( editorBillboardIcon, "Editor.BillboardIcon",
                         "Icon code point the scene view billboard of the object named by gv_editorWatchObject drew last frame (0 when not drawn or not one glyph)",
                         &tryGetBillboardIcon, DrawnFrame );
    SW_AUTOMATION_WATCH( editorSceneViewOrthographic, "Editor.SceneViewOrthographic", "1 when the scene view uses an orthographic axis view",
                         &tryGetSceneView<&EditorViewportClient::isOrthographicView>, Simulation );
    SW_AUTOMATION_WATCH( editorScaleSnapStep, "Editor.ScaleSnapStep", "Scene view gizmo scale snap step (0 while scale snap is off)", &tryGetScaleSnapStep, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewMaximized, "Editor.SceneViewMaximized", "1 while the scene view is maximized (Shift+Space)",
                         &tryGetSceneView<&EditorViewportClient::isMaximized>, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewHUDSections, "Editor.SceneViewHUDSections", "Debug HUD sections the scene view HUD box drew (0 when the box is off)",
                         &tryGetSceneViewHUDSections, Simulation );
    SW_AUTOMATION_WATCH( editorHoveredObject, "Editor.HoveredObject",
                         "AutomationObjectMatch name of the scene view hover against the object named by gv_editorWatchObject (None when nothing is hovered)",
                         &tryGetHoveredObject, DrawnFrame ); // 호버는 씬 뷰 UI 프레임의 CPU 레이 피킹이다(`EditorViewportClient::Picker::processHover`)
    SW_AUTOMATION_WATCH( editorSelectionOutlineBoxes, "Editor.SelectionOutlineBoxes", "Selection boxes the scene view drew in the last frame",
                         &tryGetSelectionOutlineBoxes, DrawnFrame );
    SW_AUTOMATION_WATCH( editorOverlayDock, "Editor.OverlayDock", "EditorOverlayDock name of the docked side of the scene view overlay bar gv_editorWatchOverlay",
                         &tryGetOverlayDock, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayX, "Editor.OverlayX", "Left of the overlay bar gv_editorWatchOverlay, pixels from the scene view's left",
                         &tryGetOverlayPosition<&float2::_x>, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayY, "Editor.OverlayY", "Top of the overlay bar gv_editorWatchOverlay, pixels from the scene view's top",
                         &tryGetOverlayPosition<&float2::_y>, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayVertical, "Editor.OverlayVertical", "1 when the overlay bar gv_editorWatchOverlay stacks its items vertically (docked left or right)",
                         &tryGetOverlayVertical, Simulation );
    SW_AUTOMATION_WATCH( editorOverlayFlags, "Editor.OverlayFlags", "Overlay bar gv_editorWatchOverlay: 1 when visible, plus 10 when collapsed",
                         &tryGetOverlayFlags, Simulation );
    SW_AUTOMATION_WATCH( editorGizmoOperation, "Editor.GizmoOperation", "GizmoOperation name of the scene view gizmo", &tryGetGizmoOperation, Simulation );
    SW_AUTOMATION_WATCH( editorSceneViewMode, "Editor.SceneViewMode", "RenderViewMode name of the scene view",
                         &tryGetViewMode<EditorViewType::Scene>, Simulation );
    SW_AUTOMATION_WATCH( editorGameViewMode, "Editor.GameViewMode", "RenderViewMode name of the main output (game view) - stays Lit while the scene view changes",
                         &tryGetViewMode<EditorViewType::Game>, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementGhostShown, "Editor.PlacementGhostShown", "1 while an asset dragged over the scene view draws its placement ghost",
                         &tryGetPlacementGhostShown, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementSurface, "Editor.PlacementSurface",
                         "EditorPlacementSurface name of the surface the last placement ghost or drop found (None: nothing is placed)",
                         &tryGetPlacementStat<&EditorPlacementStats::_surface>, Simulation );
    SW_AUTOMATION_WATCH( editorPlacedCount, "Editor.PlacedCount", "Assets the scene view placed on a surface this session",
                         &tryGetPlacementStat<&EditorPlacementStats::_placedCount>, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementRefusedCount, "Editor.PlacementRefusedCount", "Asset drops the scene view refused because no surface was under the cursor",
                         &tryGetPlacementStat<&EditorPlacementStats::_refusedCount>, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementOpenedCount, "Editor.PlacementOpenedCount", "Asset drops on the scene view that opened the asset because its type cannot be placed",
                         &tryGetPlacementStat<&EditorPlacementStats::_openedCount>, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementY, "Editor.PlacementY", "Height (m) of the last asset the scene view placed (no value before the first)", &tryGetPlacementY, Simulation );
    SW_AUTOMATION_WATCH( editorPlacementYaw, "Editor.PlacementYaw", "Rotation (degrees) the rotate keys gave the asset being dragged over the scene view (0 after the drag ends)", &tryGetPlacementYaw, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedYaw, "Editor.SelectedYaw", "Local yaw (degrees) of the first object selected in the main scene", &tryGetSelectedYaw, Simulation );
} // namespace sw::editor
