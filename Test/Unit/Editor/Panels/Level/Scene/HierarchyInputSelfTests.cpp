/**
 * @file HierarchyInputSelfTests.cpp
 * @brief Hierarchy 창을 흉내 낸 입력(클릭 · 타이핑)과 레이블 자리로 확인하는 에디터 자체 테스트입니다. 검색 입력란 타이핑과 가시성 토글 폭 · 자리가 대상입니다.
 * @details EditorAutomationInput 이 다음 프레임의 ImGui 입력 큐에 넣는다. 플랫폼 백엔드가 프레임마다 실제 커서를 넣을 수 있으므로, 누르기 · 떼기는 그 단계마다 레이블 위로 다시 옮긴 뒤 넣는다.
 */
#include "pch.h"

#include "Core/String/FormatString.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Panels/Level/Scene/HierarchyPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestTags.h"
#include "Unit/Editor/Panels/Level/Scene/HierarchyPanelTestAccess.h"
#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Unit/Editor/Shell/Input/EditorAutomationInputTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( HierarchyInputSelfTests )

    namespace
    {
        struct HierarchyInputSelfTestsInternal
        {
            using PressStep = EditorSelfTestUtil::PressStep;

            // --------------------------------------------------------------------------------------------------
            // input.hierarchySearchTyping: 검색 입력란을 클릭하고 타이핑하면 `tag:` 필터가 걸리고, 없는 이름은 0건 안내를 그린다
            // --------------------------------------------------------------------------------------------------
            struct TypingTestState
            {
                void finishTyping( HierarchyPanel* pHierarchy, GameObjectManager* pManager ) const
                {
                    ImGui::ClearActiveID(); // 검색 입력란의 입력 상태를 놓는다. 다음 테스트의 키가 이리 오지 않게 한다
                    if ( pHierarchy != nullptr )
                        sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                    editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                    GameObject* pObject = ( pManager != nullptr ) ? pManager->findGameObjectByID( _objectID ) : nullptr;
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                }
                static test::TestStep runHierarchySearchTyping( test::TestStepContext& context )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel*    pHierarchy = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<HierarchyPanel>();
                    GameObjectManager* pManager   = editor::EditorSceneUtil::getActiveObjectManager();
                    if ( context.expect( pHierarchy != nullptr && pManager != nullptr, "no hierarchy panel or active scene" ) == false )
                        return test::TestStep::Done;

                    TypingTestState& testState = context.getTestState<TypingTestState>();
                    switch ( testState._phase )
                    {
                        case 0:
                        {
                            GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestTyped" ) );
                            if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                                return test::TestStep::Done;
                            pObject->addTag( "SwSelfTest.Typed"_tag );
                            testState._objectID = pObject->getObjectID();
                            sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                            ++testState._phase;
                            return test::TestStep::Continue; // 패널이 한 번 그려져 레이블이 생기게 한다
                        }
                        case 1:
                        case 5:
                        {
                            // 검색 입력란을 누른다(InputText 는 누를 때 잡힌다). 두 번째(5)는 지운 입력란을 다시 잡는다.
                            const PressStep press = EditorSelfTestUtil::pressOnMark( context, "hierarchy.filter", testState._hoverSteps );
                            if ( press == PressStep::Hovering )
                                return test::TestStep::Continue;
                            if ( press == PressStep::Failed )
                            {
                                testState.finishTyping( pHierarchy, pManager );
                                return test::TestStep::Done;
                            }
                            ++testState._phase;
                            return test::TestStep::Continue;
                        }
                        case 2:
                        case 6:
                        {
                            if ( testState._phase == 2 )
                                testState._pressDiagnosis = describeInputTarget( "hierarchy.filter" );
                            EditorSelfTestUtil::releaseOnMark( "hierarchy.filter" );
                            ++testState._phase;
                            return test::TestStep::Continue;
                        }
                        case 3:
                        {
                            EditorAutomationInput::typeText( "tag:SwSelfTest" );
                            ++testState._phase;
                            return test::TestStep::Continue;
                        }
                        case 4:
                        {
                            // 글자 이벤트가 마우스 이벤트와 같은 프레임에 들어오면 ImGui 가 다음 프레임으로 흘려 보낸다(io.ConfigInputTrickleEventQueue). 그래서 몇 프레임 기다린다.
                            if ( sw::editor::HierarchyPanelTestAccess::getFilterText( *pHierarchy ) != "tag:SwSelfTest" && testState._waitFrames < TypingTestState::kMaxWaitFrames )
                            {
                                ++testState._waitFrames;
                                return test::TestStep::Continue;
                            }
                            testState._waitFrames = 0;
                            // 글자가 들어온 프레임에 패널이 입력란, 트리 순서로 그렸다. 글자가 입력란에 도착했는지, 필터가 프로브를 찾았는지 확인한다.
                            // 실패하면 이유에 누른 뒤와 현재의 입력 대상을 붙인다. 실행 한 번으로 "클릭이 입력란을 못 잡았다" 와 "글자가 안 들어갔다" 를 구분할 수 있다.
                            string what{ "typing did not reach the search field [after press: " };
                            what += testState._pressDiagnosis;
                            what += " | now: ";
                            what += describeInputTarget( "hierarchy.filter" );
                            what += "]";
                            (void)context.expect( sw::editor::HierarchyPanelTestAccess::getFilterText( *pHierarchy ) == "tag:SwSelfTest", what.c_str() );
                            StringBuilder<constant::buffer::kMax256> rootCountWhatBuilder;
                            rootCountWhatBuilder.appendFormat( "the typed tag filter did not find the probe object (visible roots %#)", pHierarchy->getVisibleRootCount() );
                            const string rootCountWhat{ rootCountWhatBuilder.view() };
                            (void)context.expect( pHierarchy->getVisibleRootCount() == 1, rootCountWhat.c_str() );
                            // 지우고 없는 이름을 입력한다. 입력 중인 입력란은 ImGui 가 가진 텍스트를 쓰므로, 먼저 놓고 지운 뒤 다시 누른다.
                            ImGui::ClearActiveID();
                            sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                            ++testState._phase;
                            return test::TestStep::Continue;
                        }
                        case 7:
                        {
                            EditorAutomationInput::typeText( "zzSelfTestNoSuchObject" );
                            ++testState._phase;
                            return test::TestStep::Continue;
                        }
                        default:
                        {
                            if ( sw::editor::HierarchyPanelTestAccess::getFilterText( *pHierarchy ) != "zzSelfTestNoSuchObject" && testState._waitFrames < TypingTestState::kMaxWaitFrames )
                            {
                                ++testState._waitFrames;
                                return test::TestStep::Continue;
                            }
                            (void)context.expect( sw::editor::HierarchyPanelTestAccess::getFilterText( *pHierarchy ) == "zzSelfTestNoSuchObject", "the second typing did not reach the search field" );
                            (void)context.expect( pHierarchy->getVisibleRootCount() == 0, "a name that matches nothing still shows roots" );
                            (void)context.expect( EditorWidgets::wasFilteredNoResultHintDrawnRecently(), "zero matches did not draw the no-result hint" );
                            testState.finishTyping( pHierarchy, pManager );
                            return test::TestStep::Done;
                        }
                    }
                }

            private:
                string _pressDiagnosis{}; ///< 누른 프레임 뒤의 입력 대상(`describeInputTarget`). 실패 이유에 붙인다
                uint64 _objectID{ 0 };
                uint32 _phase{ 0 };      ///< 현재 단계. 프레임 번호가 아니며, 글자를 기다리는 동안 머문다
                uint32 _hoverSteps{ 0 }; ///< 입력란 조준에 쓴 프레임 수(`pressOnMark`)
                uint32 _waitFrames{ 0 }; ///< 글자가 입력란에 도착하기를 기다린 프레임 수

                /** @brief 글자가 입력란에 도착하기를 기다리는 최대 프레임 수입니다. */
                static constexpr uint32 kMaxWaitFrames = 8;
            };

            /**
             * @brief 글자가 어디로 가는지 구분하는 상태 한 줄을 만듭니다. 활성 위젯, 레이블 위젯, 호버 위젯, 호버 창, 글자 입력 요구를 담습니다.
             * @details 활성 위젯이 레이블 위젯과 같은데 글자가 도착하지 않으면 글자 주입 경로가 문제이고, 다르면 클릭이 입력란을 잡지 못한 것이다. 호버 창이 다른 창이면
             *          그 창이 가로챈 것이다. 도킹 구분선이나 처음부터 열려 있던 떠 있는 창이 그 예다.
             */
            static string describeInputTarget( const utf8* pMarkKey )
            {
                const ImGuiContext&                     imguiContext = *ImGui::GetCurrentContext();
                EditorAutomationTag                    mark{};
                const bool                              bHasMark       = EditorAutomationTags::tryGet( pMarkKey, mark );
                const ImGuiWindow*                      pHoveredWindow = imguiContext.HoveredWindow;
                fixed_string<constant::buffer::kMax512> text;
                formatTruncated( text, "active=%# field=%# hoveredID=%# hoveredWindow=%# wantTextInput=%#",
                              static_cast<uint32>( imguiContext.ActiveId ), bHasMark ? mark._itemID : 0u, static_cast<uint32>( imguiContext.HoveredId ),
                              pHoveredWindow != nullptr && pHoveredWindow->Name != nullptr ? pHoveredWindow->Name : "(none)",
                              ImGui::GetIO().WantTextInput ? 1 : 0 );
                return text.toString();
            }

            // --------------------------------------------------------------------------------------------------
            // hierarchy.visibilityToggleFits: Hierarchy 가시성 토글이 아이콘을 담을 수 있다. 폭이 글꼴과 DPI 배율을 따른다
            // --------------------------------------------------------------------------------------------------
            /** @brief 이 테스트가 만든 오브젝트입니다. */
            struct ToggleTestState
            {
                static test::TestStep runVisibilityToggleFits( test::TestStepContext& context )
                {
                    GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel* pHierarchy = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<HierarchyPanel>();
                    uint64&         objectID   = context.getTestState<ToggleTestState>()._objectID;
                    const uint32    stepIndex  = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        // 행이 하나는 있어야 토글이 그려진다. 빈 씬에서도 실행되도록 하나 만들고, 앞 테스트가 남긴 검색어를 지운다. 걸러지면 행이 없다.
                        if ( pHierarchy != nullptr )
                            sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                        GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestToggle" ) );
                        if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                            return test::TestStep::Done;
                        objectID = pObject->getObjectID();
                        return test::TestStep::Continue;
                    }

                    // 앞 테스트가 연 창이 Hierarchy 를 가렸을 수 있으므로 몇 프레임은 레이블을 기다린다.
                    constexpr uint32     kMaxMarkWaitStep = 10;
                    EditorAutomationTag mark{};
                    const bool           bMarked = EditorAutomationTags::tryGet( "hierarchy.activeToggle", mark );
                    if ( bMarked == false && stepIndex < kMaxMarkWaitStep )
                    {
                        ImGuiWindow* pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( HierarchyPanel::kPanelTitle ).c_str() );
                        if ( pWindow != nullptr )
                            ImGui::FocusWindow( pWindow );
                        return test::TestStep::Continue;
                    }
                    if ( context.expect( bMarked, "the hierarchy visibility toggle left no mark" ) )
                    {
                        const float32                            width     = mark._max._x - mark._min._x;
                        const float32                            height    = mark._max._y - mark._min._y;
                        const float32                            iconWidth = ImGui::CalcTextSize( SW_EDITOR_ICON( "EyeSlash" ) ).x;
                        string                                   what{ "the visibility toggle (" };
                        StringBuilder<constant::buffer::kMax256> whatPart;
                        whatPart.appendFormat( "%# px) is narrower than its icon (%# px)", width, iconWidth );
                        what += whatPart.c_str();
                        (void)context.expect( width >= iconWidth, what.c_str() );
                        (void)context.expect( width + 0.5f >= height, "the visibility toggle is not square - it does not follow the frame height" );
                    }
                    GameObject* pObject = pManager->findGameObjectByID( objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // --------------------------------------------------------------------------------------------------
            // hierarchy.selectedRowLeavesTheToggleVisible: 선택한 행의 선택 배경과 클릭 영역이 가시성 토글을 덮지 않는다
            // --------------------------------------------------------------------------------------------------
            /** @brief 이 테스트가 만든 오브젝트입니다. */
            struct RowTestState
            {
                static test::TestStep runSelectedRowLeavesTheToggleVisible( test::TestStepContext& context )
                {
                    constexpr const utf8* kRowTestObjectName = "EditorSelfTestRowProbe";
                    constexpr uint32      kMaxMarkWaitStep   = 10;
                    GameObjectManager*    pManager           = editor::EditorSceneUtil::getActiveObjectManager();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel* pHierarchy = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<HierarchyPanel>();
                    uint64&         objectID   = context.getTestState<RowTestState>()._objectID;
                    const uint32    stepIndex  = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        if ( pHierarchy != nullptr )
                            sw::editor::HierarchyPanelTestAccess::setFilterText( *pHierarchy, "" );
                        GameObject* pObject = pManager->createGameObject( hashed_string( kRowTestObjectName ) );
                        if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                            return test::TestStep::Done;
                        objectID = pObject->getObjectID();
                        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pObject );
                        return test::TestStep::Continue;
                    }

                    EditorAutomationTag                    row{};
                    EditorAutomationTag                    toggle{};
                    fixed_string<constant::buffer::kMax128> rowKey;
                    formatTruncated( rowKey, "hierarchy.row.%#", kRowTestObjectName );
                    fixed_string<constant::buffer::kMax128> toggleKey;
                    formatTruncated( toggleKey, "hierarchy.toggle.%#", kRowTestObjectName );
                    const bool bMarked = EditorAutomationTags::tryGet( rowKey, row ) && EditorAutomationTags::tryGet( toggleKey, toggle );
                    if ( bMarked == false && stepIndex < kMaxMarkWaitStep )
                        return test::TestStep::Continue;
                    if ( context.expect( bMarked, "the probe row or its toggle left no mark" ) )
                    {
                        string                                   what{ "the selected row starts at x " };
                        StringBuilder<constant::buffer::kMax256> whatPart;
                        whatPart.appendFormat( "%#, over the toggle that ends at x %#", row._min._x, toggle._max._x );
                        what += whatPart.c_str();
                        (void)context.expect( toggle._max._x <= row._min._x + 0.5f, what.c_str() );
                    }
                    editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                    GameObject* pObject = pManager->findGameObjectByID( objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };
        };
    } // namespace

    SW_EDITOR_SELF_TEST( input, hierarchySearchTyping, &HierarchyInputSelfTestsInternal::TypingTestState::runHierarchySearchTyping )
    SW_EDITOR_SELF_TEST( hierarchy, visibilityToggleFits, &HierarchyInputSelfTestsInternal::ToggleTestState::runVisibilityToggleFits )
    SW_EDITOR_SELF_TEST( hierarchy, selectedRowLeavesTheToggleVisible, &HierarchyInputSelfTestsInternal::RowTestState::runSelectedRowLeavesTheToggleVisible )

    SW_TEST_FILE_END()
} // namespace sw::editor
