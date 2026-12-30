#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Panels/Session/Multiplayer/IMultiplayerTab.h"
#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerConditionsViewModel.h"
#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerSessionViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kMaxLossPercent = 100.0f;
    } // namespace

    /**
     * @class MultiplayerConditionsTab
     * @brief Conditions 탭 — 고른 대상 프로세스의 회선 흉내를 실행 중에 바꿉니다(언리얼 Net Emulation · 유니티 Network Simulator 에 해당합니다).
     * @details 프리셋, 올림 · 내림 슬라이더(지연 · 흔들림 · 손실 · 대역폭), 끊기 · 재접속 · 스파이크를 `MultiplayerConditionsViewModel` 의 명령으로 보낸다.
     *          패널 값은 ViewModel 이 프로세스마다 들고, 이 탭은 대상의 값을 모아 그리고 슬라이더를 끄는 동안 돌려준다(MVVM 계약).
     */
    class MultiplayerConditionsTab final : public IMultiplayerTab
    {
    public:
        MultiplayerConditionsTab();

        void drawTab( const IMultiplayerTab::Context& context ) override;

    private:
        /** @brief 한 방향 슬라이더 그룹을 그립니다. 값이 바뀌었으면 true 이고, 손을 뗐을 때 바뀌었으면 @p outbReleased 가 true 입니다. */
        static bool drawLinkSliders( const utf8* pID, MultiplayerConditionsViewModel::EmulationParams& inoutEmulationParams, bool& outbReleased );
        /** @brief 대상의 마지막 보고(`net.emulation stats` 의 답)를 한 줄로 그립니다. */
        static void drawReport( const MultiplayerSessionViewState::ProcessRow& status );

    private:
        MultiplayerConditionsViewModel        _viewModel;
        MultiplayerConditionsViewModel::State _viewState;
        Duration                              _spike;
        uint8                                 _bApplyToAll; ///< 대상 대신 모든 프로세스에 보낸다
    };

    MultiplayerConditionsTab::MultiplayerConditionsTab()
        : _viewModel{}
        , _viewState{}
        , _spike{ MultiplayerConditionsViewModel::EmulationParams::kDefaultSpikeSeconds }
        , _bApplyToAll{ SW_FALSE }
    {
    }

    bool MultiplayerConditionsTab::drawLinkSliders( const utf8* pID, MultiplayerConditionsViewModel::EmulationParams& inoutEmulationParams, bool& outbReleased )
    {
        bool bChanged = false;
        outbReleased  = false;
        {
            const ScopedEditorID idScope( pID );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "LatencyMs" ) );
            bChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Latencyms" ), &inoutEmulationParams._latencyMilliseconds, 0.0f, MultiplayerConditionsViewModel::EmulationParams::kMaxLatencyMilliseconds, "%.0f" );
            outbReleased |= ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "JitterMs" ) );
            bChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Jitterms" ), &inoutEmulationParams._jitterMilliseconds, 0.0f, MultiplayerConditionsViewModel::EmulationParams::kMaxJitterMilliseconds, "%.0f" );
            outbReleased |= ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Loss" ) );
            bChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Loss" ), &inoutEmulationParams._lossPercent, 0.0f, kMaxLossPercent, "%.1f" );
            outbReleased |= ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "BandwidthKBS" ) );
            bChanged |= EditorWidgets::sliderInt( SW_WIDGET_ID( "##BandwidthKBs" ), &inoutEmulationParams._bandwidthKilobytesPerSecond, 0, MultiplayerConditionsViewModel::EmulationParams::kMaxBandwidthKilobytesPerSecond, "%d" );
            outbReleased |= ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsBandwidth" ) );
        }
        return bChanged;
    }

    void MultiplayerConditionsTab::drawReport( const MultiplayerSessionViewState::ProcessRow& status )
    {
        if ( status._emulationReportCount == 0 )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ConditionsNoStats" ) );
            return;
        }
        // 보고 줄을 그대로 보인다 — 키 이름이 곧 필드 이름이다(connections · sent · dropped · resent · lossPercent · rttMs).
        ImGui::TextUnformatted( status._emulationReport.makeLine().c_str() );
    }

    void MultiplayerConditionsTab::drawTab( const IMultiplayerTab::Context& context )
    {
        _viewModel.gather( context._targetProcessIndex, _viewState );
        if ( _viewState._bActive == SW_FALSE )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ConditionsNoSession" ) );
            return;
        }
        const int32                                    targetIndex = *context._targetProcessIndex; // `_bActive` 는 대상이 있을 때만 참이다
        const MultiplayerSessionViewState::ProcessRow& status      = context._pState->_listProcess[static_cast<size_t>( targetIndex )];

        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "AllProcesses" ) }, _bApplyToAll );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsApplyToAll" ) );
        ImGui::SameLine();
        const bool bApplyToAll = _bApplyToAll == SW_TRUE;
        ImGui::TextDisabled( "%s", bApplyToAll ? "every process" : status._label.c_str() );

        // 프리셋 — 두 방향을 같은 값으로(왕복이 그 회선이 된다). 단추는 엔진 프리셋 테이블의 항목이다.
        if ( _viewState._bPresetTableFailed != SW_FALSE )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NetworkPresetsCouldNotBeReadSeeThe" ) );
        for ( size_t presetIndex = 0; presetIndex < _viewState._listPresetLabel.size(); ++presetIndex )
        {
            const string&                   label = _viewState._listPresetLabel[presetIndex];
            const EditorWidgets::ButtonDesc presetDesc{ EditorButtonType::Text, label.c_str() };
            const bool                      bApply = presetIndex > 0 ? EditorWidgets::drawInlineButton( presetDesc ) : EditorWidgets::drawButton( presetDesc ); // 첫 단추는 새 줄에서 시작한다
            if ( bApply )
                _viewModel.applyPreset( presetIndex, targetIndex, bApplyToAll );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsPreset" ) );

        ImGui::Separator();
        MultiplayerConditionsViewModel::EmulationParams up        = _viewState._up;
        MultiplayerConditionsViewModel::EmulationParams down      = _viewState._down;
        bool                                            bUpDone   = false;
        bool                                            bDownDone = false;
        bool                                            bChanged  = false;
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##ConditionsLinks", 2, ImGuiTableFlags_SizingStretchSame ) )
        {
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "UpSend" ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsUp" ) );
            bChanged = drawLinkSliders( "##Up", up, bUpDone );
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "DownReceive" ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsDown" ) );
            bChanged |= drawLinkSliders( "##Down", down, bDownDone );
        }
        if ( bChanged )
            _viewModel.setLink( targetIndex, up, down ); // 끄는 동안의 값 — 보내기는 손을 뗐을 때다
        if ( bUpDone )
            _viewModel.sendLink( NetEmulationDirection::Up, targetIndex, bApplyToAll );
        if ( bDownDone )
            _viewModel.sendLink( NetEmulationDirection::Down, targetIndex, bApplyToAll );

        ImGui::Separator();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Disconnect" ) } ) )
            _viewModel.disconnect( targetIndex, bApplyToAll );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsDisconnect" ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Reconnect" ), SW_LOCKEY( "EditorMultiplayer", "ConditionsReconnect" ) ) ) )
            _viewModel.reconnect( targetIndex, bApplyToAll );
        ImGui::SameLine();
        EditorWidth::em( SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ).applyToNextItem();
        EditorWidgets::dragDuration( SW_WIDGET_ID( "##SpikeSeconds" ), _spike, Duration::zero(), Duration::zero(), "%.1f s" );
        if ( _spike < Duration::zero() )
            _spike = Duration::zero();
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Spike" ), SW_LOCKEY( "EditorMultiplayer", "ConditionsSpike" ) ) ) )
            _viewModel.spike( _spike, targetIndex, bApplyToAll );

        ImGui::Separator();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "RefreshStats" ) } ) )
            _viewModel.refreshStats( targetIndex, bApplyToAll );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ConditionsRefreshStats" ) );
        ImGui::SameLine();
        drawReport( status );
    }

    SW_EDITOR_REGISTER( EditorMultiplayerTabRegistration, MultiplayerConditionsTab, { "conditions", 200 }, "Conditions", &EditorExtensionRegistration::makeExtension<MultiplayerConditionsTab> );
} // namespace sw::editor
