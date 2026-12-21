/**
 * @file UIAccessibilitySnapshot.h
 * @brief 화면의 위젯 트리에서 스크린 리더가 읽을 접근성 트리를 뽑습니다(이름 · 역할 · 상태 · 화면 사각형을 가진 노드의 읽는 순서 목록).
 * @details 위젯 트리가 아니라 스냅샷이다 — 브리지(플랫폼 접근성 API)가 프레임 시점의 값을 읽고, 노드는 (화면 핸들, 위젯 번호)로 위젯을 다시 찾아 스스로 값을 새로 읽을 수도 있다.
 *          보이는 위젯만 들어가고(`Collapsed` · `Hidden` · 불투명도 0 은 자손까지 뺀다), 역할이 `None` 인 위젯은 노드를 만들지 않고 자손이 가장 가까운 노드 조상 아래로 올라온다.
 *          단추처럼 안의 글이 이름이 되는 위젯은 잎이다(`describeAccessible` 이 `_bLeaf` 를 켠다) — 안의 글을 노드로 또 내지 않는다. 읽는 순서는 트리 순서(자식 순서)다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

namespace sw
{
    class Widget;
    class WidgetTree;

    /** @brief 접근성 트리의 노드 하나입니다. */
    struct AccessibleNode
    {
        WidgetID         _widget{ kInvalidWidgetID }; ///< 위젯 토큰입니다(`WidgetID`).
        uint32           _screen{ 0 };                ///< 위젯이 속한 화면 핸들입니다(`UIScreenHandle`, 0 은 화면 없음).
        optional<uint32> _parent{};                   ///< 가장 가까운 노드 조상의 목록 번호입니다(비어 있으면 접근성 루트 바로 아래).
        float4           _bounds{};                   ///< 화면 사각형입니다(x, y, 너비, 높이, UI 단위·뷰포트 원점 기준).
        AccessibleInfo   _info{};

        // 아래 다섯 칸은 `UIAccessibilitySnapshot::appendNode` 가 채운다(읽는 쪽이 목록을 훑지 않고 이웃으로 바로 간다). 손으로 쓰지 않는다.
        optional<uint32> _firstChild{};       ///< 첫째 자식의 목록 번호입니다.
        optional<uint32> _lastChild{};        ///< 마지막 자식의 목록 번호입니다.
        optional<uint32> _previousSibling{};  ///< 같은 부모의 앞 형제입니다.
        optional<uint32> _nextSibling{};      ///< 같은 부모의 뒤 형제입니다.
        uint32           _indexInParent{ 0 }; ///< 부모의 자식 가운데 몇째인지(0 부터)입니다.
    };
} // namespace sw

namespace sw
{
    /** @brief 한 번 뽑은 접근성 트리입니다. 노드는 읽는 순서이고 부모가 자식보다 앞에 온다. */
    struct SW_API UIAccessibilitySnapshot
    {
        vector<AccessibleNode> _listNode{};
        optional<uint32>       _focusedNode{}; ///< 포커스 위젯의 노드 번호입니다(없으면 비어 있다).
        optional<uint32>       _firstRoot{};   ///< 접근성 루트 바로 아래 첫 노드입니다(화면마다 `appendTree` 가 이어 붙여 루트 형제는 화면을 건넌다).
        optional<uint32>       _lastRoot{};    ///< 접근성 루트 바로 아래 마지막 노드입니다.
        /// 위젯 토큰 키(`WidgetID::getKey`) → 노드 번호입니다. 노드가 토큰을 들고 있어 키는 스냅샷 동안 고유하다.
        unordered_map<uint64, uint32> _mapWidgetKeyToNode{};

        void clear()
        {
            _listNode.clear();
            _focusedNode.reset();
            _firstRoot.reset();
            _lastRoot.reset();
            _mapWidgetKeyToNode.clear();
        }
        /** @brief @p node 를 목록 끝에 더하고 부모 · 형제 이음과 위젯 색인을 맺습니다. 노드의 이음 칸은 덮어 쓰며, @p node 의 `_parent` 는 이미 더한 노드여야 합니다. 새 노드 번호를 돌려줍니다. */
        uint32 appendNode( AccessibleNode node );
        /** @brief (화면, 위젯)의 노드 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findNode( uint32 screen, const WidgetID& widget ) const;
        /** @brief (화면, 위젯 토큰 키 `WidgetID::getKey`)의 노드 번호입니다 — 글자 경로에서 읽은 키로 찾는 쪽(AT-SPI)이 쓴다. 없으면 비어 있습니다. */
        optional<uint32> findNodeByWidgetKey( uint32 screen, uint64 widgetKey ) const;
        /** @brief 점 @p position (UI 단위)을 담는 맨 위 화면의 가장 깊은 노드입니다. 화면은 위에서 아래로 놓여 있어 점을 담는 첫 화면 안에서만 고릅니다. 없으면 비어 있습니다. */
        optional<uint32> findNodeAt( const float2& position ) const;
        /** @brief 노드 @p parent(비어 있으면 루트)의 자식 중 첫째(@p bFirst)나 마지막입니다. 없으면 비어 있습니다. */
        optional<uint32> findChild( const optional<uint32>& parent, bool bFirst ) const;
        /** @brief 노드 @p node 와 부모가 같은 이웃(@p bForward 면 다음, 아니면 앞)입니다. 없으면 비어 있습니다. */
        optional<uint32> findSibling( uint32 node, bool bForward ) const;
        /** @brief 노드 @p parent(비어 있으면 루트)의 자식들을 읽는 순서로 돌려줍니다. */
        vector<uint32> collectChildren( const optional<uint32>& parent ) const;
        /** @brief 노드 @p parent(비어 있으면 루트)의 자식 수입니다(목록을 만들지 않는다). */
        uint32 countChildren( const optional<uint32>& parent ) const;
        /** @brief 노드 @p parent(비어 있으면 루트)의 @p index 째(0 부터) 자식입니다. 없으면 비어 있습니다. */
        optional<uint32> findChildAt( const optional<uint32>& parent, uint32 index ) const;
        /** @brief 노드 @p node 가 부모의 자식 가운데 몇째인지(0 부터) 돌려줍니다. */
        uint32 computeIndexInParent( uint32 node ) const;

        // 접근성 트리를 뽑는 도구입니다.
        /**
         * @brief @p tree 의 보이는 위젯을 읽는 순서로 @p inoutSnapshot 뒤에 덧붙입니다.
         * @param screen          트리가 속한 화면 핸들입니다(노드에 적는다).
         * @param focusedWidget   이 트리에서 포커스를 가진 위젯입니다(없으면 `kInvalidWidgetID`). 그 노드에 포커스 상태가 켜지고 `_focusedNode` 가 정해진다.
         */
        static void appendTree( const WidgetTree& tree, uint32 screen, WidgetID focusedWidget, UIAccessibilitySnapshot& inoutSnapshot );
        /** @brief @p root 아래 글 위젯의 보이는 글을 트리 순서로 공백 하나로 이어 돌려줍니다(단추의 이름). 글이 없으면 빈 문자열입니다. */
        [[nodiscard]] static string collectLabel( Widget& root );
    };
} // namespace sw
