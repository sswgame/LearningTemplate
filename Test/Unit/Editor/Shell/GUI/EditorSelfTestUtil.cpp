#include "pch.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"

#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestStepContext.h"
#include "Unit/Editor/Shell/Input/EditorAutomationInputTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    void EditorSelfTestUtil::beginProbeWindow()
    {
        // 주 뷰포트 안에 둔다 - 데스크톱 좌표 (40, 40) 은 에디터 창 밖이라 프로브가 자기 OS 창(뷰포트)으로 떠 화면 왼쪽 위에서 깜박였다(`input.tooltipOnHover` 와 같다).
        const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowViewport( pMainViewport->ID );
        ImGui::SetNextWindowPos( ImVec2( pMainViewport->WorkPos.x + 40.0f, pMainViewport->WorkPos.y + 40.0f ), ImGuiCond_Always );
        ImGui::SetNextWindowSize( ImVec2( 480.0f, 240.0f ), ImGuiCond_Always );
        ImGui::Begin( kTestWindowName, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking );
    }

    GameObjectManager* EditorSelfTestUtil::getActiveManager( test::TestStepContext& context )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        (void)context.expect( pManager != nullptr, "the editor has no active scene" );
        return pManager;
    }

    void EditorSelfTestUtil::destroyProbeObject( uint64 objectID )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        editor::EditorFocusUtil::getMainSceneSelection().clearAll();
        GameObject* pObject = ( pManager != nullptr ) ? pManager->findGameObjectByID( objectID ) : nullptr;
        if ( pObject != nullptr )
            pManager->destroyGameObject( pObject );
    }

    EditorWindowName EditorSelfTestUtil::makePanelWindowID( const utf8* pPanelID )
    {
        const EditorPanel* pPanel = EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanelByID( pPanelID );
        return EditorPanelTitles::makeWindowID( pPanel != nullptr ? pPanel->getPanelTitle() : "" );
    }

    ImGuiTable* EditorSelfTestUtil::findActiveTable( const utf8* pFirstColumn, const utf8* pLastColumn, int32 columnCount )
    {
        ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
        for ( int32 tableIndex = 0; tableIndex < imguiContext.Tables.GetMapSize(); ++tableIndex )
        {
            ImGuiTable* pTable            = imguiContext.Tables.TryGetMapData( tableIndex );
            const bool  bNotMatchingTable = pTable == nullptr || pTable->LastFrameActive != imguiContext.FrameCount || pTable->ColumnsCount != columnCount;
            if ( bNotMatchingTable )
                continue;
            const string_view firstName{ ImGui::TableGetColumnName( pTable, 0 ) };
            const string_view lastName{ ImGui::TableGetColumnName( pTable, columnCount - 1 ) };
            if ( firstName == pFirstColumn && lastName == pLastColumn )
                return pTable;
        }
        return nullptr;
    }

    bool EditorSelfTestUtil::queueTabFocus( const utf8* pTabName )
    {
        ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
        for ( int32 barIndex = 0; barIndex < imguiContext.TabBars.GetMapSize(); ++barIndex )
        {
            ImGuiTabBar* pTabBar = imguiContext.TabBars.TryGetMapData( barIndex );
            if ( pTabBar == nullptr )
                continue;
            for ( ImGuiTabItem& tab : pTabBar->Tabs )
            {
                // 보이는 이름만 견준다 — `Display###display` 처럼 id 를 붙인 탭은 이름표 뒤에 `##` 부분이 붙어 저장된다.
                const utf8* pName = ImGui::TabBarGetTabName( pTabBar, &tab );
                if ( string_view( pName, static_cast<size_t>( ImGui::FindRenderedTextEnd( pName ) - pName ) ) != pTabName )
                    continue;
                ImGui::TabBarQueueFocus( pTabBar, &tab );
                return true;
            }
        }
        return false;
    }

    EditorSelfTestUtil::PressStep EditorSelfTestUtil::pressOnMark( test::TestStepContext& context, const utf8* pKey, uint32& inoutHoverSteps )
    {
        string              coverName;
        const EditorTagHit hit = EditorAutomationInput::hoverMark( pKey, float2{ 0.5f, 0.5f }, coverName );
        if ( hit == EditorTagHit::Pending && inoutHoverSteps < kMaxHoverSteps )
        {
            ++inoutHoverSteps;
            return PressStep::Hovering;
        }
        if ( hit != EditorTagHit::Reachable )
        {
            sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
            fixed_string<constant::buffer::kMax256> what;
            if ( hit == EditorTagHit::Missing )
                formatstring( what, "could not press '%#': it left no mark", pKey );
            else if ( hit == EditorTagHit::Covered )
                formatstring( what, "could not press '%#': it is covered by window '%#'", pKey, coverName );
            else
                formatstring( what, "could not press '%#': the pointer never settled on it", pKey );
            (void)context.expect( false, what.c_str() );
            return PressStep::Failed;
        }
        EditorAutomationInput::releaseMouseHold(); // 아래 누름 · 다음 단계의 놓기 이벤트가 포인터를 이어받는다
        (void)EditorAutomationInput::pressMark( pKey, float2{ 0.5f, 0.5f }, ImGuiMouseButton_Left, coverName );
        return PressStep::Pressed;
    }

    void EditorSelfTestUtil::releaseOnMark( const utf8* pKey )
    {
        (void)EditorAutomationInput::releaseTag( pKey, float2{ 0.5f, 0.5f }, ImGuiMouseButton_Left );
    }
} // namespace sw::editor
