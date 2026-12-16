#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Multiplayer/IMultiplayerTab.h"
#include "Editor/Panels/Multiplayer/Model/MultiplayerInspectorViewModel.h"
#include "Editor/Panels/Multiplayer/Model/MultiplayerSessionViewModel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct MultiplayerInspectorTabInternal
        {
            /** @brief 하이어라키 · 값 칸이 차지하는 높이(남은 높이에 대한 비율)입니다. 나머지는 입력줄 결과입니다. */
            static constexpr float32 kTreeHeightRatio = 0.6f;
            /** @brief 하이어라키 칸의 너비(창 너비에 대한 비율)입니다. */
            static constexpr float32 kTreeWidthRatio = 0.4f;

            /** @brief 입력줄의 Tab 자동완성입니다 — 첫 낱말을 검사기가 `help` 로 받은 명령 이름으로 채웁니다. 여럿이면 겹치는 머리까지 채웁니다. 사용자 자료는 탭의 ViewModel 입니다. */
            static int32 onCommandLineEdit( ImGuiInputTextCallbackData* pData )
            {
                if ( pData->EventFlag != ImGuiInputTextFlags_CallbackCompletion )
                    return 0;
                const string_view line( pData->Buf, static_cast<size_t>( pData->BufTextLen ) );
                if ( line.find( ' ' ) != string_view::npos )
                    return 0; // 이름 뒤(인자)는 채우지 않는다
                vector<string> listName;
                static_cast<const MultiplayerInspectorViewModel*>( pData->UserData )->collectCompletions( line, listName );
                if ( listName.empty() )
                    return 0;
                string common = listName.front();
                for ( const string& name : listName )
                {
                    const size_t shorter = MathUtil::min( common.size(), name.size() );
                    size_t       length  = 0;
                    while ( length < shorter && common[length] == name[length] )
                    {
                        ++length;
                    }
                    common.resize( length );
                }
                if ( listName.size() == 1 )
                    common += ' ';
                if ( common.size() > line.size() )
                {
                    pData->DeleteChars( 0, pData->BufTextLen );
                    pData->InsertChars( 0, common.c_str() );
                }
                return 0;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class MultiplayerInspectorTab
     * @brief Inspector 탭 — 전용 서버의 하이어라키(`scene.tree`) · 컴포넌트 값(`object.dump`)을 보이고 개발 명령 입력줄을 디버그 채널로 보냅니다(서버 디버깅 S3).
     * @details 언리얼 PIE 의 서버 월드 아웃라이너에 해당. 세션이 띄운 전용 서버에는 세션이 고른 포트 · 토큰으로 붙고, 이미 떠 있는 서버에는 주소 · 토큰으로 붙는다.
     *          값은 `MultiplayerInspectorViewModel::gather` 가 모으고 붙기 · 읽기 · 입력줄은 그 명령이다(MVVM 계약). 리슨 호스트(App)는 채널을 열지 않아 이 탭의 대상이 아니다.
     */
    class MultiplayerInspectorTab final : public IMultiplayerTab
    {
    public:
        MultiplayerInspectorTab();

        void drawTab( const MultiplayerTabContext& context ) override;

    private:
        /** @brief 연결 줄 — 세션 서버에 붙기 · 주소로 붙기 · 끊기 · 새로 읽기입니다. */
        void drawConnection( const MultiplayerSessionViewState& session );
        /** @brief 하이어라키 표와 고른 오브젝트의 값입니다. */
        void drawTreeAndValues( float32 height );
        /** @brief 하이어라키 표의 한 줄입니다. 눌러 고른 이름을 @p inoutPickedName 에 둡니다(값은 표를 닫은 뒤 묻는다). */
        void drawObjectRow( const MultiplayerInspectorObjectRow& row, string& inoutPickedName );
        /** @brief 입력줄 결과와 입력줄입니다. */
        void drawConsole();

    private:
        MultiplayerInspectorViewModel           _viewModel;
        MultiplayerInspectorViewState           _viewState;
        fixed_string<constant::buffer::kMax64>  _address;                 ///< 주소로 붙기 — `127.0.0.1:<포트>`(편집 필드)
        fixed_string<constant::buffer::kMax128> _token;                   ///< 주소로 붙기 — 토큰(편집 필드)
        fixed_string<constant::buffer::kMax512> _commandLine;             ///< 입력줄(편집 필드)
        uint8                                   _bScrollConsoleToEnd : 1; ///< 새 결과가 왔으니 다음 그리기에서 끝으로 스크롤
    };
} // namespace sw::editor

namespace sw::editor
{
    MultiplayerInspectorTab::MultiplayerInspectorTab()
        : _viewModel{}
        , _viewState{}
        , _address{}
        , _token{}
        , _commandLine{}
        , _bScrollConsoleToEnd{ SW_FALSE }
    {
    }

    void MultiplayerInspectorTab::drawConnection( const MultiplayerSessionViewState& session )
    {
        const bool bSessionChannel = session._bRunning != SW_FALSE && session._debugChannelPort != 0;
        if ( _viewState._bConnected != SW_FALSE )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "ConnectedTo", TextArgumentList().addText( "address", _viewState._remoteAddress ) ).c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Disconnect" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Disconnect" ) } ) )
                _viewModel.disconnect();
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Refresh" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
                _viewModel.refresh();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "InspectorRefresh" ) );
        }
        else if ( bSessionChannel )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "SessionServerDebugChannel", TextArgumentList().addInteger( "debugChannelPort", static_cast<int64>( session._debugChannelPort ) ) ).c_str() );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Connect" ) } ) )
                _viewModel.connectToSession();
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorMultiplayer", "InspectorNoChannel" ) );
        }
        if ( _viewState._bConnected == SW_FALSE && _viewState._lastError.empty() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "LastError", TextArgumentList().addText( "error", _viewState._lastError ) ).c_str() );

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "AttachByAddress" ) } ) )
        {
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMultiplayer", "InspectorAttach" ) );
            EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##InspectorAddress" ), "127.0.0.1:<port>", _address.data(), _address.capacity() );
            ImGui::SameLine();
            EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##InspectorToken" ), "token", _token.data(), _token.capacity(), ImGuiInputTextFlags_Password );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Attach" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Attach" ) } ) )
                _viewModel.attachByAddress( _address.c_str(), _token.c_str() );
        }
    }

    void MultiplayerInspectorTab::drawTreeAndValues( float32 height )
    {
        const float32 treeWidth = ImGui::GetContentRegionAvail().x * MultiplayerInspectorTabInternal::kTreeWidthRatio;
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##InspectorTree", EditorSize{ EditorWidth::measured( treeWidth ), EditorHeight::measured( height ) }, ImGuiChildFlags_Borders ) )
        {
            // 덤프가 고른 이름을 바꾸므로 고를 이름을 모아 두었다가 테이블을 닫은 뒤 묻는다(요청은 테이블을 다시 채우지 않지만 순서를 분명히 한다).
            string pickedName;
            if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##InspectorObjects", { { "Name" }, { "Parent" }, { "Components" } },
                                                                                 ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY ) )
            {
                EditorVirtualList virtualList( static_cast<int32>( _viewState._listObjectRow.size() ) ); // 보이는 줄만 그린다 — 서버 하이어라키는 오브젝트 수천 개다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        drawObjectRow( _viewState._listObjectRow[static_cast<size_t>( rowIndex )], pickedName );
                    }
                }
            }
            if ( pickedName.empty() == false )
                _viewModel.selectObject( pickedName ); // 값은 다음 프레임에 모은다
        }
        ImGui::SameLine();
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##InspectorValues", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( height ) }, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            if ( _viewState._selectedName.empty() )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "PickAnObjectOnTheLeft" ) );
            else
                ImGui::TextUnformatted( _viewState._dumpText.c_str() );
        }
    }

    void MultiplayerInspectorTab::drawObjectRow( const MultiplayerInspectorObjectRow& row, string& inoutPickedName )
    {
        ImGui::TableNextColumn();
        const bool bNamed    = row._bNamed != SW_FALSE;
        const bool bSelected = bNamed && row._name == _viewState._selectedName;
        {
            const EditorIDScope idScope( row._objectID );
            EditorStyleScope    textColor;
            if ( row._bActive == SW_FALSE )
                textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } );
            if ( EditorWidgets::drawSelectable( { row._name.c_str(), bSelected, EditorSelectableFlags::SpanAllColumns } ) && bNamed )
                inoutPickedName = row._name;
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted( row._parentName.c_str() );
        ImGui::TableNextColumn();
        ImGui::TextUnformatted( row._components.c_str() );
    }

    void MultiplayerInspectorTab::drawConsole()
    {
        const float32 commandHeight = ImGui::GetFrameHeightWithSpacing();
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##InspectorConsole", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( commandHeight ) }, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( _viewState._listConsoleLine.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 lineIndex = virtualList.getBegin(); lineIndex < virtualList.getEnd(); ++lineIndex )
                {
                    ImGui::TextUnformatted( _viewState._listConsoleLine[static_cast<size_t>( lineIndex )].c_str() );
                }
            }
            if ( _bScrollConsoleToEnd )
                ImGui::SetScrollHereY( 1.0f );
            _bScrollConsoleToEnd = SW_FALSE;
        }
        constexpr ImGuiInputTextFlags kFlags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion;
        EditorWidth::fill().applyToNextItem();
        const bool bEntered = EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##InspectorCommand" ), SW_LOCKEY( "EditorMultiplayer", "InspectorConsoleHint" ), _commandLine.data(),
                                                                _commandLine.capacity(), kFlags, &MultiplayerInspectorTabInternal::onCommandLineEdit, &_viewModel );
        if ( bEntered )
        {
            _viewModel.execute( _commandLine.c_str() ); // 결과(오류 포함)는 결과 줄에 남는다 — 다음 프레임에 모은다
            _commandLine.clear();
            _bScrollConsoleToEnd = SW_TRUE;
            ImGui::SetKeyboardFocusHere( -1 );
        }
    }

    void MultiplayerInspectorTab::drawTab( const MultiplayerTabContext& context )
    {
        _viewModel.gather( _viewState );
        drawConnection( *context._pState );
        if ( _viewState._bConnected == SW_FALSE )
            return;
        ImGui::Separator();
        const float32 treeHeight = ImGui::GetContentRegionAvail().y * MultiplayerInspectorTabInternal::kTreeHeightRatio;
        drawTreeAndValues( treeHeight );
        drawConsole();
    }

    SW_EDITOR_MULTIPLAYER_TAB( MultiplayerInspectorTab, "inspector", 250, "Inspector" );
} // namespace sw::editor
