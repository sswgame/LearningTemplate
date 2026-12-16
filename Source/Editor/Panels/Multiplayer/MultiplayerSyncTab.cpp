#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Config/EditorPreferences.h"
#include "Editor/Common/Config/EditorPreferencesStore.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Multiplayer/IMultiplayerTab.h"
#include "Editor/Panels/Multiplayer/Model/MultiplayerSyncViewModel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct MultiplayerSyncTabInternal
        {
            /** @brief 슬롯 이름입니다(탭 · 명령 답). */
            static constexpr const utf8* kArrSourceName[MultiplayerSyncViewModel::kSourceCount] = { "A", "B" };
        };
    } // namespace

    // 클라이언트 답 시한 환경설정 — 값은 `MultiplayerSyncViewModel` 이 읽는다.
    SW_EDITOR_PREFERENCES( EditorSyncPreferences, "multiplayer_sync", "Editor/Multiplayer Sync", 370, nullptr );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class MultiplayerSyncTab
     * @brief Sync 탭 — 틱별 상태 해시 이력 두 벌(A · B)을 모아 처음 어긋난 틱을 보입니다(서버 디버깅 S7).
     * @details 원천은 세션이 띄운 전용 서버(디버그 채널의 `state.hashes`), 세션의 클라이언트(표준 입력의 `state.hashline` — 서버가 알린 틱 번호로 남긴 이력),
     *          주소 · 토큰으로 붙은 다른 서버, 저장한 이력 파일이다. 값은 `MultiplayerSyncViewModel::gather` 가 모으고 읽기 · 비교는 그 명령이다(MVVM 계약).
     *          읽기는 누를 때만 한다(채널 요청은 답을 기다린다).
     */
    class MultiplayerSyncTab final : public IMultiplayerTab
    {
    public:
        MultiplayerSyncTab();

        void drawTab( const MultiplayerTabContext& context ) override;

    private:
        /** @brief 슬롯 하나의 원천 고르기 · 저장 줄입니다. */
        void drawSource( int32 sourceIndex );
        /** @brief 칸 하나의 클라이언트 원천 단추들입니다. 누르면 그 프로세스의 표준 입력에 `state.hashline` 을 묻고, 답이 오면(`poll`) 칸에 담는다. */
        void drawClientSources( int32 sourceIndex );
        /**
         * @brief 되감기 줄(서버 디버깅 S7 · O7)입니다. 세션이 없으면 `.swreplay` 로 멈춘 재생 서버를 띄우고, 재생 서버가 떠 있으면 `step N` 으로 한 틱씩 진행합니다.
         * @details 어긋난 틱을 안 뒤 새 서버를 틱 0 에서 멈춘 채 띄워(`startReplayServer`) 그 틱까지 정확히 진행하면, 같은 틱에서 Which objects differ · Inspector 로 볼 수 있다.
         */
        void drawReplay();

    private:
        MultiplayerSyncViewModel                _viewModel;
        MultiplayerSyncViewState                _viewState;
        string                                  _channelName;                                        ///< 읽을 해시 줄 이름(편집 필드)
        string                                  _arrPath[MultiplayerSyncViewModel::kSourceCount];    ///< 슬롯마다 파일 경로(편집 필드)
        fixed_string<constant::buffer::kMax64>  _arrAddress[MultiplayerSyncViewModel::kSourceCount]; ///< 슬롯마다 채널 주소(편집 필드)
        fixed_string<constant::buffer::kMax128> _arrToken[MultiplayerSyncViewModel::kSourceCount];   ///< 슬롯마다 채널 토큰(편집 필드)
        string                                  _arrReplayPath;                                      ///< 재생할 `.swreplay` 경로(편집 필드)
        int32                                   _replayStepCount;                                    ///< 재생 서버를 한 번에 진행할 틱 수(편집 필드)
        uint8                                   _bChannelNameLoaded : 1;                             ///< 줄 이름 칸을 모델 값으로 한 번 채웠다
    };
} // namespace sw::editor

namespace sw::editor
{
    MultiplayerSyncTab::MultiplayerSyncTab()
        : _viewModel{}
        , _viewState{}
        , _channelName{}
        , _arrPath{}
        , _arrAddress{}
        , _arrToken{}
        , _arrReplayPath{}
        , _replayStepCount{ 1 }
        , _bChannelNameLoaded{ SW_FALSE }
    {
    }

    void MultiplayerSyncTab::drawClientSources( int32 sourceIndex )
    {
        if ( _viewState._bSessionRunning == SW_FALSE )
            return;
        for ( const MultiplayerSyncClientRow& client : _viewState._listClient )
        {
            const EditorIDScope idScope( client._processIndex );
            if ( client._processIndex > 1 )
                ImGui::SameLine();
            const bool bWaiting = client._arrWaiting[sourceIndex] != SW_FALSE;
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( client._bRunning == SW_FALSE || bWaiting );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, client._label.c_str() } ) )
                    _viewModel.requestClientHistory( sourceIndex, client._processIndex );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncClient" ) );
        }
    }

    void MultiplayerSyncTab::drawSource( int32 sourceIndex )
    {
        const MultiplayerSyncSourceRow& source = _viewState._arrSource[sourceIndex];
        const EditorIDScope             idScope( sourceIndex );
        ImGui::SeparatorText( MultiplayerSyncTabInternal::kArrSourceName[sourceIndex] );
        if ( source._sampleCount == 0 )
            ImGui::TextDisabled( "empty" );
        else
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "TickS", TextArgumentList().addText( "label", source._label.c_str() ).addInteger( "sampleCount", static_cast<int64>( source._sampleCount ) ).addText( "tick", to_string( source._firstTick ).c_str() ).addText( "tick2", to_string( source._lastTick ).c_str() ) ).c_str() );

        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "SessionServer" ) } ) )
            _viewModel.loadSessionServer( sourceIndex );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncSessionServer" ) );
        ImGui::SameLine();
        drawClientSources( sourceIndex );

        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldMediumEm" ) ).applyToNextItem();
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##SyncAddress" ), "127.0.0.1:<port>", _arrAddress[sourceIndex].data(), _arrAddress[sourceIndex].capacity() );
        ImGui::SameLine();
        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldMediumEm" ) ).applyToNextItem();
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##SyncToken" ), "token", _arrToken[sourceIndex].data(), _arrToken[sourceIndex].capacity(), ImGuiInputTextFlags_Password );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "ReadServer" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ReadServer" ) } ) )
            _viewModel.loadFromChannel( sourceIndex, _arrAddress[sourceIndex].c_str(), _arrToken[sourceIndex].c_str() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncReadServer" ) );

        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldPathEm" ) ).applyToNextItem();
        (void)EditorWidgets::drawHintField( "##SyncPath", _arrPath[sourceIndex], "StateHashes/<name>.txt", nullptr );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "LoadFile" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "LoadFile" ) } ) )
            _viewModel.loadFile( sourceIndex, _arrPath[sourceIndex].c_str() ); // 상대 경로는 이 실행의 산출물 폴더 아래다
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Save" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( source._sampleCount == 0 );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) )
                _viewModel.saveFile( sourceIndex, _arrPath[sourceIndex].c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Clear" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Clear" ) } ) )
                _viewModel.clearSource( sourceIndex );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncFile" ) );
    }

    void MultiplayerSyncTab::drawReplay()
    {
        const bool bSessionRunning = _viewState._bSessionRunning != SW_FALSE;
        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldPathEm" ) ).applyToNextItem();
        (void)EditorWidgets::drawHintField( "##SyncReplayPath", _arrReplayPath, "<name>.swreplay", nullptr );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "ReplayServer" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bSessionRunning || _arrReplayPath.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ReplayServer" ) } ) )
                _viewModel.startReplayServer( _arrReplayPath.c_str() );
        }
        // 한 틱씩 진행은 떠 있는 서버가 있을 때만 — 전용 서버는 멈춘 채 떠서 `step` 만큼만 돈다.
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bSessionRunning == false );
            EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldStepEm" ) ).applyToNextItem();
            EditorWidgets::inputInt( SW_WIDGET_ID( "##SyncReplayStep" ), &_replayStepCount, 1, 10 );
            _replayStepCount = _replayStepCount < 1 ? 1 : _replayStepCount;
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Step" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Step" ) } ) )
                _viewModel.stepServer( _replayStepCount );
        }
    }

    void MultiplayerSyncTab::drawTab( const MultiplayerTabContext& /*context*/ )
    {
        _viewModel.poll();
        _viewModel.gather( _viewState );
        // 어느 줄의 이력을 읽을지 — 씬 줄(`scene`) 말고 키트가 더한 줄(`destruction` · `rollback`)도 같은 비교를 탄다. 읽는 단추를 누를 때 이 이름을 쓴다.
        // 칸은 처음 한 번만 모델 값으로 채운다 — 비었을 때마다 채우면 지운 칸이 다시 찼다. 이름은 Enter · 칸을 떠날 때 건다(치는 글자마다 걸면 덜 친 이름이 오류 줄을 채웠다).
        if ( _bChannelNameLoaded == SW_FALSE )
        {
            _channelName        = _viewState._hashChannel;
            _bChannelNameLoaded = SW_TRUE;
        }
        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldMediumEm" ) ).applyToNextItem();
        const bool bEntered = EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##SyncChannel" ), "scene | destruction | rollback", _channelName, ImGuiInputTextFlags_EnterReturnsTrue );
        if ( bEntered || ImGui::IsItemDeactivatedAfterEdit() )
            _viewModel.setHashChannel( _channelName.c_str() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncChannel" ) );
        for ( int32 sourceIndex = 0; sourceIndex < MultiplayerSyncViewModel::kSourceCount; ++sourceIndex )
        {
            drawSource( sourceIndex );
        }
        ImGui::Separator();
        drawReplay();
        if ( _viewState._error.empty() == false )
            EditorThemeUtil::textError( _viewState._error.c_str() );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Compare" ) } ) )
            _viewModel.compare();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncCompare" ) );
        if ( _viewState._comparisonText.empty() == false )
        {
            ImGui::SameLine();
            ImGui::TextUnformatted( _viewState._comparisonText.c_str() );
        }
        // 어긋난 틱 근처에서 두 서버를 pause 한 채 누른다 — 두 서버의 현재 오브젝트 해시를 다시 받아 다른 오브젝트를 짚는다.
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "WhichObjectsDiffer" ) } ) )
            _viewModel.startObjectCompare();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "SyncObjects" ) );
        if ( _viewState._bObjectComparison != SW_FALSE )
        {
            fixed_string<constant::buffer::kMax64> text;
            text.assignFormat( "tick %#", _viewState._objectTick );
            ImGui::TextUnformatted( text.c_str() );
            if ( _viewState._listDifferingObject.empty() )
                ImGui::TextUnformatted( "every named object matches" );
            for ( const string& name : _viewState._listDifferingObject )
            {
                ImGui::BulletText( "%s", name.c_str() );
            }
        }
    }

    SW_EDITOR_MULTIPLAYER_TAB( MultiplayerSyncTab, "sync", 400, "Sync" );
} // namespace sw::editor
