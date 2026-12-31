// EditorPanelRefreshTest — 급하지 않은 도킹 패널이 내용을 만들지 않은 프레임에도 지난 그림이 화면에 남고, 자리 · 포커스가 바뀌면 그 프레임에 다시 그린다. nogpu.
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Editor/Base/EditorRefreshBudget.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

#include <imgui.h>
#include <imgui_internal.h>

SW_TEST_FILE_BEGIN( TestEditorPanelRefresh )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr const utf8* kPanelTitle   = "Hierarchy"; ///< 패널 표에 줄이 있는 이름을 빌린다
    constexpr uint32      kDockspaceID  = 1;
    constexpr uint32      kWarmUpFrames = 4; ///< 도킹한 창이 숨은 프레임을 지나 보일 때까지

    /** @brief 자식 창 하나를 그리는 급하지 않은 패널입니다. 내용을 만든 수를 센다. */
    class RefreshTestPanel final : public EditorPanel
    {
    public:
        RefreshTestPanel()
            : _drawCount{ 0 }
            , _bChildAppeared{ SW_FALSE }
        {
        }

        const utf8* getPanelTitle() const override { return kPanelTitle; }
        uint32      getDrawCount() const { return _drawCount; }
        bool        hasChildAppeared() const { return _bChildAppeared; }

    protected:
        void drawContent() override
        {
            ++_drawCount;
            ImGui::TextUnformatted( "body" );
            if ( ImGui::BeginChild( "rows" ) )
            {
                _bChildAppeared = ImGui::IsWindowAppearing() ? SW_TRUE : SW_FALSE;
                ImGui::TextUnformatted( "row" );
            }
            ImGui::EndChild();
        }
        bool canDeferRefresh() const override { return true; }

    private:
        uint32 _drawCount;
        uint8  _bChildAppeared : 1; ///< 마지막으로 그린 프레임에 자식 창이 새로 나타난 창이었다
    };

    /** @struct ImGuiDockTestUtil @brief 실행 중인 에디터의 ImGui 와 떨어진 컨텍스트에서 도크스페이스에 붙은 패널 하나를 프레임마다 그립니다. */
    struct ImGuiDockTestUtil
    {
        ImGuiContext* _pPrevious;
        ImGuiContext* _pContext;

        ImGuiDockTestUtil()
            : _pPrevious{ ImGui::GetCurrentContext() }
            , _pContext{ ImGui::CreateContext() }
        {
            ImGui::SetCurrentContext( _pContext );
            ImGuiIO& io    = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2( 800.0f, 600.0f );
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // 텍스처 요청은 `finishTextureRequests` 가 받은 것으로 친다
        }

        ~ImGuiDockTestUtil()
        {
            ImGui::SetCurrentContext( _pPrevious );
            ImGui::DestroyContext( _pContext );
        }

        ImGuiDockTestUtil( const ImGuiDockTestUtil& )            = delete;
        ImGuiDockTestUtil& operator=( const ImGuiDockTestUtil& ) = delete;

        static void finishTextureRequests()
        {
            for ( ImTextureData* pTexture : ImGui::GetPlatformIO().Textures )
            {
                const bool bUpload = pTexture->Status == ImTextureStatus_WantCreate || pTexture->Status == ImTextureStatus_WantUpdates;
                if ( bUpload )
                {
                    pTexture->SetTexID( ImTextureID{ 1 } );
                    pTexture->SetStatus( ImTextureStatus_OK );
                }
                else if ( pTexture->Status == ImTextureStatus_WantDestroy )
                {
                    pTexture->SetTexID( ImTextureID_Invalid );
                    pTexture->SetStatus( ImTextureStatus_Destroyed );
                }
            }
        }

        /** @brief 한 프레임을 그립니다. 끝(`Render`)에서 ImGui 가 창 목록의 짝을 단언한다. */
        static void runFrame( RefreshTestPanel& panel, EditorRefreshBudget& refresh )
        {
            ImGui::NewFrame();
            (void)ImGui::DockSpaceOverViewport( kDockspaceID );
            panel.draw( &refresh.refillOnce() );
            ImGui::Render();
            finishTextureRequests();
        }

        /** @brief @p window 의 그림이 이번 프레임의 그리기 데이터에 정점과 함께 들었으면 true 입니다. */
        static bool isDrawn( ImGuiWindow& window )
        {
            const ImDrawData* const pDrawData = ImGui::GetDrawData();
            return pDrawData != nullptr && pDrawData->CmdLists.contains( &window.DrawListInst ) && window.DrawListInst.VtxBuffer.Size > 0;
        }
    };
} // namespace

/**
 * @brief [EditorPanelRefreshTest] 창 예산이 찬 동안 도킹 패널은 내용을 만들지 않고도 자기와 자식 창의 지난 그림을 내며, 크기나 포커스가 바뀌면 그 프레임에 다시 그린다
 * @details 결함: 즉시 모드라 값이 그대로인 패널도 매 프레임 모으고 그렸다. ImGui 의 건너뛰기만 쓰면 도킹된 창이 부모의 자식 목록에서 빠져 화면에서 사라지고 `EndFrame` 단언에 걸린다.
 */
SW_TEST_CASE( EditorPanelRefreshTest, ADockedPanelKeepsItsPictureUntilSomethingChanges )
{
    using Util = ImGuiDockTestUtil;
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    GlobalVariableInfo* const                pWindowLength = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>().findVariable( "gv_editorRefreshWindowMilliseconds" );
    SW_REQUIRE_NOT_NULL( pWindowLength );
    const test::ScopedGlobalVariableValue longWindow{ *pWindowLength, "3600000" }; // 테스트 동안 창이 지나지 않는다
    SW_REQUIRE_TRUE( longWindow.isApplied() );

    const Util          imgui;
    RefreshTestPanel panel;
    EditorRefreshBudget refresh;
    ImGui::DockBuilderDockWindow( EditorPanelTitles::makeWindowID( kPanelTitle ).c_str(), kDockspaceID );
    for ( uint32 frame = 0; frame < kWarmUpFrames; ++frame )
    {
        Util::runFrame( panel, refresh );
    }
    ImGui::SetWindowFocus( nullptr ); // 처음 나타난 창이 포커스를 가져갔다
    Util::runFrame( panel, refresh );

    ImGuiWindow* const pWindow = ImGui::FindWindowByID( panel.getWindowID() );
    SW_REQUIRE_NOT_NULL( pWindow );
    SW_REQUIRE_TRUE( pWindow->DockIsActive );
    SW_REQUIRE_EQUAL( 1, pWindow->DC.ChildWindows.Size );
    ImGuiWindow& child = *pWindow->DC.ChildWindows[0];

    const uint32 drawCount   = panel.getDrawCount();
    const int32  vertexCount = pWindow->DrawListInst.VtxBuffer.Size;
    for ( uint32 frame = 0; frame < kWarmUpFrames; ++frame )
    {
        Util::runFrame( panel, refresh );
        SW_EXPECT_EQUAL( drawCount, panel.getDrawCount() );
        SW_EXPECT_EQUAL( vertexCount, pWindow->DrawListInst.VtxBuffer.Size );
        SW_EXPECT_TRUE( Util::isDrawn( *pWindow ) );
        SW_EXPECT_TRUE( Util::isDrawn( child ) );
        SW_EXPECT_TRUE( panel.hasDrawnContent() ); // 접힌 것이 아니다
    }

    ImGui::GetIO().DisplaySize = ImVec2( 640.0f, 480.0f ); // 노드 크기가 바뀌었다
    Util::runFrame( panel, refresh );
    SW_EXPECT_EQUAL( drawCount + 1, panel.getDrawCount() );
    SW_EXPECT_FALSE( panel.hasChildAppeared() ); // 건너뛴 동안에도 자식 창은 살아 있었다
    Util::runFrame( panel, refresh );
    SW_EXPECT_EQUAL( drawCount + 1, panel.getDrawCount() );

    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( kPanelTitle ).c_str() );
    Util::runFrame( panel, refresh );
    SW_EXPECT_EQUAL( drawCount + 2, panel.getDrawCount() );
}

SW_TEST_FILE_END()
