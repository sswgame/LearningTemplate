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

#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    class UISubsystem;

    /** @struct PanelRow @brief 화면의 한 줄입니다. `_command` · `_argument` · `_id` 는 줄을 만든 쪽이 눌림을 풀 때 씁니다. */
    struct PanelRow
    {
        string        _label{};
        hashed_string _id{};
        int32         _command{ 0 }; ///< 0 은 누를 수 없는 머리 줄입니다
        int32         _argument{ 0 };
        bool          _bEnabled{ true };
        string        _iconPath{}; ///< 줄 앞의 그림(텍스처 참조). 비면 그림 칸을 접는다
    };

    /**
     * @class RowPanelScreen
     * @brief 연 쪽의 줄을 보이는 화면입니다. 줄 단추의 명령은 `Row` 입니다.
     */
    class SW_GAME_API RowPanelScreen : public UIScreen
    {
    public:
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

        /** @brief 문서 @p documentPath 로 화면을 엽니다. 열지 못하면 무효 핸들입니다. 두 함수의 주인은 화면보다 오래 살아야 합니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, const FillRowsDelegate& source, const RowClickedDelegate& action );
        /** @brief 줄이 누름 밖에서도 바뀌는 화면(비동기 답)입니다. @p revision 이 달라지면 다시 그립니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, const FillRowsDelegate& source, const RowClickedDelegate& action, const RowRevisionDelegate& revision );

        bool onCommand( const hashed_string& command, Widget& source ) override;
        void onTick( float32 deltaSeconds ) override;

        /** @brief @p listRow 에서 동사가 @p verb 인 줄 가운데 @p nth 번째(0 부터)의 자리입니다. 없으면 nullopt 입니다(자동화가 줄을 고를 때 씁니다). */
        static optional<int32> findNthRow( const vector<PanelRow>& listRow, int32 verb, int32 nth );

        /** @brief 문서의 글 칸 `Input`(`TextInputWidget`) 글입니다. 글 칸이 없는 문서면 빈 글입니다. */
        string getInputText() const;
        /** @brief 글 칸에 @p text 를 넣습니다(사람이 친 것과 같은 자리 — 자동화가 씁니다). 글 칸이 없으면 false 입니다. */
        [[nodiscard]] bool setInputText( string_view text );

    private:
        [[nodiscard]] bool populateList();
        void               refresh();

    private:
        FillRowsDelegate    _source;
        RowClickedDelegate  _action;
        RowRevisionDelegate _revision;
        vector<PanelRow>    _listRow;
        uint64              _shownRevision; ///< 마지막으로 그린 때의 `_revision`
    };
} // namespace sw
