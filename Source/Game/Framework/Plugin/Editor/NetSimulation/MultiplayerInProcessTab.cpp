#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Panels/Session/Multiplayer/IMultiplayerTab.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewViewportView.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/MultiplayerInProcessViewModel.h"

#include <imgui.h>

namespace sw
{
    // NetSimulation 확장의 글(에디터 현지화 폴더의 `plugins/net_simulation/`) — 이 모듈이 올라온 동안 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다(언리얼 플러그인 현지화 타깃)
    SW_STATIC_REGISTRATION( LocalizationModuleProject, NetSimulationKit, "editor/localization/plugins/net_simulation/net_simulation.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class MultiplayerInProcessTab
     * @brief Multiplayer 창의 In process 탭 — 한 프로세스 재생(`NetSimulationEditorSubsystem`)을 시작 · 멈추고 월드마다 뷰포트를 나란히 그립니다.
     * @details 세션은 에디터 서브시스템이고 탭이 그린 프레임에만 진행을 요청하므로 하니스는 탭이 보이는 프레임에만 진행한다(뷰포트도 보일 때만 그린다). 월드 칸을 클릭하면 그 월드가 입력 초점을 받는다.
     *          게임 목록이 비면(키트 세션을 구현한 게임이 없으면) 시작 단추가 꺼진다. 세션은 `MultiplayerInProcessViewModel` 로만 본다(MVVM 계약).
     */
    class MultiplayerInProcessTab final : public IMultiplayerTab
    {
    private:
        /** @brief 월드 뷰포트 한 칸의 최소 높이(픽셀)입니다. */
        static constexpr float32 kMinViewHeight = 160.0f;

    public:
        void drawTab( const IMultiplayerTab::Context& /*context*/ ) override
        {
            // 멀티 프로세스 재생의 대상 고르기는 이 탭과 무관하다
            _viewModel.gather( _viewState );
            if ( _viewState._bRunning == SW_FALSE )
            {
                drawStartControls();
                return;
            }
            const bool bStopClicked = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Stop" ) } );
            EditorAutomationTags::record( "multiplayer.inprocess.stop" );
            if ( bStopClicked )
            {
                _viewModel.stop();
                return;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "TickInputFocusWorld", TextArgumentList().addInteger( "tick", static_cast<int64>( _viewState._tick ) ).addInteger( "inputFocus", static_cast<int64>( _viewState._inputFocus ) ) ).c_str() );
            _viewModel.requestUpdate( GameSeconds{ ImGui::GetIO().DeltaTime } );
            // 재생 중인 이 창이 포커스면 키보드는 초점 월드(게임)가 받는다 — 게임 뷰 패널과 같다. 알리지 않으면 에디터가 키를 가져가 월드가 움직이지 않는다.
            if ( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) )
                _viewModel.recordGameInputFocused();
            drawWorlds();
        }

    private:
        void drawStartControls()
        {
            const vector<string>& listGame = _viewState._listGameName;
            if ( listGame.empty() )
            {
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "NoInProcessGameIsRegisteredNetSimulationGameRegistryOnly" ) );
                return;
            }
            _gameIndex = MathUtil::clamp( _gameIndex, 0, static_cast<int32>( listGame.size() ) - 1 );
            {
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Game" ), "Game" ), listGame[static_cast<size_t>( _gameIndex )].c_str() );
                EditorAutomationTags::record( "multiplayer.inprocess.game" );
                if ( combo.isOpen() )
                {
                    for ( size_t index = 0; index < listGame.size(); ++index )
                    {
                        if ( EditorWidgets::drawSelectable( { listGame[index].c_str(), static_cast<int32>( index ) == _gameIndex } ) )
                            _gameIndex = static_cast<int32>( index );
                        EditorAutomationTags::recordFormat( "multiplayer.inprocess.game.%#", listGame[index].c_str() );
                    }
                }
            }
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Clients" ) );
            EditorWidgets::sliderInt( SW_WIDGET_ID( "##Clients" ), &_clientCount, 1, _viewState._maxClientCount );
            const bool bStartClicked = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "StartInProcess" ) } );
            EditorAutomationTags::record( "multiplayer.inprocess.start" );
            if ( bStartClicked )
                _viewModel.start( _gameIndex, _clientCount ); // 실패 이유는 다음 프레임에 모은 `_lastError` 로 보인다
            if ( _viewState._lastError.empty() == false )
                ImGui::TextUnformatted( _viewState._lastError.c_str() );
        }

        void drawWorlds()
        {
            const ImVec2 available = ImGui::GetContentRegionAvail();
            const float2 viewSize  = MultiplayerInProcessViewModel::computeWorldViewSize( float2{ available.x, available.y }, static_cast<int32>( _viewState._listWorldIndex.size() ), ImGui::GetStyle().ItemSpacing.x,
                                                                                          ImGui::GetTextLineHeightWithSpacing(), kMinViewHeight );
            for ( size_t index = 0; index < _viewState._listWorldIndex.size(); ++index )
            {
                const int32 worldIndex = _viewState._listWorldIndex[index];
                if ( index > 0 )
                    ImGui::SameLine();
                {
                    const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                    const bool               bFocused   = _viewState._inputFocus == worldIndex;
                    if ( worldIndex == 0 )
                        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "Server", TextArgumentList().addText( "focused", bFocused ? "* " : "" ) ).c_str() );
                    else
                        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "Client", TextArgumentList().addText( "focused", bFocused ? "* " : "" ).addInteger( "worldIndex", static_cast<int64>( worldIndex ) ) ).c_str() );
                    EditorPreviewViewport* pViewport = _viewModel.findViewport( worldIndex );
                    if ( pViewport != nullptr )
                    {
                        // 카메라 끌기는 초점 월드에서만 받는다 — 다른 칸을 클릭하면 먼저 초점이 옮겨 간다.
                        EditorPreviewViewportView::draw( *pViewport, viewSize, bFocused );
                        EditorAutomationTags::recordFormat( "multiplayer.inprocess.world%#", worldIndex ); // 자동화가 클릭해 입력 초점을 옮긴다
                        if ( EditorInputGUI::wasItemClicked() && bFocused == false )
                            _viewModel.setInputFocus( worldIndex );
                    }
                    else
                    {
                        EditorWidgets::dummy( EditorSize::measured( viewSize._x, viewSize._y ) ); // 뷰포트는 프레임마다 하나씩 붙는다. 자리를 지켜 다음 칸이 밀리지 않게 한다
                    }
                }
            }
        }

    private:
        MultiplayerInProcessViewModel        _viewModel;
        MultiplayerInProcessViewModel::State _viewState;
        int32                                _gameIndex{ 0 };
        int32                                _clientCount{ 2 };
    };

    SW_EDITOR_REGISTER( EditorMultiplayerTabRegistration, MultiplayerInProcessTab, { "inprocess", 600 }, "In process", &EditorExtensionRegistration::makeExtension<MultiplayerInProcessTab> );
} // namespace sw::editor
