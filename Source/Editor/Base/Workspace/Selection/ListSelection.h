/**
 * @file ListSelection.h
 * @brief 번호 목록(행 · 항목 · 트랙)의 선택입니다. 단일 · 다중 선택, 범위 기준(anchor), 지금 항목(active)을 한 값에 둡니다.
 * @details 편집 모델은 이 값을 private 칸으로 들고 접근자만 엽니다. 패널 · 테스트가 번호를 바로 쓰면 목록이 줄 때 범위 밖 번호가 남는다.
 *          언리얼 `FTypedElementSelectionSet` · `SListView::GetSelectedItems`, 유니티 `Selection` · `TreeViewState.selectedIDs` 자리다.
 *          id 로 고르는 선택(씬 오브젝트 · 그래프 노드)은 `EditorSelectionSubsystem` 몫이다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 차례가 있는 목록(형제 순서 · 목록 행 · 자식 원소)에서 한 칸 움직일 쪽입니다. 화면에서 Previous 는 위, Next 는 아래입니다.
     * @details 앞 · 뒤, 위 · 아래를 bool 로 고르면 호출부가 `bUp` 과 `bDown` 처럼 반대 뜻을 섞어도 컴파일되어 열거 하나로 쓴다.
     *          언리얼 `EUINavigation::Previous/Next` 자리다. View(계층 창 · 카탈로그 문서 버튼)도 쓰므로 View 가 include 할 수 있는 목록 선택 헤더에 둔다 —
     *          형제 순서 헤더(`EditorSiblingOrder.h`)는 씬 명령이라 View 가드가 막는다.
     */
    ENUM()
    enum class StepDirection : uint8
    {
        Previous = 0, ///< 앞(위 · 이른 쪽)
        Next,         ///< 뒤(아래 · 늦은 쪽)
    };
} // namespace sw

namespace sw::editor
{
    /**
     * @class ListSelection
     * @brief 목록 번호의 선택입니다. 없음은 `kNone`(-1)입니다.
     * @details 고른 번호는 이어진 구간 하나(기준 ~ 지금, Shift · 끌기)와 낱개 번호 목록(Ctrl)의 합이다. 구간을 번호 목록으로 펼치지 않아 큰 목록(Output Log)의 끌기도 칸 둘만 고친다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API ListSelection
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr int32 kNone = -1;

        ListSelection();

        /** @brief @p index 를 @p mode 로 고릅니다. @p index 가 음수면 `Replace` · `Extend` 는 선택을 비우고 나머지는 아무 일도 하지 않습니다. */
        void select( int32 index, SelectionMode mode = SelectionMode::Replace );
        /** @brief 기준은 두고 구간 끝만 @p index 로 옮깁니다(누른 채 끌기). 낱개 번호는 남깁니다. 기준이 없으면 `select( index )` 와 같습니다. */
        void extendTo( int32 index );
        /** @brief 선택과 기준을 비웁니다. */
        void clear();

        /** @brief 고른 번호가 있으면 true 입니다. */
        [[nodiscard]] bool isSet() const { return _active != kNone; }
        /** @brief 지금 항목(마지막으로 고른 번호)입니다. 없으면 `kNone` 입니다. 단일 선택 모델은 이 값만 씁니다. */
        [[nodiscard]] int32 get() const { return _active; }
        /** @brief 지금 항목이 길이 @p count 인 목록 안이면 true 입니다. */
        [[nodiscard]] bool isActiveInRange( size_t count ) const { return 0 <= _active && static_cast<size_t>( _active ) < count; }
        /** @brief @p index 를 골랐으면 true 입니다. */
        [[nodiscard]] bool isSelected( int32 index ) const;
        /** @brief 고른 번호 수입니다. */
        [[nodiscard]] uint32 getCount() const;
        /** @brief 고른 번호 가운데 가장 작은 것입니다. 없으면 `kNone` 입니다. */
        [[nodiscard]] int32 getFirst() const;
        /** @brief 고른 번호 가운데 가장 큰 것입니다. 없으면 `kNone` 입니다. */
        [[nodiscard]] int32 getLast() const;

        /** @brief 목록이 길이 @p count 로 줄었습니다. 밖의 번호를 빼고 구간 · 지금 항목은 끝 항목으로 당깁니다. 비면 선택도 빕니다. */
        void clamp( size_t count );
        /** @brief 목록에서 @p index 항목을 지웠습니다. 그 번호는 선택에서 빠지고 뒤 번호는 하나씩 당깁니다. */
        void onItemRemoved( int32 index );
        /**
         * @brief 지금 항목을 @p list 에서 지우고 같은 번호(끝이었으면 하나 앞)를 고릅니다. 지금 항목이 범위 밖이면 false 입니다.
         * @details 목록 패널의 삭제 버튼 동작이다(유니티 ReorderableList 의 "-" 와 같이 다음 항목으로 고름이 옮겨 간다).
         */
        template <typename T>
        [[nodiscard]] bool removeActiveFrom( vector<T>& list )
        {
            if ( isActiveInRange( list.size() ) == false )
                return false;
            const int32 erased = _active;
            VectorUtil::removeAt( list, erased );
            const int32 lastIndex = static_cast<int32>( list.size() ) - 1;
            select( erased < lastIndex ? erased : lastIndex );
            return true;
        }

    private:
        /** @brief 살아 있는 구간을 낱개 번호 목록에 넣고 구간을 끕니다(Ctrl 고르기가 구간 위에 쌓일 때). */
        void commitRange();
        /** @brief 지금 항목이 고른 번호가 아니면 남은 선택 가운데 하나로 옮깁니다. 남은 것이 없으면 `kNone` 입니다. */
        void                refreshActive();
        [[nodiscard]] int32 getRangeFirst() const { return _anchor < _active ? _anchor : _active; }
        [[nodiscard]] int32 getRangeLast() const { return _anchor < _active ? _active : _anchor; }

    private:
        /// 구간 밖에서 고른 번호(오름차순, 겹치지 않음). `sw::set` 이 아닌 까닭: 항목을 지우면 뒤 번호를 제자리에서 하나씩 당기고(`onItemRemoved`) 구간과 겹친 수를 반복자 뺄셈으로 세는데, 집합은 키를 못 고치고 반복자가 양방향이다.
        vector<int32> _listIndex;
        PROPERTY( NoSave )
        int32                  _anchor;       ///< 범위 기준 번호
        int32                  _active;       ///< 지금 항목
        uint8                  _bRange   : 1; ///< 기준 ~ 지금 구간이 선택에 들어 있다
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw::editor
