/**
 * @file EditorVirtualList.h
 * @brief 길이가 묶이지 않는 목록(기록 · 검사 결과 · 전역 변수 · 팔레트 · 로그 · 표)을 보이는 줄만 그리는 공용 위젯입니다. 화면 밖 줄은 높이만 둔다.
 * @details 목록을 그리는 길이 하나여야 가상화를 빠뜨리지 않는다 — Slate `SListView` · UI Toolkit `ListView` 는 가상화가 기본이라 안 쓰는 길이 없다. ImGui 는 손으로 켜야 해서
 *          패널마다 `ImGuiListClipper` 를 직접 쓰거나(일부) 전부 그렸다(나머지). 계층 · 프로퍼티 그리드는 ViewModel 이 줄 높이 구간을 내는 다른 길이다(`HierarchyViewModel`).
 *          줄 높이가 같은 목록만 받는다(UI Toolkit `ListView` 의 FixedHeight · ImGui 클리퍼). 높이가 다른 긴 목록은 거르기 때문에 어차피 모든 줄을 도는 계층 · 프로퍼티 그리드뿐이고,
 *          그 둘은 ViewModel 이 잰 높이로 화면 밖 줄을 건너뛴다 — 높이 구간의 이진 탐색을 여기 두면 쓰는 곳이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/GUI/EditorChrome.h"

struct ImGuiListClipper;

namespace sw::editor
{
    /**
     * @class EditorVirtualList
     * @brief 줄 @p rowCount 개 가운데(번호는 ImGui 와 같은 int32) 이번 프레임에 보이는 구간만 돌게 합니다. `while ( list.step() ) for ( row = list.getBegin(); row < list.getEnd(); ++row )` 로 쓴다.
     * @details 한 프레임 한 목록에 하나를 쓰고 버린다. 키보드로 고른 줄처럼 화면 밖이어도 그려야 하는 줄은 `includeItemByIndex` 로 넣는다(`SetScrollHereY` 가 그 줄에서 돈다).
     */
    class SW_EDITOR_API EditorVirtualList final
    {
    public:
        /** @param rowHeight 줄 높이. `inherit` 면 첫 줄을 그려 잰다 — 타일 격자처럼 한 줄이 여러 항목이면 넘긴다. */
        explicit EditorVirtualList( int32 rowCount, const EditorHeight& rowHeight = EditorHeight::inherit() );
        ~EditorVirtualList();
        EditorVirtualList( const EditorVirtualList& )            = delete;
        EditorVirtualList& operator=( const EditorVirtualList& ) = delete;

        /** @brief 화면 밖이어도 이 줄을 그리게 합니다(첫 `step` 전에 부른다). 범위 밖 번호는 무시한다. */
        void includeItemByIndex( int32 rowIndex );
        /** @brief 다음 구간으로 갑니다. 그릴 구간이 더 없으면 false 입니다. */
        [[nodiscard]] bool step();
        /** @brief 이번 구간의 첫 줄입니다. */
        int32 getBegin() const { return _begin; }
        /** @brief 이번 구간의 끝(포함하지 않음)입니다. */
        int32 getEnd() const { return _end; }

    private:
        /** @brief `ImGuiListClipper` 가 들어갈 자리의 크기입니다. imgui 를 헤더에 들이지 않으려고 자리만 잡고, .cpp 의 `static_assert` 가 모자라면 컴파일을 멈춘다. */
        static constexpr size_t kClipperStorageSize = 64;

        ImGuiListClipper* _pClipper; ///< `_clipperStorage` 안에 지은 클리퍼(목록마다 프레임마다 힙을 쓰지 않는다)
        int32             _rowCount;
        int32             _begin;
        int32             _end;
        alignas( 8 ) uint8 _clipperStorage[kClipperStorageSize];
    };

    /**
     * @class EditorListScrollFollow
     * @brief 키로 고른 줄을 고른 줄이 바뀐 프레임에만 화면 안으로 스크롤하게 합니다. 목록을 그리는 패널 · 팝업이 멤버로 든다.
     * @details 고른 줄에서 프레임마다 `SetScrollHereY` 를 부르면 휠 · 스크롤 막대로 옮긴 자리를 다음 프레임이 고른 줄로 되돌린다(Quick Open 결과 목록).
     *          VS Code Quick Open · 언리얼 목록 뷰(`SListView::RequestScrollIntoView`)도 선택이 바뀔 때 한 번만 스크롤을 청한다.
     */
    class EditorListScrollFollow final
    {
    public:
        /** @brief 고른 줄 @p rowIndex 가 지난번에 스크롤한 줄과 다르면 기억하고 true 입니다. true 일 때만 그 줄에서 스크롤한다. */
        [[nodiscard]] bool takeScrollTo( int32 rowIndex )
        {
            if ( _scrolledIndex.has_value() && *_scrolledIndex == rowIndex )
                return false;
            _scrolledIndex = rowIndex;
            return true;
        }
        /** @brief 목록을 새로 열었습니다 — 고른 줄을 다시 한 번 스크롤한다. */
        void reset() { _scrolledIndex = nullopt; }

    private:
        optional<int32> _scrolledIndex;
    };
} // namespace sw::editor
