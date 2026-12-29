/**
 * @file RowPanelScreen.h
 * @brief 줄 목록으로 고치는 화면입니다(스킬 트리 · 매크로 편집). 줄은 연 쪽이 만들고, 누른 줄의 번호를 연 쪽에 알립니다.
 * @details 문서가 갖출 위젯: 가상 목록 `Rows`(`ListViewWidget`). 닫을 수 있는 화면은 명령 `Close` 단추를, 글을 받는 화면은 글 칸 `Input`(`TextInputWidget`)을 더한다. 줄마다 게임 화면 클래스를 짓지 않으려는 공통 틀이다(언리얼의 `ListView` 행 위젯 재사용).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;
    class UISubsystem;

    /**
     * @struct PanelRow
     * @brief 화면의 한 줄입니다. `_command` 는 누르면 부를 함수의 이름이고 `_id` · `_argument` 가 그 인자입니다(`RowPanelScreen::runCommand`).
     * @details 명령 하나는 줄을 만든 컴포넌트의 반사 함수 하나(`FUNCTION() bool 이름( const hashed_string& id, int32 argument )`)다. 번호 상수 · 열거 · `switch` 를 두지 않는다 —
     *          명령을 더할 때 쓰는 것은 그 함수 하나이고, 줄 · 자동화 · 리플레이는 함수 이름을 싣는다(번호는 끼워 넣으면 뜻이 바뀐다). 언리얼의 `UFUNCTION` 이름 호출 자리다.
     *          줄의 이름은 `SW_FUNCTION_NAME_TEXT` 로 적는다. 리플레이가 바이트로 다시 부르는 명령은 `FUNCTION( Command )` 를 더 단다(`GameCommandCall`).
     */
    struct PanelRow
    {
        /** @brief 줄 번호로 눌림을 푸는 화면(선택지 · 연락처 · 창구)이 누를 수 있는 줄에 싣는 표식입니다. 함수 이름이 아닙니다. */
        static constexpr const utf8* kIndexed = "Indexed";

        string        _label{};
        hashed_string _id{};
        hashed_string _command{}; ///< 비면 누를 수 없는 머리 줄입니다
        int32         _argument{ 0 };
        bool          _bEnabled{ true };
        string        _iconPath{}; ///< 줄 앞의 그림(텍스처 참조). 비면 그림 칸을 접는다

        /** @brief 함수 이름 @p pCommand 의 `_command` 입니다. nullptr 이면 누를 수 없는 줄의 빈 이름입니다. */
        static hashed_string makeCommand( const utf8* pCommand ) { return pCommand != nullptr ? hashed_string( pCommand ) : hashed_string{}; }
    };

    /**
     * @class RowPanelScreen
     * @brief 연 쪽의 줄을 보이는 화면입니다. 줄 단추의 명령은 `ClickRow` 입니다.
     */
    REFLECT( Abstract )
    class SW_GAME_API RowPanelScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        static constexpr const utf8* kRowsName  = "Rows";
        static constexpr const utf8* kInputName = "Input";

        /** @brief 지금 줄 목록을 채웁니다. */
        using FillRowsDelegate = Delegate<void( vector<PanelRow>& )>;
        /** @brief 누른 줄의 번호(줄 목록의 자리)를 받습니다. */
        using RowClickedDelegate = Delegate<void( int32 )>;
        /** @brief 줄의 원천이 바뀔 때마다 달라지는 수입니다. */
        using RowRevisionDelegate = Delegate<uint64()>;

        RowPanelScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~RowPanelScreen() override;

        /**
         * @brief 문서 @p documentPath 로 화면을 열어 쥔 값을 돌려줍니다. 줄은 @p owner 의 @p kFillRows 가 만들고 누른 번호는 @p kRowClicked 가 받습니다.
         * @details 돌려받은 값은 @p owner 의 멤버에 둡니다(화면이 주인보다 오래 살지 않는다). 열지 못하면 빈 값입니다.
         *          줄이 누름 밖에서도 바뀌는 화면(비동기 답)은 @p revision 을 줍니다. 그 수가 달라지면 다시 그립니다.
         */
        template <auto kFillRows, auto kRowClicked, typename TOwner>
        [[nodiscard]] static UIOwnedScreen openOwned( UISubsystem& ui, string_view documentPath, TOwner& owner, const RowRevisionDelegate& revision = RowRevisionDelegate{} )
        {
            const FillRowsDelegate   source = SW_DELEGATE_METHOD( FillRowsDelegate, kFillRows, &owner );
            const RowClickedDelegate action = SW_DELEGATE_METHOD( RowClickedDelegate, kRowClicked, &owner );
            return UIOwnedScreen( ui, open( ui, documentPath, source, action, revision ) );
        }
        /** @brief 누른 줄의 명령을 @p owner 에 부르는 화면입니다(`pressRow`). 거절되면 다시 만든 줄이 지금 상태를 보입니다. */
        template <auto kFillRows, typename TOwner>
        [[nodiscard]] static UIOwnedScreen openOwned( UISubsystem& ui, string_view documentPath, TOwner& owner )
        {
            const FillRowsDelegate   source = SW_DELEGATE_METHOD( FillRowsDelegate, kFillRows, &owner );
            const RowClickedDelegate action = SW_DELEGATE_LAMBDA( RowClickedDelegate, [&owner]( int32 row )
            { (void)pressRow<kFillRows>( owner, row ); } );
            return UIOwnedScreen( ui, open( ui, documentPath, source, action, RowRevisionDelegate{} ) );
        }

        /** @brief 화면 명령(`UIScreen::runCommand`)입니다. 누른 줄 단추(`getCommandSource`)의 번호를 연 쪽에 알리고 줄을 다시 채웁니다. 줄의 일 자체는 연 쪽 컴포넌트의 줄 명령이다(아래 `runCommand`). */
        FUNCTION( Category = "Row Panel Command", Tooltip = "Tell the opener which row was pressed" )
        void clickRow();
        void onTick( float32 deltaSeconds ) override;

        /** @brief @p listRow 에서 명령이 @p command 인 줄 가운데 @p nth 번째(0 부터)의 자리입니다. 없으면 nullopt 입니다(자동화가 줄을 고를 때 씁니다). */
        static optional<int32> findNthRow( const vector<PanelRow>& listRow, const hashed_string& command, int32 nth );
        /**
         * @brief 줄을 만든 컴포넌트 @p owner 의 반사 함수 @p command 를 `( id, argument )` 로 부르고 그 답을 돌려줍니다.
         * @details 받는 것은 `bool 이름( const hashed_string&, int32 )` 꼴의 `FUNCTION()` 뿐이다 — 그 형식에 없는 이름 · 다른 꼴이면 오류를 남기고 false 다
         *          (리플레이 바이트의 이름으로 다른 반사 함수를 부르지 못한다).
         */
        [[nodiscard]] static bool runCommand( Component& owner, const hashed_string& command, const hashed_string& id, int32 argument );
        /**
         * @brief 화면 없이 줄 @p row 를 누릅니다: 범위 안의 켜진 명령 줄이면 그 줄의 명령을 @p owner 에 부릅니다(`runCommand`).
         * @return 누를 수 없는 줄이거나 명령이 거절하면 false 입니다. 명령이 @p rows 를 다시 만들어도 됩니다.
         */
        [[nodiscard]] static bool pressRow( Component& owner, const vector<PanelRow>& listRow, int32 row );
        /** @brief @p owner 의 @p kFillRows 로 지금 줄을 다시 만들어 줄 @p row 를 누릅니다(개발 명령 · 시나리오의 `pick…Row`). */
        template <auto kFillRows, typename TOwner>
        [[nodiscard]] static bool pressRow( TOwner& owner, int32 row )
        {
            vector<PanelRow> listRow;
            ( owner.*kFillRows )( listRow );
            return pressRow( owner, listRow, row );
        }

        /**
         * @brief @p owner 의 @p kFillRows 로 지금 줄을 다시 만들어, 명령이 @p command 인 @p nth 번째(0 부터) 줄의 자리를 @p kRowClicked 에 넘깁니다.
         * @details 누름을 따로 받는 화면(`openOwned<채우기, 누름>`)을 자동화가 누르는 자리다. 줄의 켜짐은 보지 않는다 — 받은 쪽이 거절한다.
         * @return 그런 줄이 없으면 false 입니다.
         */
        template <auto kFillRows, auto kRowClicked, typename TOwner>
        [[nodiscard]] static bool pressNthRow( TOwner& owner, const hashed_string& command, int32 nth )
        {
            vector<PanelRow> listRow;
            ( owner.*kFillRows )( listRow );
            const optional<int32> row = findNthRow( listRow, command, nth );
            if ( row.has_value() == false )
                return false;
            ( owner.*kRowClicked )( *row );
            return true;
        }

        /** @brief 연 화면 @p screen 의 글 칸 `Input`(`TextInputWidget`) 글입니다. 화면이 닫혔거나 글 칸이 없는 문서면 빈 글입니다. */
        static string getInputText( const UIOwnedScreen& screen );
        /** @brief 연 화면 @p screen 의 글 칸에 @p text 를 넣습니다(사람이 친 것과 같은 자리 — 자동화가 씁니다). 화면이 닫혔거나 글 칸이 없으면 false 입니다. */
        [[nodiscard]] static bool setInputText( const UIOwnedScreen& screen, string_view text );

    private:
        /** @brief 화면을 엽니다. 열지 못하면 무효 핸들입니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, const FillRowsDelegate& source, const RowClickedDelegate& action, const RowRevisionDelegate& revision );
        [[nodiscard]] bool    populateList();
        void                  refresh();

    private:
        FillRowsDelegate    _source;
        RowClickedDelegate  _action;
        RowRevisionDelegate _revision;
        vector<PanelRow>    _listRow;
        uint64              _shownRevision; ///< 마지막으로 그린 때의 `_revision`
    };
} // namespace sw
