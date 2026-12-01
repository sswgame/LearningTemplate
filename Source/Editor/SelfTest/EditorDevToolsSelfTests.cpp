/**
 * @file EditorDevToolsSelfTests.cpp
 * @brief 개발 편의 기능이 씬 뷰, 게임 뷰, 상단 툴바에 실제로 그려지는지 확인하는 에디터 자체 테스트입니다. 디버그 드로우, 기즈모, 디버그 오버레이, 자동 플레이가 대상입니다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Process/Process.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "DevTools/Console/DevConsole.h"
#include "DevTools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorPlayToolbar.h"
#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelTitles.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Common/Widgets/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorLayoutStore.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/View/EditorCamera.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/OutputLog/OutputLogPanel.h"
#include "Editor/Panels/Scene/GameViewPanel.h"
#include "Editor/Panels/Scene/HierarchyPanel.h"
#include "Editor/Panels/Scene/HistoryPanel.h"
#include "Editor/Panels/Scene/SceneViewPanel.h"
#include "Editor/SelfTest/EditorSelfTest.h"
#include "Editor/Viewport/Model/EditorGridLevel.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Engine/Config/GameAutoplay.h"
#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/UI/UISubsystem.h"

#include <imgui.h>
#include <ImGuizmo.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorSelfTestDevToolsInternal
        {
            /** @brief 그리기 확장 등록 항목의 예제입니다. 테스트 전용 타입 이름에 연결되며 그 타입의 프로퍼티는 없습니다. */
            class SelfTestPropertyDrawer final : public IPropertyDrawer
            {
            public:
                bool draw( const PropertyValueRow& /*row*/, PropertyGridViewModel& /*model*/ ) override { return true; }
            };

            /** @brief 그리기 확장 등록 항목이 프로퍼티 매니저에 등록되고 내장 위젯은 그대로 남습니다. */
            static test::TestStep runPropertyDrawerRegistered( test::TestStepContext& context )
            {
                editor::getSubsystem<PropertyDrawerSubsystem>().syncWithRegistry();
                context.expect( editor::getSubsystem<PropertyDrawerSubsystem>().find( "SelfTestDrawerProbe" ) != nullptr, "the registered property drawer is not in the manager" );
                context.expect( editor::getSubsystem<PropertyDrawerSubsystem>().find( "float32" ) != nullptr, "the built-in float32 widget is gone" );
                return test::TestStep::Done;
            }

            /** @brief 등록 항목 커맨드(`selftest.ping`)의 동작입니다. 로그 한 줄을 남기며, 시나리오 `commandpalette` 가 이 로그를 확인합니다. */
            static void runPingCommand() { SW_LOG_INFO_ID( "SelfTest.RegistrationRan", "Self-test registration command ran" ); }

            static constexpr const utf8* kSceneViewPanelID = SceneViewPanel::kPanelID;
            static constexpr const utf8* kGameViewPanelID  = GameViewPanel::kPanelID;
            static constexpr uint32      kMaxWaitFrame     = 60;
            static constexpr const utf8* kProbeTag         = "SelfTestDevTools";

            /**
             * @brief 패널을 열고 그 탭을 앞으로 가져온 뒤 그 패널을 반환합니다. 없으면 실패로 기록하고 nullptr 을 반환합니다.
             * @details 씬 뷰와 게임 뷰는 같은 영역의 탭이므로, 앞에 없는 쪽은 그려지지 않는다. 탭이 앞으로 오는 것은 다음 프레임부터다.
             */
            static EditorPanel* openAndFocus( test::TestStepContext& context, const utf8* pPanelID )
            {
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( pPanelID, true );
                EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( pPanelID );
                if ( context.expect( pPanel != nullptr, "the panel is not registered" ) == false )
                    return nullptr;
                if ( context.getStepIndex() == 0 )
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pPanel->getPanelTitle() ).c_str() );
                return pPanel;
            }

            static SceneViewPanel* openSceneView( test::TestStepContext& context )
            {
                return static_cast<SceneViewPanel*>( openAndFocus( context, kSceneViewPanelID ) );
            }

            static GameViewPanel* openGameView( test::TestStepContext& context )
            {
                return static_cast<GameViewPanel*>( openAndFocus( context, kGameViewPanelID ) );
            }

            // ------------------------------------------------------------------------------
            // sceneView.debugDraw: DebugDrawQueueSubsystem 의 선, 상자, 화살표, 글자가 씬 뷰에 투영되어 그려진다
            // ------------------------------------------------------------------------------
            static test::TestStep runDebugDrawReachesTheSceneView( test::TestStepContext& context )
            {
                const SceneViewPanel* pPanel = openSceneView( context );
                if ( pPanel == nullptr )
                    return test::TestStep::Done;
                DebugDrawQueueSubsystem& queue = editor::getSubsystem<DebugDrawQueueSubsystem>();

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    // 씬 뷰 카메라(에디터 카메라) 앞 5 m 에 둔다. 넣은 것은 프레임 끝에 확정되고 다음 에디터 프레임에 그려진다.
                    const CameraComponent* pCamera = EditorCamera::find( editor::getActiveScene() );
                    if ( context.expect( pCamera != nullptr, "no editor camera" ) == false )
                        return test::TestStep::Done;
                    const float4x4 world   = pCamera->getWorldMatrix();
                    const float3   forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world ).normalize();
                    const float3   center  = pCamera->getWorldPosition() + forward * 5.0f;
                    const float4   color{ 1.0f, 0.3f, 0.1f, 1.0f };
                    queue.drawBox( center, float3{ 0.5f, 0.5f, 0.5f }, color, Duration::fromSeconds( 2.0f ), "SelfTest" );
                    queue.drawArrow( center, center + float3{ 1.0f, 0.0f, 0.0f }, color, Duration::fromSeconds( 2.0f ), "SelfTest" );
                    queue.drawText( center, "self test", color, Duration::fromSeconds( 2.0f ), "SelfTest" );
                    return test::TestStep::Continue;
                }

                const EditorDebugDrawStats& stats  = pPanel->getViewportClient().getVisualizerStats()._debugDraw;
                const bool                  bDrawn = stats._segmentCount >= 12 && stats._textCount >= 1;
                if ( bDrawn == false && stepIndex < kMaxWaitFrame )
                    return test::TestStep::Continue;
                (void)context.expect( bDrawn, "the debug_draw visualizer never drew the queued box, arrow and text" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // console.tagFilter: 숨긴 태그의 로그 행은 Output Log 에 나오지 않고, 다시 켜면 나온다
            // ------------------------------------------------------------------------------
            static test::TestStep runConsoleTagFilter( test::TestStepContext& context )
            {
                constexpr const utf8* kProbeMessage = "console tag filter probe";
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<OutputLogPanel>( true );
                OutputLogPanel* pConsole = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanel<OutputLogPanel>();
                if ( context.expect( pConsole != nullptr, "no console panel" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    // 스냅숏은 패널을 그릴 때 채운다 — 케이스 순서가 섞이면 앞 케이스가 같은 도크의 다른 탭을 앞에 둘 수 있어 이 패널을 앞으로 띄운다.
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pConsole->getPanelTitle() ).c_str() );
                    pConsole->getTagFilter().setTagVisible( kProbeTag, false );
                    SW_LOG_INFO_ID( "SelfTestDevTools.Probe", "%#", kProbeMessage );
                    return test::TestStep::Continue;
                }
                // 로거는 비동기이므로 행이 패널에 도착할 때까지 기다린다.
                if ( pConsole->isMessageInSnapshot( kProbeMessage ) == false && stepIndex < kMaxWaitFrame )
                    return test::TestStep::Continue;
                if ( pConsole->getTagFilter().isTagVisible( kProbeTag ) == false )
                {
                    (void)context.expect( pConsole->isMessageInSnapshot( kProbeMessage ), "the probe log line never reached the console" );
                    (void)context.expect( pConsole->isMessageVisible( kProbeMessage ) == false, "a hidden tag's line is still listed" );
                    pConsole->getTagFilter().setTagVisible( kProbeTag, true );
                    return test::TestStep::Continue;
                }
                (void)context.expect( pConsole->isMessageVisible( kProbeMessage ), "showing the tag again did not bring its line back" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // toolbar.autoplayButton: 게임이 자동 플레이를 등록하면 상단 툴바에 버튼이 생기고, 스위치가 그 게임의 값을 켠다
            // ------------------------------------------------------------------------------
            struct AutoplayTestState
            {
                static test::TestStep runAutoplayButton( test::TestStepContext& context )
                {
                    AutoplayTestState& probe     = context.getTestState<AutoplayTestState>();
                    const uint32       stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        probe._registration._pValue = &probe._value;
                        probe._pRegistrar           = make_unique<GameAutoplayRegistrar>( &probe._registration );
                        return test::TestStep::Continue;
                    }
                    const bool bDrawn = EditorPlayToolbar::wasAutoplayButtonOffered();
                    if ( bDrawn == false && stepIndex < kMaxWaitFrame )
                        return test::TestStep::Continue;
                    (void)context.expect( bDrawn, "the editor toolbar never offered the autoplay button for a registered game" );
                    (void)context.expect( GameAutoplay::setOn( true ) && probe._value == 1, "the autoplay switch did not turn the game's variable on" );
                    probe._pRegistrar.reset();
                    probe._value = 0;
                    return test::TestStep::Done;
                }

            private:
                int32                             _value{ 0 };
                GameAutoplayRegistration          _registration{ "SelfTestGame", "AI plays the self test", "gv_selfTestAutoPlay", nullptr };
                unique_ptr<GameAutoplayRegistrar> _pRegistrar;
            };

            // ------------------------------------------------------------------------------
            // console.devCommands: Output Log 의 입력란 콘솔이 개발 명령을 실행하고, 에디터가 등록한 명령이 레지스트리에 있으며, 응답이 로그에 보인다
            // ------------------------------------------------------------------------------
            static test::TestStep runConsoleDevCommands( test::TestStepContext& context )
            {
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<OutputLogPanel>( true );
                OutputLogPanel* pConsole = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanel<OutputLogPanel>();
                if ( context.expect( pConsole != nullptr, "no console panel" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pConsole->getPanelTitle() ).c_str() ); // 스냅숏은 패널을 그릴 때 채운다
                    (void)context.expect( editor::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "select.tag" ) != nullptr, "the editor module did not register its dev commands" );
                    (void)context.expect( pConsole->getDevConsole().submit( "timescale 0.75" ) == DevConsoleResult::Ok, "timescale failed in the editor console" );
                    // 정한 배율을 본다 — 멈춘 편집기는 첫 Play 까지 로딩 화면의 정지 요청이 남아 실효 배율(`get`)이 0 이다.
                    (void)context.expect( editor::getSubsystem<GameTimeScaleSubsystem>().getSetting() == 0.75f, "the console command did not change the time scale" );
                    editor::getSubsystem<GameTimeScaleSubsystem>().set( 1.0f );
                    return test::TestStep::Continue;
                }
                const bool bPaused = editor::getSubsystem<GameTimeScaleSubsystem>().isPaused(); // 멈춘 편집기에서는 바뀌지 않는다
                const bool bShown  = pConsole->isMessageInSnapshot( bPaused ? "> timescale 0.75 : time scale = 0.75 (paused)" : "> timescale 0.75 : time scale = 0.75" );
                if ( bShown == false && stepIndex < kMaxWaitFrame )
                    return test::TestStep::Continue;
                (void)context.expect( bShown, "the console reply never reached the Output Log" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // hierarchy.selectAllWith: 같은 태그를 가진 오브젝트를 모두 선택하면 에디터 선택이 그 수가 된다
            // ------------------------------------------------------------------------------
            static test::TestStep runSelectAllWithTag( test::TestStepContext& context )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                    return test::TestStep::Done;
                const TagID tag    = TagID::request( "SwSelfTest.SelectAll" );
                GameObject* pFirst = pManager->createGameObject( hashed_string( "SelfTestSelectA" ) );
                GameObject* pOther = pManager->createGameObject( hashed_string( "SelfTestSelectB" ) );
                if ( context.expect( pFirst != nullptr && pOther != nullptr, "could not create the probe objects" ) == false )
                    return test::TestStep::Done;
                pFirst->addTag( tag );
                pOther->addTag( tag );
                pManager->mergePendingAdds();

                vector<GameObject*> listMatch;
                EditorSceneCommands::collectObjectsWithTag( *pManager, tag, listMatch );
                (void)context.expect( EditorSceneCommands::selectObjects( listMatch ) == 2, "selectObjects did not take both tagged objects" );
                (void)context.expect( editor::getMainSceneSelection().getSelectedObjectCount() == 2, "the editor selection does not hold both tagged objects" );

                editor::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                pManager->destroyGameObject( pFirst );
                pManager->destroyGameObject( pOther );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // layout.namedRoundTrip: 이름 붙인 레이아웃을 저장했다가 불러오면 패널 가시성이 복원되고 코어 패널은 도킹된 채로 남는다
            // ------------------------------------------------------------------------------
            static test::TestStep runNamedLayoutRoundTrip( test::TestStepContext& context )
            {
                EditorTransaction     transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                constexpr const utf8* kPanelID    = HistoryPanel::kPanelID;
                constexpr const utf8* kLayoutName = "selftest";
                EditorDockLayout*     pDock       = editor::findSubsystem<EditorDockLayout>();
                if ( context.expect( pDock != nullptr, "no dock layout" ) == false )
                    return test::TestStep::Done;
                // 프로세스마다 따로 — 백엔드별 실행이 나란히 돌 때 같은 파일을 덮어쓰면 방금 저장한 레이아웃을 다른 실행의 것으로 읽는다.
                fixed_string<constant::buffer::kMax64> folderName;
                formatstring( folderName.data(), folderName.capacity(), "Test/editor_selftest_layouts_%#", Process::getCurrentProcessID() );
                const AbsolutePath folder = ProcessRoots::get()._saved.join( folderName );

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, true );
                    return test::TestStep::Continue;
                }
                if ( stepIndex == 1 )
                {
                    if ( context.expect( pDock->saveNamedLayout( kLayoutName, folder ), "could not save the named layout" ) == false )
                        return test::TestStep::Done;
                    string iniText;
                    (void)FileUtil::readTextFile( EditorLayoutStore::makeImguiINIPath( folder, kLayoutName ), iniText ); // 없으면 아래 단언이 알린다
                    (void)context.expect( iniText.find( "[Docking]" ) != string::npos && iniText.find( "[Window][Hierarchy]" ) != string::npos,
                                          "the saved layout has no docking section or no hierarchy window" );
                    (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, false );
                    (void)context.expect( pDock->requestLoadNamedLayout( kLayoutName, folder ), "could not load the named layout" );
                    return test::TestStep::WaitStable; // 다음 프레임 시작에 적용되고 그 프레임에 창이 다시 만들어진다 — 정지(도크 적용 끝)까지
                }

                const EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( kPanelID );
                (void)context.expect( pPanel != nullptr && pPanel->isOpen(), "loading the layout did not reopen the panel it saved open" );
                const ImGuiWindow* pHierarchy = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( HierarchyPanel::kPanelTitle ).c_str() );
                (void)context.expect( pHierarchy != nullptr && pHierarchy->DockId != 0, "the hierarchy is no longer docked after loading the layout" );
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, false );
                (void)EditorLayoutStore::remove( folder, kLayoutName ); // 임시 폴더이므로 남아도 다음 실행이 덮어쓴다
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // sceneView.gizmoMovesTheSelection: 선택한 오브젝트의 이동 기즈모 가운데(화면 평면 이동)를 드래그하면 오브젝트가 움직인다
            // ------------------------------------------------------------------------------
            struct GizmoTestState
            {
                GizmoTestState()
                    : _objectID{ 0 }
                    , _hoverSteps{ 0 }
                    , _startPosition{}
                    , _bWasOver{ SW_FALSE }
                    , _bWasUsing{ SW_FALSE }
                {
                }

                void finishGizmo( GameObjectManager* pManager ) const
                {
                    EditorAutomationInput::moveMouseAway();
                    editor::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                    GameObject* pObject = pManager != nullptr ? pManager->findGameObjectByID( _objectID ) : nullptr;
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                }
                static test::TestStep runGizmoMovesTheSelection( test::TestStepContext& context )
                {
                    constexpr float32     kDragPixel       = 60.0f;
                    constexpr uint32      kDragStepCount   = 4;
                    constexpr uint32      kMaxHoverSteps   = 60; ///< 기즈모 가운데 조준을 기다리는 프레임 상한(보통 두세 프레임)
                    constexpr const utf8* kGizmoCenterMark = "sceneView.gizmoCenter";
                    GameObjectManager*    pManager         = editor::getActiveObjectManager();
                    Scene*                pScene           = editor::getActiveScene();
                    if ( openSceneView( context ) == nullptr || context.expect( pManager != nullptr && pScene != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;
                    GizmoTestState&  probe     = context.getTestState<GizmoTestState>();
                    const uint32     stepIndex = context.getStepIndex() - probe._hoverSteps; // 조준하는 동안 같은 단계에 머문다
                    CameraComponent* pCamera   = EditorCamera::find( pScene );
                    if ( context.expect( pCamera != nullptr, "no editor camera" ) == false )
                        return test::TestStep::Done;
                    if ( stepIndex == 0 )
                    {
                        // 카메라 앞 6 m 에 놓는다. 만들면 선택된다.
                        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                        GameObject*       pObject = EditorSceneCommands::create( transaction, pManager, nullptr );
                        if ( context.expect( pObject != nullptr && pObject->getPrimarySceneComponent() != nullptr, "could not create the probe object" ) == false )
                            return test::TestStep::Done;
                        probe._objectID = pObject->getObjectID();
                        static_cast<SceneComponent*>( pObject->getPrimarySceneComponent() )
                            ->setLocalPosition( pCamera->getWorldPosition() + pCamera->getCameraForward() * 6.0f );
                        pManager->flushSceneTransforms();
                        probe._startPosition = static_cast<SceneComponent*>( pObject->getPrimarySceneComponent() )->getWorldPosition();
                        return test::TestStep::WaitStable; // 선택과 기즈모가 그려지게 한다
                    }
                    GameObject* pObject = pManager->findGameObjectByID( probe._objectID );
                    if ( context.expect( pObject != nullptr, "the probe object vanished" ) == false )
                    {
                        probe.finishGizmo( pManager );
                        return test::TestStep::Done;
                    }
                    // 아래부터는 프레임마다 한 걸음인 입력(옮기기 · 누르기 · 끌기 · 놓기)이다 — 프레임 자체가 시험 내용이다.
                    if ( stepIndex == 1 )
                    {
                        // 기즈모 가운데 사각형(화면 평면 이동)에 포인터를 둔다 — 시나리오 · 다른 자체 테스트와 같은 입구(`hoverMark`)라 툴바 오버레이가 덮으면 누르지 않고 실패한다.
                        string              coverName;
                        const EditorMarkHit hit = EditorAutomationInput::hoverMark( kGizmoCenterMark, float2{ 0.5f, 0.5f }, coverName );
                        if ( hit == EditorMarkHit::Pending && probe._hoverSteps < kMaxHoverSteps )
                        {
                            ++probe._hoverSteps; // 같은 단계에 머문다(단계 번호에서 뺀다)
                            return test::TestStep::Continue;
                        }
                        const bool                              bOnTarget = hit == EditorMarkHit::Reachable;
                        fixed_string<constant::buffer::kMax256> what;
                        if ( hit == EditorMarkHit::Covered )
                            formatstring( what.data(), what.capacity(), "the gizmo center is covered by window '%#'", coverName );
                        else
                            what = "the gizmo center was not drawn or never settled under the pointer";
                        if ( context.expect( bOnTarget, what.c_str() ) == false )
                        {
                            probe.finishGizmo( pManager );
                            return test::TestStep::Done;
                        }
                        return test::TestStep::Continue;
                    }
                    if ( stepIndex == 2 )
                    {
                        probe._bWasOver = ImGuizmo::IsOver() ? SW_TRUE : SW_FALSE;
                        EditorAutomationInput::releaseMouseHold(); // 아래 누름 · 끌기 이동이 포인터를 이어받는다
                        string coverName;
                        if ( context.expect( EditorAutomationInput::pressMark( kGizmoCenterMark, float2{ 0.5f, 0.5f }, ImGuiMouseButton_Left, coverName ) == EditorMarkHit::Reachable,
                                             "the gizmo center stopped being pressable between hovering and pressing" ) == false )
                        {
                            probe.finishGizmo( pManager );
                            return test::TestStep::Done;
                        }
                        return test::TestStep::Continue;
                    }
                    probe._bWasUsing = ( probe._bWasUsing || ImGuizmo::IsUsing() ) ? SW_TRUE : SW_FALSE;
                    if ( stepIndex < 3 + kDragStepCount )
                    {
                        const float32 offset = kDragPixel * static_cast<float32>( stepIndex - 2 ) / static_cast<float32>( kDragStepCount );
                        (void)EditorAutomationInput::moveByOffset( float2{ offset, 0.0f } ); // 위에서 누른 점(Reachable)에서 잰다
                        return test::TestStep::Continue;
                    }
                    if ( stepIndex == 3 + kDragStepCount )
                    {
                        (void)EditorAutomationInput::moveByOffset( float2{ kDragPixel, 0.0f } );
                        EditorAutomationInput::setMouseButton( ImGuiMouseButton_Left, false );
                        return test::TestStep::Continue;
                    }
                    pManager->flushSceneTransforms();
                    const float3 moved = static_cast<SceneComponent*>( pObject->getPrimarySceneComponent() )->getWorldPosition() - probe._startPosition;
                    string       what{ "the gizmo did not move the selection (gizmo hovered before the press: " };
                    what += probe._bWasOver ? "yes" : "no";
                    what += probe._bWasUsing ? ", dragging: yes)" : ", dragging: no)";
                    (void)context.expect( moved.getLength() > 0.01f, what.c_str() );
                    probe.finishGizmo( pManager );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID;
                uint32 _hoverSteps; ///< 기즈모 가운데 조준에 쓴 프레임 수 — 단계 번호에서 빼 같은 단계에 머문다
                float3 _startPosition;
                uint8  _bWasOver  : 1;
                uint8  _bWasUsing : 1;
            };

            // ------------------------------------------------------------------------------
            // sceneView.gridAndGizmoDraw: 씬 뷰가 앞에 있으면 격자와 선택한 오브젝트의 기즈모를 그린다
            // ------------------------------------------------------------------------------
            /** @brief 카메라 앞 6 m 에 테스트 오브젝트를 만들어 선택합니다. 만들지 못하면 0 을 반환합니다. */
            static uint64 createSelectedProbe( GameObjectManager* pManager, const CameraComponent* pCamera )
            {
                EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                GameObject*       pObject = EditorSceneCommands::create( transaction, pManager, nullptr );
                if ( pObject == nullptr || pObject->getPrimarySceneComponent() == nullptr )
                    return 0;
                static_cast<SceneComponent*>( pObject->getPrimarySceneComponent() )->setLocalPosition( pCamera->getWorldPosition() + pCamera->getCameraForward() * 6.0f );
                pManager->flushSceneTransforms();
                return pObject->getObjectID();
            }

            /** @brief 테스트 오브젝트를 지우고 선택을 비웁니다. */
            static void destroyProbe( GameObjectManager* pManager, uint64 objectID )
            {
                editor::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                GameObject* pObject = pManager != nullptr ? pManager->findGameObjectByID( objectID ) : nullptr;
                if ( pObject != nullptr )
                    pManager->destroyGameObject( pObject );
            }

            /** @brief 격자 · 기즈모 · 게임 뷰 오버레이 테스트가 만든 선택 오브젝트입니다. */
            struct OverlayTestState
            {
                static test::TestStep runGridAndGizmoDraw( test::TestStepContext& context )
                {
                    GameObjectManager*    pManager             = editor::getActiveObjectManager();
                    const SceneViewPanel* pPanel               = openSceneView( context );
                    CameraComponent*      pCamera              = EditorCamera::find( editor::getActiveScene() );
                    const bool            bMissingSceneContext = pPanel == nullptr ||
                                                      context.expect( pManager != nullptr && pCamera != nullptr, "no active scene or editor camera" ) == false;
                    if ( bMissingSceneContext )
                        return test::TestStep::Done;
                    OverlayTestState& probe     = context.getTestState<OverlayTestState>();
                    const uint32      stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        probe._objectID = createSelectedProbe( pManager, pCamera );
                        (void)context.expect( probe._objectID != 0, "could not create the probe object" );
                        return test::TestStep::Continue;
                    }
                    const int32                 frame     = ImGui::GetFrameCount();
                    const EditorViewportClient& client    = pPanel->getViewportClient();
                    const EditorGridStats&      grid      = client.getGridStats();
                    const bool                  bGrid     = grid._frame == frame;
                    const bool                  bGizmo    = client.getLastGizmoFrame() == frame && client.getLastGizmoObjectCount() >= 1;
                    const bool                  bSceneRan = editor::getSubsystem<EditorRenderViewSubsystem>().wasViewDrawn( EditorViewKind::Scene );
                    if ( ( bGrid == false || bGizmo == false || bSceneRan == false ) && stepIndex < kMaxWaitFrame )
                        return test::TestStep::Continue;
                    (void)context.expect( bSceneRan, "the scene view was not drawn while its tab was in front" );
                    (void)context.expect( bGrid, "the scene view did not draw the grid" );
                    (void)context.expect( bGizmo, "the scene view did not draw the gizmo of the selection" );
                    destroyProbe( pManager, probe._objectID );
                    return test::TestStep::Done;
                }
                static test::TestStep runGameViewHidesEditorOverlays( test::TestStepContext& context )
                {
                    GameObjectManager*   pManager             = editor::getActiveObjectManager();
                    const GameViewPanel* pPanel               = openGameView( context );
                    CameraComponent*     pCamera              = EditorCamera::find( editor::getActiveScene() );
                    const bool           bMissingSceneContext = pPanel == nullptr ||
                                                      context.expect( pManager != nullptr && pCamera != nullptr, "no active scene or editor camera" ) == false;
                    if ( bMissingSceneContext )
                        return test::TestStep::Done;
                    OverlayTestState& probe     = context.getTestState<OverlayTestState>();
                    const uint32      stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        // 선택이 있어야 "기즈모를 그리지 않는다" 는 검사가 의미가 있다.
                        probe._objectID = createSelectedProbe( pManager, pCamera );
                        (void)context.expect( probe._objectID != 0, "could not create the probe object" );
                        return test::TestStep::Continue;
                    }
                    const EditorViewTargetState& view        = editor::getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewKind::Game );
                    int32                        vertexCount = 0;
                    const bool                   bImage      = view._pTextureID != nullptr && countVerticesAfterGameImage( reinterpret_cast<ImTextureID>( view._pTextureID ), vertexCount );
                    if ( bImage == false && stepIndex < kMaxWaitFrame ) // 이미지가 이 프레임에 그려졌다는 것이 조건이다(프레임 수를 어림하지 않는다)
                        return test::TestStep::Continue;
                    (void)context.expect( bImage, "the game view image was not drawn while its tab was in front" );
                    (void)context.expect( editor::getSubsystem<EditorRenderViewSubsystem>().wasViewDrawn( EditorViewKind::Game ), "the game view did not mark itself drawn" );
                    (void)context.expect( editor::getSubsystem<EditorRenderViewSubsystem>().wasViewDrawn( EditorViewKind::Scene ) == false, "the scene view was drawn behind the game view tab" );
                    const SceneViewPanel* pSceneView    = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanel<SceneViewPanel>();
                    const bool            bGridDrawnNow = pSceneView != nullptr && pSceneView->getViewportClient().getGridStats()._frame == ImGui::GetFrameCount();
                    (void)context.expect( bGridDrawnNow == false, "the grid was drawn while only the game view was visible" );
                    // 카메라 없음 안내가 없으면 이미지 뒤에 그린 것이 하나도 없어야 한다. 격자, 기즈모, 시각화, 통계, 방향 큐브는 씬 뷰가 그린다.
                    if ( pPanel->wasNoCameraHintShown() == false )
                    {
                        string what{ "the game view drew editor overlays over the game image (" };
                        what += to_string( vertexCount );
                        what += " indices)";
                        (void)context.expect( vertexCount == 0, what.c_str() );
                    }
                    destroyProbe( pManager, probe._objectID );
                    // 다음 테스트가 기본 탭(씬 뷰)에서 시작하게 되돌린다.
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( SceneViewPanel::kPanelTitle ).c_str() );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // gameView.hidesEditorOverlays: 게임 뷰는 게임 카메라 이미지만 그린다. 이미지 뒤에 격자, 기즈모, 시각화 그리기가 없고, 그동안 씬 뷰는 그리지 않는다
            // ------------------------------------------------------------------------------
            /** @brief 이번 프레임 "Game" 창의 그리기 목록에서 게임 뷰 이미지 뒤에 그린 정점 수를 셉니다. 이미지를 찾지 못하면 false 입니다. */
            static bool countVerticesAfterGameImage( ImTextureID textureID, int32& outVertexCount )
            {
                const ImGuiWindow* pWindow             = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( GameViewPanel::kPanelTitle ).c_str() );
                const bool         bGameWindowNotDrawn = pWindow == nullptr || pWindow->DrawList == nullptr || pWindow->LastFrameActive != ImGui::GetFrameCount();
                if ( bGameWindowNotDrawn )
                    return false;
                const ImDrawList* pDrawList = pWindow->DrawList;
                int32             imageIndex{ -1 };
                for ( int32 commandIndex = 0; commandIndex < pDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    if ( pDrawList->CmdBuffer[commandIndex].ElemCount > 0 && pDrawList->CmdBuffer[commandIndex].GetTexID() == textureID )
                        imageIndex = commandIndex;
                }
                if ( imageIndex < 0 )
                    return false;
                outVertexCount = 0;
                for ( int32 commandIndex = imageIndex + 1; commandIndex < pDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    outVertexCount += static_cast<int32>( pDrawList->CmdBuffer[commandIndex].ElemCount );
                }
                return true;
            }

            // ------------------------------------------------------------------------------
            // gameView.pointerOriginReachesTheGame: 게임 뷰 이미지의 창 안 자리가 패널 창 안에 있고, 런타임 UI 의 포인터 원점과 입력의 게임 화면 원점에 같이 닿는다
            //
            // ------------------------------------------------------------------------------
            static test::TestStep runGameViewPointerOriginReachesTheGame( test::TestStepContext& context )
            {
                const GameViewPanel*  pPanel   = openGameView( context );
                const UISubsystem&    uiSystem = editor::getSubsystem<UISubsystem>();
                const InputSubsystem& input    = editor::getSubsystem<InputSubsystem>();
                if ( pPanel == nullptr )
                    return test::TestStep::Done;
                // 게임이 받은 자리는 마지막으로 넘긴 UI 프레임 값 묶음이다(`EditorUIFrameOutput`) — 그 묶음이 게임 뷰를 그렸고, 그 자리와 런타임 UI · 입력이 같은지 본다.
                const uint32              stepIndex = context.getStepIndex();
                const EditorUIFrameOutput frame     = editor::getSubsystem<EditorRenderViewSubsystem>().getPublishedUIFrame();
                const bool                bDrawn    = frame.wasViewDrawn( EditorViewKind::Game );
                if ( bDrawn == false && stepIndex < kMaxWaitFrame ) // 그려졌다는 것이 조건이다(프레임 수를 어림하지 않는다)
                    return test::TestStep::Continue;
                (void)context.expect( bDrawn, "the game view was not drawn while its tab was in front" );

                const EditorUIFrameOutput::ViewMark& view    = frame._arrView[EditorViewKind::Game];
                const ImGuiWindow*                   pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( GameViewPanel::kPanelTitle ).c_str() );
                if ( context.expect( pWindow != nullptr, "the Game window does not exist" ) == false )
                    return test::TestStep::Done;
                // 이미지는 패널 창 안에 놓인다(주 창 클라이언트 픽셀). 주 뷰포트 자리를 빼지 않았거나 패널 밖 값이면 여기서 어긋난다.
                const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
                const float32        left          = pWindow->Pos.x - pMainViewport->Pos.x;
                const float32        top           = pWindow->Pos.y - pMainViewport->Pos.y;
                const bool           bInsideWindow = static_cast<float32>( view._windowX ) >= left - 1.0f && static_cast<float32>( view._windowX ) <= left + pWindow->Size.x &&
                                           static_cast<float32>( view._windowY ) >= top - 1.0f && static_cast<float32>( view._windowY ) <= top + pWindow->Size.y;
                (void)context.expect( bInsideWindow, "the game view image position is outside the Game window" );
                // 같은 값이 런타임 UI 와 입력에 닿는다(`Engine::update`).
                const UIViewport& uiViewport = uiSystem.getViewport();
                (void)context.expect( uiViewport._pointerOrigin == int2{ view._windowX, view._windowY }, "the UI pointer origin differs from the game view image position" );
                (void)context.expect( input.getGameViewRect()._origin == int2{ view._windowX, view._windowY }, "the input game view origin differs from the game view image position" );
                ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( SceneViewPanel::kPanelTitle ).c_str() ); // 다음 테스트가 기본 탭(씬 뷰)에서 시작하게 되돌린다
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( sceneView, debugDraw, &EditorSelfTestDevToolsInternal::runDebugDrawReachesTheSceneView )
    SW_EDITOR_SELF_TEST( toolbar, autoplayButton, &EditorSelfTestDevToolsInternal::AutoplayTestState::runAutoplayButton )
    SW_EDITOR_SELF_TEST( console, tagFilter, &EditorSelfTestDevToolsInternal::runConsoleTagFilter )
    SW_EDITOR_SELF_TEST( console, devCommands, &EditorSelfTestDevToolsInternal::runConsoleDevCommands )
    SW_EDITOR_SELF_TEST( hierarchy, selectAllWith, &EditorSelfTestDevToolsInternal::runSelectAllWithTag )
    SW_EDITOR_SELF_TEST( layout, namedRoundTrip, &EditorSelfTestDevToolsInternal::runNamedLayoutRoundTrip )
    SW_EDITOR_PROPERTY_DRAWER( SelfTestDrawerProbe, "SelfTestDrawerProbe", EditorSelfTestDevToolsInternal::SelfTestPropertyDrawer );
    SW_EDITOR_SELF_TEST( inspector, propertyDrawerRegistered, &EditorSelfTestDevToolsInternal::runPropertyDrawerRegistered )
    // 등록 항목 커맨드의 예제다. 테이블이 아닌 파일에서 한 줄로 추가한 커맨드가 팔레트에 나온다. 메뉴 경로가 없으면 팔레트와 단축키만 쓴다.
    SW_EDITOR_COMMAND( SelfTestPing, "selftest.ping", &EditorSelfTestDevToolsInternal::runPingCommand, nullptr, NoScene, nullptr );
    SW_EDITOR_SELF_TEST( sceneView, gizmoMovesTheSelection, &EditorSelfTestDevToolsInternal::GizmoTestState::runGizmoMovesTheSelection )
    SW_EDITOR_SELF_TEST( sceneView, gridAndGizmoDraw, &EditorSelfTestDevToolsInternal::OverlayTestState::runGridAndGizmoDraw )
    SW_EDITOR_SELF_TEST( gameView, hidesEditorOverlays, &EditorSelfTestDevToolsInternal::OverlayTestState::runGameViewHidesEditorOverlays )
    SW_EDITOR_SELF_TEST( gameView, pointerOriginReachesTheGame, &EditorSelfTestDevToolsInternal::runGameViewPointerOriginReachesTheGame )
} // namespace sw::editor
