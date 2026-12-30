#include "pch.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Session/Multiplayer/IMultiplayerTab.h"
#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerProfilerViewModel.h"
#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerSessionViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class MultiplayerProfilerTab
     * @brief Profiler 탭 — 고른 대상 프로세스의 연결 · 트래픽 수치를 시간축 그래프로, 받은 메시지를 종류별 비중으로 보입니다.
     * @details 언리얼 Network Insights · 유니티 Netcode Runtime Stats Monitor 에 해당. 보일 때만 0.5 초마다 자식 프로세스에 `net.stats` 를 묻는다 —
     *          자식은 이미 세는 연결 통계와 라우터 셈을 한 줄로 옮길 뿐이라 프레임에 수집이 더해지지 않는다. 수집 · 값 모으기는 `MultiplayerProfilerViewModel`(MVVM 계약).
     */
    class MultiplayerProfilerTab final : public IMultiplayerTab
    {
    private:
        /** @brief 그래프 한 장의 높이(글자 높이 배수)입니다. */
        static constexpr float32 kGraphHeightInLines = 3.0f;

    public:
        MultiplayerProfilerTab();

        void drawTab( const IMultiplayerTab::Context& context ) override;
        void updateWhileHidden( const IMultiplayerTab::Context& context ) override;

    private:
        /** @brief 대상의 시계열을 칸마다 한 장씩 그립니다. */
        void drawGraphs();
        /** @brief 메시지 종류별 비중 테이블을 그립니다. */
        void drawTypeShares();
        /** @brief 복제 키트가 올린 셈(`replicas=`)의 초당 갱신 · 바이트 비중 테이블을 그립니다. */
        void drawReplicaRates();

    private:
        MultiplayerProfilerViewModel        _viewModel;
        MultiplayerProfilerViewModel::State _viewState;
        uint8                               _bAllProcessTypes; ///< 비중을 대상 대신 모든 프로세스의 합으로 본다
        uint8                               _bSentTypes;       ///< 비중을 받은 메시지 대신 보낸 메시지(큐에 넣은 것)로 본다
        uint8                               _bRecordHidden;    ///< 다른 탭을 보는 동안에도 `net.stats` 를 묻는다(기본 꺼짐 — 자식 로그에 2 Hz 줄이 쌓인다)
    };

    MultiplayerProfilerTab::MultiplayerProfilerTab()
        : _viewModel{}
        , _viewState{}
        , _bAllProcessTypes{ SW_FALSE }
        , _bSentTypes{ SW_FALSE }
        , _bRecordHidden{ SW_FALSE }
    {
    }

    void MultiplayerProfilerTab::updateWhileHidden( const IMultiplayerTab::Context& /*context*/ )
    {
        if ( _bRecordHidden == SW_FALSE )
            return;
        _viewModel.update();
    }

    void MultiplayerProfilerTab::drawGraphs()
    {
        const float32 height = ImGui::GetTextLineHeight() * kGraphHeightInLines;
        for ( const EditorNetProfilerChannel channel : EnumRange<EditorNetProfilerChannel>{} )
        {
            const MultiplayerProfilerViewModel::State::Graph& graph = _viewState._arrGraph[channel];
            fixed_string<constant::buffer::kMax64>            overlay;
            formatstring( overlay, "%.1f %# (peak %.1f)", graph._latest, EnumNameCache::getEnumeratorEditorMetadata( channel )._unit.c_str(),
                          graph._peak );
            ImGui::TextUnformatted( LocalizedText::findEnum( channel ) );
            const ScopedEditorID idScope( static_cast<int32>( channel ) );
            EditorWidgets::plotLines( "##Graph", graph._listValue.data(), static_cast<int32>( graph._listValue.size() ), 0, overlay.c_str(), 0.0f, graph._peak > 0.0f ? graph._peak : 1.0f,
                                      EditorSize{ EditorWidth::fill(), EditorHeight::measured( height ) } );
        }
    }

    void MultiplayerProfilerTab::drawTypeShares()
    {
        if ( _viewState._listTypeShare.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ProfilerNoTypes" ) );
            return;
        }
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##ProfilerTypes", { { "Type" }, { "Messages" }, { "Bytes" }, { "Share" } }, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp ) )
        {
            utf8 arrNumber[constant::buffer::kMax32];
            for ( const EditorNetTypeShare& share : _viewState._listTypeShare )
            {
                ImGui::TableNextColumn();
                ImGui::Text( "0x%02X", static_cast<uint32>( share._type ) );
                ImGui::TableNextColumn();
                (void)StringUtil::formatNumber( arrNumber, constant::buffer::kMax32, share._messageCount );
                ImGui::TextUnformatted( arrNumber );
                ImGui::TableNextColumn();
                (void)StringUtil::formatNumber( arrNumber, constant::buffer::kMax32, share._byteCount );
                ImGui::TextUnformatted( arrNumber );
                ImGui::TableNextColumn();
                EditorWidgets::progressBar( share._share, EditorSize{ EditorWidth::fill(), EditorHeight::inherit() } );
            }
        }
    }

    void MultiplayerProfilerTab::drawReplicaRates()
    {
        if ( _viewState._listReplicaRate.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ProfilerNoReplicas" ) );
            return;
        }
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##ProfilerReplicas", { { "Name" }, { "Updates/s" }, { "Bytes/s" }, { "Share" } }, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp ) )
        {
            for ( const EditorNetReplicaRate& rate : _viewState._listReplicaRate )
            {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( rate._name.c_str() );
                ImGui::TableNextColumn();
                ImGui::Text( "%.1f", static_cast<float64>( rate._updatesPerSecond ) );
                ImGui::TableNextColumn();
                ImGui::Text( "%.1f", static_cast<float64>( rate._bytesPerSecond ) );
                ImGui::TableNextColumn();
                EditorWidgets::progressBar( rate._share, EditorSize{ EditorWidth::fill(), EditorHeight::inherit() } );
            }
        }
    }

    void MultiplayerProfilerTab::drawTab( const IMultiplayerTab::Context& context )
    {
        const MultiplayerSessionViewState& session = *context._pState;
        _viewModel.update();
        _viewModel.gather( context._targetProcessIndex, _bAllProcessTypes == SW_TRUE, _bSentTypes == SW_TRUE, _viewState );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "RecordWhileHidden" ) }, _bRecordHidden );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ProfilerRecordHidden" ) );
        if ( _viewState._bHasData == SW_FALSE )
        {
            if ( session._bRunning != SW_FALSE )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ProfilerWaiting" ) );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "ProfilerNoSession" ) );
            return;
        }
        // 대상 번호는 모은 프로세스 목록에서 왔다(창의 대상 고르기가 그 수로 맞춘다). 자료가 있으면 대상도 있다(`gather`).
        const int32   targetIndex = *context._targetProcessIndex;
        const string& label       = session._listProcess[static_cast<size_t>( targetIndex )]._label;
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "ConnectionsSamples", TextArgumentList().addText( "label", label.c_str() ).addInteger( "connectionCount", static_cast<int64>( _viewState._connectionCount ) ).addInteger( "seriesCount", static_cast<int64>( _viewState._sampleCount ) ) ).c_str() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ProfilerSource" ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Clear" ), SW_LOCKEY( "EditorMultiplayer", "ProfilerClear" ) ) ) )
        {
            _viewModel.clear();
            return;
        }

        ImGui::Separator();
        drawGraphs();

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EditorMultiplayer", "ProfilerTypes" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "AllProcesses" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "AllProcesses" ) }, _bAllProcessTypes );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ProfilerTypesAllProcesses" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Sent" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Sent" ) }, _bSentTypes );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ProfilerTypesSent" ) );
        drawTypeShares();

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EditorMultiplayer", "ProfilerReplicas" ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "ProfilerReplicasHelp" ) );
        drawReplicaRates();
    }

    SW_EDITOR_REGISTER( EditorMultiplayerTabRegistration, MultiplayerProfilerTab, { "profiler", 300 }, "Profiler", &EditorExtensionRegistration::makeExtension<MultiplayerProfilerTab> );
} // namespace sw::editor
