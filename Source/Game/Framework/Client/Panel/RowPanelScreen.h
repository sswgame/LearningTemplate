/**
 * @file RowPanelScreen.h
 * @brief 줄 목록으로 고치는 화면입니다(스킬 트리 · 매크로 편집). 줄은 연 쪽이 만들고, 누른 줄의 번호를 연 쪽에 알립니다.
 * @details 문서가 갖출 위젯: 가상 목록 `Rows`(`ListViewWidget`)와 명령 `Close` 단추. 줄마다 게임 화면 클래스를 짓지 않으려는 공통 틀이다(언리얼의 `ListView` 행 위젯 재사용).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    class UISubsystem;

    /** @struct PanelRow @brief 화면의 한 줄입니다. `_verb` · `_argument` · `_id` 는 줄을 만든 쪽이 눌림을 풀 때 씁니다. */
    struct PanelRow
    {
        string        _label{};
        hashed_string _id{};
        int32         _verb{ 0 }; ///< 0 은 누를 수 없는 머리 줄입니다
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
        static constexpr const utf8* kRowsName = "Rows";

        /** @brief 지금 줄 목록을 채웁니다. */
        using RowSource = Delegate<void( vector<PanelRow>& )>;
        /** @brief 누른 줄의 번호(줄 목록의 자리)를 받습니다. */
        using RowAction = Delegate<void( int32 )>;

        RowPanelScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~RowPanelScreen() override;

        /** @brief 문서 @p documentPath 로 화면을 엽니다. 열지 못하면 무효 핸들입니다. 두 함수의 주인은 화면보다 오래 살아야 합니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, const RowSource& source, const RowAction& action );

        bool onCommand( const hashed_string& command, Widget& source ) override;

    private:
        [[nodiscard]] bool buildList();
        void               refresh();

    private:
        RowSource        _source;
        RowAction        _action;
        vector<PanelRow> _listRow;
    };
} // namespace sw
