#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/Level/Scene/HierarchyPanel.h"
#include "Editor/Panels/Level/Scene/SceneViewPanel.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"

#include "Framework/TestTags.h"
#include "Unit/Editor/Panels/Level/Scene/HierarchyPanelTestAccess.h"
#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( SceneSelfTests )

    namespace
    {

        struct SceneSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // dock.followsWindowSize: 창을 키우고 줄여도 메인 뷰포트가 클라이언트 크기를 따르고, 도크 노드가 화면 안에서 창에 대한 비율을 유지하는지 확인한다.
            // ImGui 는 중앙 노드 옆 노드에 마지막 픽셀 크기(SizeRef)를 그대로 준다. 맞추지 않으면 창을 줄일 때 옆 노드는 그대로이고 게임 뷰 쪽이 32 px 로 눌린다.
            // 게임 뷰 위의 Transform 바는 게임 뷰의 뷰포트 안에 남아야 한다. 넘치면 멀티 뷰포트가 OS 창으로 분리한다. 에디터 창은 최소 크기 밑으로 줄지 않는다.
            // ------------------------------------------------------------------------------
            struct DockResizeTestState
            {
                /**
                 * @brief 이번 프레임의 메인 뷰포트와 도크 노드를 검사합니다.
                 * @param bCompareShare false 이면 노드마다 창에 대한 비율을 기준으로 기록하고, true 이면 기록해 둔 기준과 비교합니다.
                 */
                static void expectDockFitsViewport( test::TestStepContext& context, const GenericWindow& window, bool bCompareShare )
                {
                    constexpr float32 kPixelTolerance = 1.0f;
                    constexpr float32 kShareTolerance = 0.03f;

                    const ImGuiViewport* pMain = ImGui::GetMainViewport();
                    (void)context.expect( EditorSelfTestUtil::isNear( pMain->Size.x, static_cast<float32>( window.getWidth() ), kPixelTolerance ) &&
                                              EditorSelfTestUtil::isNear( pMain->Size.y, static_cast<float32>( window.getHeight() ), kPixelTolerance ),
                                          "the main viewport does not match the window client size" );

                    const ImGuiDockNode* pRoot = EditorDockLayout::findMainDockspace();
                    const bool           bRootHasSize = pRoot != nullptr && pRoot->Size.x > 0.0f && pRoot->Size.y > 0.0f;
                    if ( context.expect( bRootHasSize, "no main dockspace" ) == false )
                        return;

                    vector<const ImGuiDockNode*> listLeaf;
                    EditorDockLayout::collectVisibleLeaves( pRoot, listLeaf );
                    DockResizeTestState& testState = context.getTestState<DockResizeTestState>();
                    const ImVec2         workMax{ pMain->WorkPos.x + pMain->WorkSize.x, pMain->WorkPos.y + pMain->WorkSize.y };
                    for ( const ImGuiDockNode* pLeaf : listLeaf )
                    {
                        const bool bInside = pLeaf->Pos.x >= pMain->WorkPos.x - kPixelTolerance && pLeaf->Pos.y >= pMain->WorkPos.y - kPixelTolerance &&
                                             pLeaf->Pos.x + pLeaf->Size.x <= workMax.x + kPixelTolerance && pLeaf->Pos.y + pLeaf->Size.y <= workMax.y + kPixelTolerance;
                        (void)context.expect( bInside, "a dock node lies outside the main viewport" );

                        const float32 shareX = pLeaf->Size.x / pRoot->Size.x;
                        const float32 shareY = pLeaf->Size.y / pRoot->Size.y;
                        if ( bCompareShare == false )
                        {
                            testState._listShare.push_back( DockResizeTestState::NodeShare{ pLeaf->ID, shareX, shareY } );
                            continue;
                        }
                        for ( const DockResizeTestState::NodeShare& share : testState._listShare )
                        {
                            if ( share._id != pLeaf->ID )
                                continue;
                            (void)context.expect( EditorSelfTestUtil::isNear( share._shareX, shareX, kShareTolerance ) && EditorSelfTestUtil::isNear( share._shareY, shareY, kShareTolerance ),
                                                  "a dock node did not keep its share of the window - side panels kept their pixel size" );
                        }
                    }
                }
                static test::TestStep runDockFollowsWindowSize( test::TestStepContext& context )
                {
                    constexpr uint32 kMaxStabilitySteps = 60; // 크기 바꾸기가 닿기를 기다리는 시한(단계)
                    constexpr uint32 kWideWidth         = 1600;
                    constexpr uint32 kWideHeight        = 900;
                    constexpr uint32 kNarrowWidth       = 640; // 에디터 최소 크기보다 작다. 창은 최소 크기에서 멈춰야 한다
                    constexpr uint32 kNarrowHeight      = 360;

                    const MainWindowSubsystem* const pWindowHost = editor::EditorSubsystem::findSubsystem<MainWindowSubsystem>();
                    GenericWindow* pWindow = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                    if ( context.expect( pWindow != nullptr, "no active window" ) == false )
                        return test::TestStep::Done;

                    DockResizeTestState& testState     = context.getTestState<DockResizeTestState>();
                    const uint32         stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        testState._originalWidth  = pWindow->getWidth();
                        testState._originalHeight = pWindow->getHeight();
                        (void)context.expect( pWindow->setDisplayMode( WindowDisplayMode::Windowed, kWideWidth, kWideHeight ), "this platform cannot resize the window" );
                        return test::TestStep::Continue;
                    }
                    // 단계마다 크기 바꾸기가 다 닿을 때까지 기다린다(프레임 수를 어림하지 않는다). 시한을 넘기면 실패로 적고 다음 단계로 간다.
                    if ( isWindowSizeApplied( *pWindow ) == false && stepIndex - testState._phaseStartStep < kMaxStabilitySteps )
                        return test::TestStep::Continue;
                    (void)context.expect( isWindowSizeApplied( *pWindow ), "the window size did not reach the editor viewport and dockspace" );
                    testState._phaseStartStep = stepIndex;
                    ++testState._phase;
                    if ( testState._phase == 1 )
                    {
                        expectDockFitsViewport( context, *pWindow, false );
                        (void)pWindow->setDisplayMode( WindowDisplayMode::Windowed, kNarrowWidth, kNarrowHeight );
                        return test::TestStep::Continue;
                    }
                    if ( testState._phase == 2 )
                    {
                        expectDockFitsViewport( context, *pWindow, true );
                        expectTransformBarStaysInSceneView( context );
                        const uint32 minWidth  = pWindow->getMinimumClientWidth();
                        const uint32 minHeight = pWindow->getMinimumClientHeight();
                        (void)context.expect( minWidth > 0 && minHeight > 0, "the editor window has no minimum size" );
                        (void)context.expect( pWindow->getWidth() >= minWidth && pWindow->getHeight() >= minHeight, "the window shrank below the editor minimum size" );
                        (void)pWindow->setDisplayMode( WindowDisplayMode::Windowed, testState._originalWidth, testState._originalHeight );
                        return test::TestStep::Continue;
                    }

                    expectDockFitsViewport( context, *pWindow, true ); // 원래 크기로 돌려도 비율이 그대로여야 한다
                    return test::TestStep::Done;
                }

            private:
                struct NodeShare
                {
                    ImGuiID _id{ 0 };
                    float32 _shareX{ 0.0f };
                    float32 _shareY{ 0.0f };
                };
                vector<NodeShare> _listShare;
                uint32            _originalWidth{ 0 };
                uint32            _originalHeight{ 0 };
                uint32            _phase{ 0 };          ///< 0 = 넓게 요청, 1 = 넓은 크기 확인 뒤 좁게, 2 = 좁은 크기 확인 뒤 되돌림, 3 = 원래 크기 확인
                uint32            _phaseStartStep{ 0 }; ///< 지금 단계를 시작한 단계 번호(자리 잡기 시한을 센다)
            };

            /**
             * @brief 창 크기 바꾸기가 에디터에 다 닿았으면 true 입니다 — 주 뷰포트 크기가 창 클라이언트 크기와 같고 주 도크스페이스가 그 크기로 갱신됐다.
             * @details 크기 통보 → 다음 NewFrame 의 DisplaySize → 도크 갱신 순서로 반영된다. 예전에는 단계마다 3 프레임을 어림해 기다렸다.
             */
            static bool isWindowSizeApplied( const GenericWindow& window )
            {
                const ImGuiViewport* pMain  = ImGui::GetMainViewport();
                const ImGuiDockNode* pRoot  = EditorDockLayout::findMainDockspace();
                const float32        width  = static_cast<float32>( window.getWidth() );
                const float32        height = static_cast<float32>( window.getHeight() );
                return pRoot != nullptr && EditorSelfTestUtil::isNear( pMain->Size.x, width, 1.0f ) && EditorSelfTestUtil::isNear( pMain->Size.y, height, 1.0f ) && EditorSelfTestUtil::isNear( pRoot->Size.x, pMain->WorkSize.x, 1.0f ) &&
                       EditorSelfTestUtil::isNear( pRoot->Size.y, pMain->WorkSize.y, 1.0f );
            }

            static void expectTransformBarStaysInSceneView( test::TestStepContext& context )
            {
                constexpr float32  kPixelTolerance       = 1.0f;
                const ImGuiWindow* pSceneView            = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( SceneViewPanel::kPanelTitle ).c_str() );
                const ImGuiWindow* pBar                  = ImGui::FindWindowByName( "##EditorTransformBar" );
                const bool         bTransformBarNotDrawn = pSceneView == nullptr || pBar == nullptr || pBar->Active == false;
                if ( bTransformBarNotDrawn )
                    return; // 이번 프레임에 바를 그리지 않았다. 씬 뷰가 가려졌기 때문이다
                (void)context.expect( pBar->Viewport == pSceneView->Viewport, "the transform bar left the scene view's viewport (it became its own OS window)" );
                (void)context.expect( pBar->Pos.x >= pSceneView->Pos.x - kPixelTolerance &&
                                          pBar->Pos.x + pBar->Size.x <= pSceneView->Pos.x + pSceneView->Size.x + kPixelTolerance,
                                      "the transform bar is wider than the scene view" );
            }

            // ------------------------------------------------------------------------------
            // hierarchy.tagFilter: Hierarchy 의 `tag:` 필터가 태그 계층과 대소문자 규칙을 따라 오브젝트를 찾는지 확인한다
            // ------------------------------------------------------------------------------
            struct HierarchyTestState
            {
                static test::TestStep runHierarchyTagFilter( test::TestStepContext& context )
                {
                    // 단계마다 넣을 필터와, 그 필터를 넣은 앞 단계에서 그린 프레임에 보여야 할 루트 수다.
                    struct FilterCase
                    {
                        const utf8* _pFilter;
                        uint32      _expectedRootCount;
                    };
                    constexpr FilterCase kArrFilterCase[] = {
                        {        "tag:SwSelfTest", 1}, // 부모 태그로 자식 태그를 찾는다
                        {  "tag:swselftest.child", 1}, // 대소문자를 가리지 않는다
                        {"tag:SwSelfTest.Missing", 0}, // 없는 태그
                    };
                    constexpr uint32 kCaseCount = static_cast<uint32>( sizeof( kArrFilterCase ) / sizeof( kArrFilterCase[0] ) );

                    HierarchyTestState& testState = context.getTestState<HierarchyTestState>();
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel* pHierarchy = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<HierarchyPanel>();
                    if ( context.expect( pHierarchy != nullptr, "no hierarchy panel" ) == false )
                        return test::TestStep::Done;

                    const uint32 stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        GameObjectManager* pManager = EditorSelfTestUtil::getActiveManager( context );
                        if ( pManager == nullptr )
                            return test::TestStep::Done;
                        GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestTagged" ) );
                        if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                            return test::TestStep::Done;
                        pObject->addTag( "SwSelfTest.Child"_tag );
                        testState._objectID = pObject->getObjectID();
                    }
                    else
                    {
                        const FilterCase& previous = kArrFilterCase[stepIndex - 1];
                        string            what{ "unexpected number of roots for " };
                        what += previous._pFilter;
                        (void)context.expect( pHierarchy->getVisibleRootCount() == previous._expectedRootCount, what.c_str() );
                    }

                    if ( stepIndex < kCaseCount )
                    {
                        sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, kArrFilterCase[stepIndex]._pFilter );
                        return test::TestStep::Continue;
                    }

                    sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                    EditorSelfTestUtil::destroyProbeObject( testState._objectID );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // hierarchy.offscreenRootsKeepTheirPlace: 화면 밖의 접힌 루트를 빈 공간으로 대체해도 스크롤 길이가 같고, 맨 아래로 내리면 마지막 루트가 그려지는지 확인한다
            // ------------------------------------------------------------------------------
            struct OffscreenRowTestState
            {
                static test::TestStep runHierarchyOffscreenRootsKeepTheirPlace( test::TestStepContext& context )
                {
                    constexpr uint32 kRootCount = 300;

                    OffscreenRowTestState& testState = context.getTestState<OffscreenRowTestState>();
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel*    pHierarchy = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<HierarchyPanel>();
                    GameObjectManager* pManager   = editor::EditorSceneUtil::getActiveObjectManager();
                    if ( context.expect( pHierarchy != nullptr && pManager != nullptr, "no hierarchy panel or active scene" ) == false )
                        return test::TestStep::Done;

                    const uint32 stepIndex = context.getStepIndex();
                    ImGuiWindow* pTree     = findHierarchyTreeWindow();
                    bool         bDone     = false;
                    switch ( stepIndex )
                    {
                        case 0:
                        {
                            sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                            for ( uint32 rowIndex = 0; rowIndex < kRootCount; ++rowIndex )
                            {
                                GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestRow" ) );
                                if ( pObject != nullptr )
                                    testState._listObjectID.push_back( pObject->getObjectID() );
                            }
                            (void)context.expect( testState._listObjectID.size() == kRootCount, "could not create the probe rows" );
                            return test::TestStep::Continue;
                        }
                        case 1:
                        {
                            return test::TestStep::Continue; // 행이 모두 그려진(빈 공간 포함) 크기로 스크롤 길이가 정해지게 한다
                        }
                        case 2:
                        {
                            if ( context.expect( pTree != nullptr, "the hierarchy tree region was not found" ) == false )
                            {
                                bDone = true;
                                break;
                            }
                            (void)context.expect( sw::editor::HierarchyPanelTestAccess::getDrawnRootCount( *pHierarchy ) < pHierarchy->getVisibleRootCount(), "offscreen roots were drawn anyway" );
                            testState._scrollMaxWithSkip = pTree->ScrollMax.y;
                            HierarchyPanelTestAccess::setOffscreenRowSkip( *pHierarchy, false );
                            return test::TestStep::Continue;
                        }
                        case 3:
                        {
                            return test::TestStep::Continue;
                        }
                        case 4:
                        {
                            // 빈 공간의 높이가 그린 행의 높이와 같아야 스크롤 길이가 같다. 다르면 스크롤이 튄다.
                            if ( pTree != nullptr )
                                (void)context.expect( EditorSelfTestUtil::isNear( pTree->ScrollMax.y, testState._scrollMaxWithSkip, 0.5f ), "skipped rows changed the scroll length" );
                            HierarchyPanelTestAccess::setOffscreenRowSkip( *pHierarchy, true );
                            if ( pTree != nullptr )
                                ImGui::SetScrollY( pTree, pTree->ScrollMax.y ); // 맨 아래로 내린다. 다음 프레임에 반영된다
                            return test::TestStep::Continue;
                        }
                        case 5:
                        {
                            return test::TestStep::Continue;
                        }
                        default:
                        {
                            (void)context.expect( testState._listObjectID.empty() == false && sw::editor::HierarchyPanelTestAccess::getLastDrawnRootID( *pHierarchy ) == testState._listObjectID.back(),
                                                  "scrolled to the bottom, the last root was not drawn" );
                            (void)context.expect( sw::editor::HierarchyPanelTestAccess::getDrawnRootCount( *pHierarchy ) < pHierarchy->getVisibleRootCount(), "offscreen roots were drawn at the bottom" );
                            bDone = true;
                            break;
                        }
                    }
                    if ( bDone == false )
                        return test::TestStep::Continue;
                    HierarchyPanelTestAccess::setOffscreenRowSkip( *pHierarchy, true );
                    if ( pTree != nullptr )
                        ImGui::SetScrollY( pTree, 0.0f );
                    for ( const uint64 objectID : testState._listObjectID )
                    {
                        EditorSelfTestUtil::destroyProbeObject( objectID );
                    }
                    return test::TestStep::Done;
                }

            private:
                vector<uint64> _listObjectID;
                float32        _scrollMaxWithSkip{ 0.0f };
            };

            /** @brief Hierarchy 트리 영역(자식 창 "##HierarchyTree")을 찾습니다. 없으면 nullptr 입니다. */
            static ImGuiWindow* findHierarchyTreeWindow()
            {
                const ImGuiContext* pImGui = ImGui::GetCurrentContext();
                if ( pImGui == nullptr )
                    return nullptr;
                for ( ImGuiWindow* pWindow : pImGui->Windows )
                {
                    const bool bHierarchyTreeWindow = pWindow != nullptr && pWindow->Name != nullptr && StringUtil::contains( pWindow->Name, "HierarchyTree" );
                    if ( bHierarchyTreeWindow )
                        return pWindow;
                }
                return nullptr;
            }

            // ------------------------------------------------------------------------------
            // sceneView.resizeEveryFrame: 씬 뷰 렌더 타깃을 프레임마다 다른 크기로 다시 만든다. 패널을 닫아도 두 뷰가 모두 안 보이면 씬 뷰 렌더 타깃에 그린다.
            // 해제한 ImGui 텍스처와 렌더 타깃은 그것을 그렸을 수 있는 마지막 프레임의 GPU 작업이 끝난 뒤에 해제해야 한다. 어기면 Vulkan 검증 레이어가
            // "사용 중인 디스크립터 세트 해제" 를 Error 로 남기고, 시나리오 로그 게이트가 그 줄로 진다(`self_tests_gpu.scenario.xml` 이 Vulkan 에서도 돈다).
            // ------------------------------------------------------------------------------
            /** @brief 앞 단계가 보낸 씬 뷰 크기입니다(명령은 다음 UI 프레임의 타깃 값에 보인다). */
            struct SentSize
            {
                uint32 _width{ 0 };
                uint32 _height{ 0 };
            };

            static test::TestStep runSceneViewResizeEveryFrame( test::TestStepContext& context )
            {
                constexpr const utf8* kSceneViewPanelID = SceneViewPanel::kPanelID;
                // 놓인 텍스처는 패킷 큐와 GPU 인플라이트가 다 지난 뒤 해제된다. 그 창을 두 번 넘겨 해제 뒤 다시 만든 텍스처의 해제까지 본다.
                // 더 돌려도 같은 길을 되풀이할 뿐이다(옛 90 프레임은 프레임당 100 ms 남짓의 에디터 자체 테스트에서 9 초를 썼다).
                constexpr uint32 kResizeFrameCount = 2u * ( constant::render::kMaxFrameCountInFlight + constant::render::kRenderFrameQueueDepth ) + 2u;

                // 씬 뷰 패널은 닫아 둔다. 패널은 그리기 전에 자기 크기로 다시 맞추므로, 열어 두면 이 테스트가 바꾼 크기를 되돌리면서 이미 그린 텍스처를
                // 같은 프레임에 해제한다. 패널은 다음 프레임에 닫히므로 첫 단계는 닫기만 한다.
                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kSceneViewPanelID, false );
                    return test::TestStep::Continue;
                }
                if ( stepIndex > kResizeFrameCount )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kSceneViewPanelID, true );
                    return test::TestStep::Done;
                }

                // 패널과 같은 길로 크기를 보낸 뒤(명령 — 게임 스레드가 이 UI 프레임 뒤에 적용한다) 이 프레임이 받은 텍스처를 그린다. 이 프레임에 놓인 텍스처는 앞 프레임의 스냅샷만 그렸다.
                const uint32 width  = 256u + ( stepIndex % 2u ) * 64u;
                const uint32 height = 144u + ( stepIndex % 2u ) * 36u;
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitViewTarget( EditorViewType::Scene, width, height ) );
                const EditorRenderViewSubsystem::ViewTargetState& view = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewType::Scene );
                // 렌더 텍스처는 엔진이 렌더 쪽에서 만든다 — 요청한 크기는 다음 UI 프레임의 타깃 값에 보이고, 텍스처는 올라간 프레임부터 그린다(언리얼 `ResizeTarget` 과 같다).
                // 이 테스트가 지키는 것은 그리던 텍스처를 매 프레임 놓아도 안전하다는 것이다(놓기는 그리기 해제 큐가 그 프레임 뒤로 미룬다).
                SentSize& sent = context.getTestState<SentSize>();
                if ( sent._width != 0 )
                    (void)context.expect( view._requestedWidth == sent._width && view._requestedHeight == sent._height, "the scene view target was not requested at the size sent last frame" );
                sent._width  = width;
                sent._height = height;

                EditorSelfTestUtil::beginProbeWindow();
                if ( view._pTextureID != nullptr )
                    EditorWidgets::image( view._pTextureID, EditorSize::measured( static_cast<float32>( width ) * 0.5f, static_cast<float32>( height ) * 0.5f ) );
                ImGui::End();
                return test::TestStep::Continue;
            }

            // ------------------------------------------------------------------------------
            // sceneView.lastSampledViewIsRenderTarget: UI 가 프레임의 마지막에 읽은 뷰 타깃을 다음 프레임이 맨 먼저 렌더 타깃으로 건다.
            // 마지막 드로우의 SRV 칸이 프레임을 넘어 남으면 DX11 이 RHI.ValidationHazard("still bound on input")를 남기고, 시나리오 로그 게이트가 그 줄로 진다.
            // 전경 그리기 목록은 모든 창 뒤에 그려진다. 창 순서와 글꼴 아틀라스에 따라 가끔만 생기던 순서를 매 프레임 만든다.
            // ------------------------------------------------------------------------------
            /** @brief 뷰 타깃을 마지막에 그린 프레임 수입니다. */
            struct SampledViewTestState
            {
                uint32 _drawnFrameCount{ 0 };
            };

            static test::TestStep runLastSampledViewIsRenderTarget( test::TestStepContext& context )
            {
                constexpr uint32  kStepCount = 8;
                constexpr float32 kImageSize = 64.0f;

                SampledViewTestState& testState = context.getTestState<SampledViewTestState>();
                const uint32          stepIndex = context.getStepIndex();
                if ( stepIndex == kStepCount )
                {
                    (void)context.expect( testState._drawnFrameCount > 0, "no view target was drawn last in the UI frame" );
                    return test::TestStep::Done;
                }

                // 두 뷰가 함께 그려지면 먼저 지우는 쪽이 어느 것인지 정하지 않고 번갈아 읽는다.
                const EditorViewType preferred = stepIndex % 2u == 0 ? EditorViewType::Scene : EditorViewType::Game;
                const EditorViewType other     = stepIndex % 2u == 0 ? EditorViewType::Game : EditorViewType::Scene;
                const EditorViewType type      = EditorViewSurface::isViewRequested( preferred ) ? preferred : other;
                void* const          pTexture  = EditorViewSurface::getTextureID( type );
                if ( EditorViewSurface::isViewRequested( type ) && pTexture != nullptr )
                {
                    const ImVec2 position = ImGui::GetMainViewport()->Pos;
                    ImGui::GetForegroundDrawList( ImGui::GetMainViewport() )->AddImage( reinterpret_cast<ImTextureID>( pTexture ), position, ImVec2{ position.x + kImageSize, position.y + kImageSize } );
                    ++testState._drawnFrameCount;
                }
                return test::TestStep::Continue;
            }

            // ------------------------------------------------------------------------------
            // sceneView.overlaysStayInsideTheCanvas: 씬 뷰의 격자와 시각화 선은 캔버스(씬 뷰 이미지) 사각형으로 잘린다.
            // 창 그리기 목록에 자르지 않고 그리면 카메라 절두체 선이 탭과 툴바 위까지 뻗는다. 이미지 명령 뒤에 캔버스와 같은 ClipRect 의 명령이 있어야
            // 한다. 격자는 기본으로 켜져 있다.
            // ------------------------------------------------------------------------------
            /** @brief @p pDrawList 에서 텍스처가 @p textureID 인 명령의 순번과 그 정점이 덮는 사각형을 찾습니다. 없으면 false 입니다. */
            [[nodiscard]] static bool findImageCommand( const ImDrawList* pDrawList, ImTextureID textureID, int32& outCommandIndex, ImVec4& outRect )
            {
                for ( int32 commandIndex = 0; commandIndex < pDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    const ImDrawCmd& command = pDrawList->CmdBuffer[commandIndex];
                    if ( command.ElemCount == 0 || command.GetTexID() != textureID )
                        continue;
                    ImVec4 rect{ MathUtil::kMaxFloat, MathUtil::kMaxFloat, -MathUtil::kMaxFloat, -MathUtil::kMaxFloat };
                    for ( uint32 elementIndex = 0; elementIndex < command.ElemCount; ++elementIndex )
                    {
                        const ImDrawIdx  vertexIndex = pDrawList->IdxBuffer[static_cast<int32>( command.IdxOffset + elementIndex )];
                        const ImDrawVert vertex      = pDrawList->VtxBuffer[static_cast<int32>( command.VtxOffset + vertexIndex )];
                        rect.x                       = MathUtil::min( rect.x, vertex.pos.x );
                        rect.y                       = MathUtil::min( rect.y, vertex.pos.y );
                        rect.z                       = MathUtil::max( rect.z, vertex.pos.x );
                        rect.w                       = MathUtil::max( rect.w, vertex.pos.y );
                    }
                    outCommandIndex = commandIndex;
                    outRect         = rect;
                    return true;
                }
                return false;
            }

            static test::TestStep runOverlaysStayInsideTheCanvas( test::TestStepContext& context )
            {
                constexpr const utf8* kSceneViewTitle  = SceneViewPanel::kPanelTitle;
                constexpr uint32      kMaxStepCount    = 30;
                constexpr float32     kRectTolerancePx = 1.0f;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( kSceneViewTitle ).c_str() ); // 가운데 탭이 게임 뷰나 다른 도구로 가려져 있으면 씬 뷰가 그려지지 않는다
                    return test::TestStep::Continue;
                }

                const EditorRenderViewSubsystem::ViewTargetState& view         = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewType::Scene );
                const ImTextureID            textureID    = reinterpret_cast<ImTextureID>( view._pTextureID );
                const ImGuiContext&          imguiContext = *ImGui::GetCurrentContext();
                int32                        imageCommandIndex{ constant::InvalidIndex::kInt32 };
                ImVec4                       canvasRect{};
                const ImDrawList*            pCanvasDrawList{ nullptr };
                const ImGuiWindow*           pSceneViewWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( kSceneViewTitle ).c_str() );
                for ( const ImGuiWindow* pWindow : imguiContext.Windows )
                {
                    const bool bInSceneView          = pWindow != nullptr && pSceneViewWindow != nullptr && pWindow->RootWindow == pSceneViewWindow && pWindow->LastFrameActive == imguiContext.FrameCount;
                    const bool bSceneViewCanvasFound = bInSceneView && view._pTextureID != nullptr && findImageCommand( pWindow->DrawList, textureID, imageCommandIndex, canvasRect );
                    if ( bSceneViewCanvasFound )
                    {
                        pCanvasDrawList = pWindow->DrawList;
                        break;
                    }
                }
                if ( pCanvasDrawList == nullptr )
                {
                    if ( stepIndex < kMaxStepCount )
                        return test::TestStep::Continue;
                    (void)context.expect( false, "the scene view image was not drawn" );
                    return test::TestStep::Done;
                }

                // 이미지 다음 명령이 오버레이(격자부터)다. 캔버스와 같은 사각형으로 잘려 있어야 한다.
                bool bFoundCanvasClip{ false };
                for ( int32 commandIndex = imageCommandIndex + 1; commandIndex < pCanvasDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    const ImVec4& clip  = pCanvasDrawList->CmdBuffer[commandIndex].ClipRect;
                    const bool    bSame = MathUtil::abs( clip.x - canvasRect.x ) <= kRectTolerancePx && MathUtil::abs( clip.y - canvasRect.y ) <= kRectTolerancePx &&
                                       MathUtil::abs( clip.z - canvasRect.z ) <= kRectTolerancePx && MathUtil::abs( clip.w - canvasRect.w ) <= kRectTolerancePx;
                    bFoundCanvasClip = bFoundCanvasClip || bSame;
                }
                (void)context.expect( bFoundCanvasClip, "the viewport overlays are not clipped to the scene view canvas" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( SceneSelfTests )

    SW_TEST_CASE_STEPPED( dock, followsWindowSize, ._pTags = EditorSelfTestCase::kEveryBackendTags )
    {
        return SceneSelfTestsInternal::DockResizeTestState::runDockFollowsWindowSize( context );
    }
    SW_EDITOR_SELF_TEST( hierarchy, tagFilter, &SceneSelfTestsInternal::HierarchyTestState::runHierarchyTagFilter )
    SW_EDITOR_SELF_TEST( hierarchy, offscreenRootsKeepTheirPlace, &SceneSelfTestsInternal::OffscreenRowTestState::runHierarchyOffscreenRootsKeepTheirPlace )
    SW_TEST_CASE_STEPPED( sceneView, resizeEveryFrame, ._pTags = EditorSelfTestCase::kEveryBackendTags )
    {
        return SceneSelfTestsInternal::runSceneViewResizeEveryFrame( context );
    }
    SW_TEST_CASE_STEPPED( sceneView, lastSampledViewIsRenderTarget, ._pTags = EditorSelfTestCase::kEveryBackendTags )
    {
        return SceneSelfTestsInternal::runLastSampledViewIsRenderTarget( context );
    }
    SW_EDITOR_SELF_TEST( sceneView, overlaysStayInsideTheCanvas, &SceneSelfTestsInternal::runOverlaysStayInsideTheCanvas )

    SW_TEST_FILE_END()
} // namespace sw::editor
