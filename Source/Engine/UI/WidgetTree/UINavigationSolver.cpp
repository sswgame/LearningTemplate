#include "pch.h"

#include "Engine/UI/WidgetTree/UINavigationSolver.h"

#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct UINavigationSolverInternal
        {
            /** @brief 공간 점수에서 "그 방향으로 나아갔다" 고 보는 최소 변 이동입니다(UI 단위이며, 같은 열의 1 px 어긋남은 옆으로 보지 않습니다). */
            static constexpr float32 kMinimumEdgeAdvance = 1.0f;

            /** @brief @p widget 아래(자기 포함)의 받을 수 있는 위젯을 문서 순서로 모읍니다. 안 보이거나 꺼진 분기는 내려가지 않습니다. */
            static void collectFocusableBelow( const Widget& widget, vector<const Widget*>& inoutListWidget )
            {
                if ( widget.isVisible() == false || widget.isEnabled() == false )
                    return;
                // 내려오며 이 위젯까지의 조상이 모두 켜진 것을 이미 보았으므로 `canReceiveFocus` 처럼 조상을 다시 오르지 않는다(O(위젯 x 깊이) 를 O(위젯)으로).
                if ( widget.supportsFocus() )
                    inoutListWidget.push_back( &widget );
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    collectFocusableBelow( *child, inoutListWidget );
                }
            }

            /** @brief @p scope 위의 조상이 모두 켜져 보이는가입니다(`canReceiveFocus` 의 조상 몫). */
            static bool isAncestorChainActive( const Widget& scope )
            {
                for ( const Widget* pAncestor = scope.getParent(); pAncestor != nullptr; pAncestor = pAncestor->getParent() )
                {
                    if ( pAncestor->isEnabled() == false || pAncestor->isVisible() == false )
                        return false;
                }
                return true;
            }

            /** @brief @p scope 아래의 받을 수 있는 위젯을 문서 순서로 모읍니다. @p scope 위의 조상이 꺼졌거나 안 보이면 아무것도 모으지 않습니다(`canReceiveFocus` 와 같은 판정). */
            static void collectFocusable( const Widget& scope, vector<const Widget*>& inoutListWidget )
            {
                if ( isAncestorChainActive( scope ) )
                    collectFocusableBelow( scope, inoutListWidget );
            }

            /** @brief `collectFocusableBelow` 의 첫 위젯입니다(문서 순서). 첫 하나를 찾으면 멈춥니다. */
            static const Widget* findFirstFocusableBelow( const Widget& widget )
            {
                if ( widget.isVisible() == false || widget.isEnabled() == false )
                    return nullptr;
                if ( widget.supportsFocus() )
                    return &widget;
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    const Widget* pFound = findFirstFocusableBelow( *child );
                    if ( pFound != nullptr )
                        return pFound;
                }
                return nullptr;
            }

            /**
             * @brief 자르는 조상 밖으로 완전히 나간 위젯이면 true 입니다.
             * @details 스크롤 패널(`canScrollIntoView`)이 자른 것은 제외하지 않는다. 포커스가 가면 그 패널이 보이게 옮긴다(목록 아래로 내려가는 경우).
             */
            static bool isClippedOut( const Widget& widget )
            {
                const UIRect bounds = widget.getGeometry().computeScreenBounds();
                for ( const PanelWidget* pParent = widget.getParent(); pParent != nullptr; pParent = pParent->getParent() )
                {
                    const bool bClippedByParent = pParent->shouldClipChildren() && pParent->canScrollIntoView() == false &&
                                                  bounds.intersects( pParent->getGeometry().computeScreenBounds() ) == false;
                    if ( bClippedByParent )
                        return true;
                }
                return false;
            }

            static constexpr auto kArrOpposite = EnumArray<UINavigationDirection, UINavigationDirection>::makeKeyed( {
                {      UINavigationDirection::Up,     UINavigationDirection::Down},
                {    UINavigationDirection::Down,       UINavigationDirection::Up},
                {    UINavigationDirection::Left,    UINavigationDirection::Right},
                {   UINavigationDirection::Right,     UINavigationDirection::Left},
                {    UINavigationDirection::Next, UINavigationDirection::Previous},
                {UINavigationDirection::Previous,     UINavigationDirection::Next},
            } );

            static UINavigationDirection getOpposite( UINavigationDirection direction ) { return kArrOpposite[direction]; }

            /** @brief 방향의 수직축 틈입니다(좌우면 세로 구간, 상하면 가로 구간). */
            static float32 computePerpendicularGap( const UIRect& from, const UIRect& candidate, UINavigationDirection direction )
            {
                const bool bHorizontal = direction == UINavigationDirection::Left || direction == UINavigationDirection::Right;
                return bHorizontal ? UIRect::computeRangeGap( from.getTop(), from.getBottom(), candidate.getTop(), candidate.getBottom() )
                                   : UIRect::computeRangeGap( from.getLeft(), from.getRight(), candidate.getLeft(), candidate.getRight() );
            }

            static WidgetID findTabNeighbor( const vector<const Widget*>& listCandidate, const Widget& from, bool bForward )
            {
                const uint32 count = static_cast<uint32>( listCandidate.size() );
                if ( count == 0 )
                    return kInvalidWidgetID;
                uint32 current = count;
                for ( uint32 index = 0; index < count; ++index )
                {
                    if ( listCandidate[index] == &from )
                    {
                        current = index;
                        break;
                    }
                }
                if ( current == count ) // 범위 밖에서 왔다. 처음(앞으로) 또는 끝(뒤로)으로 간다
                    return bForward ? listCandidate[0]->getID() : listCandidate[count - 1]->getID();
                const uint32 next = bForward ? ( current + 1 ) % count : ( current + count - 1 ) % count;
                return listCandidate[next]->getID();
            }

            static WidgetID findSpatialNeighbor( const vector<const Widget*>& listCandidate, const Widget& from, UINavigationDirection direction )
            {
                const UIRect  fromRect     = from.getGeometry().computeScreenBounds();
                const float2  fromCenter   = fromRect.getCenter();
                const Widget* pBest        = nullptr;
                float32       bestScore    = 0.0f;
                float32       bestDistance = 0.0f;
                for ( const Widget* pCandidate : listCandidate )
                {
                    if ( pCandidate == &from || isClippedOut( *pCandidate ) )
                        continue;
                    const UIRect  rect  = pCandidate->getGeometry().computeScreenBounds();
                    const float32 score = UINavigationSolverInternal::computeSpatialScore( fromRect, rect, direction );
                    if ( score < 0.0f )
                        continue;
                    const float32 distance = float2::getDistanceSquared( fromCenter, rect.getCenter() );
                    // 문서 순서로 돌며 "더 작을 때만" 바꾼다. 같으면 앞의 것이 남는다(결정적).
                    const bool bBetter = pBest == nullptr || score < bestScore || ( score == bestScore && distance < bestDistance );
                    if ( bBetter )
                    {
                        pBest        = pCandidate;
                        bestScore    = score;
                        bestDistance = distance;
                    }
                }
                return pBest != nullptr ? pBest->getID() : kInvalidWidgetID;
            }

            /** @brief Wrap 에서 반대 방향으로 가장 먼 후보입니다. 수직 틈이 0 인 후보가 있으면 그 안에서만 고릅니다. */
            static WidgetID findWrapNeighbor( const vector<const Widget*>& listCandidate, const Widget& from, UINavigationDirection direction )
            {
                const UINavigationDirection opposite     = getOpposite( direction );
                const UIRect                fromRect     = from.getGeometry().computeScreenBounds();
                const Widget*               pBest        = nullptr;
                float32                     bestPrimary  = 0.0f;
                bool                        bBestAligned = false;
                for ( const Widget* pCandidate : listCandidate )
                {
                    if ( pCandidate == &from || isClippedOut( *pCandidate ) )
                        continue;
                    const UIRect  rect  = pCandidate->getGeometry().computeScreenBounds();
                    const float32 score = UINavigationSolverInternal::computeSpatialScore( fromRect, rect, opposite );
                    if ( score < 0.0f )
                        continue;
                    const float32 gap      = computePerpendicularGap( fromRect, rect, opposite );
                    const bool    bAligned = gap == 0.0f;
                    const float32 primary  = score - 2.0f * gap;
                    const bool    bBetter  = pBest == nullptr || ( bAligned && bBestAligned == false ) || ( bAligned == bBestAligned && primary > bestPrimary );
                    if ( bBetter )
                    {
                        pBest        = pCandidate;
                        bestPrimary  = primary;
                        bBestAligned = bAligned;
                    }
                }
                return pBest != nullptr ? pBest->getID() : kInvalidWidgetID;
            }

            /**
             * @brief 공간 탐색 점수입니다. 낮을수록 가깝고, 그 방향에 있지 않으면 음수(후보 아님)입니다.
             * @details 주축 거리(현재 사각형의 그 방향 변에서 후보의 맞은편 변까지이며, 겹치면 0) + 2 × 수직축 틈(두 구간이 겹치면 0)이다. 수직축에 벌점을 더 주는 것은
             *          "같은 줄이나 같은 열을 먼저" 라는 사람의 기대에 맞추기 위해서다.
             */
            static float32 computeSpatialScore( const UIRect& from, const UIRect& candidate, UINavigationDirection direction )
            {
                const float2 fromCenter      = from.getCenter();
                const float2 candidateCenter = candidate.getCenter();
                float32      primary         = 0.0f;
                switch ( direction )
                {
                    case UINavigationDirection::Right:
                    {
                        if ( candidateCenter._x <= fromCenter._x || candidate.getLeft() < from.getLeft() + UINavigationSolverInternal::kMinimumEdgeAdvance )
                            return -1.0f;
                        primary = MathUtil::max( 0.0f, candidate.getLeft() - from.getRight() );
                        break;
                    }
                    case UINavigationDirection::Left:
                    {
                        if ( candidateCenter._x >= fromCenter._x || candidate.getRight() > from.getRight() - UINavigationSolverInternal::kMinimumEdgeAdvance )
                            return -1.0f;
                        primary = MathUtil::max( 0.0f, from.getLeft() - candidate.getRight() );
                        break;
                    }
                    case UINavigationDirection::Down:
                    {
                        if ( candidateCenter._y <= fromCenter._y || candidate.getTop() < from.getTop() + UINavigationSolverInternal::kMinimumEdgeAdvance )
                            return -1.0f;
                        primary = MathUtil::max( 0.0f, candidate.getTop() - from.getBottom() );
                        break;
                    }
                    case UINavigationDirection::Up:
                    {
                        if ( candidateCenter._y >= fromCenter._y || candidate.getBottom() > from.getBottom() - UINavigationSolverInternal::kMinimumEdgeAdvance )
                            return -1.0f;
                        primary = MathUtil::max( 0.0f, from.getTop() - candidate.getBottom() );
                        break;
                    }
                    case UINavigationDirection::Next:
                    case UINavigationDirection::Previous:
                    case UINavigationDirection::Count:
                    {
                        return -1.0f; // 탭 순서는 공간 점수를 쓰지 않는다
                    }
                }
                return primary + 2.0f * UINavigationSolverInternal::computePerpendicularGap( from, candidate, direction );
            }
        };
    } // namespace

    const WidgetNavigationEntry& WidgetNavigation::getEntry( UINavigationDirection direction ) const
    {
        static constexpr auto kArrEntry = EnumArray<UINavigationDirection, WidgetNavigationEntry WidgetNavigation::*>::makeKeyed( {
            {      UINavigationDirection::Up,       &WidgetNavigation::_up},
            {    UINavigationDirection::Down,     &WidgetNavigation::_down},
            {    UINavigationDirection::Left,     &WidgetNavigation::_left},
            {   UINavigationDirection::Right,    &WidgetNavigation::_right},
            {    UINavigationDirection::Next,     &WidgetNavigation::_next},
            {UINavigationDirection::Previous, &WidgetNavigation::_previous},
        } );
        return this->*kArrEntry[direction];
    }

    bool UINavigationSolver::canReceiveFocus( const Widget& widget )
    {
        if ( widget.supportsFocus() == false )
            return false;
        for ( const Widget* pWidget = &widget; pWidget != nullptr; pWidget = pWidget->getParent() )
        {
            if ( pWidget->isEnabled() == false || pWidget->isVisible() == false )
                return false;
        }
        return true;
    }

    WidgetID UINavigationSolver::findNextWidget( const WidgetTree& tree, const WidgetID& from, UINavigationDirection direction )
    {
        const Widget* pFrom = tree.findWidgetByID( from );
        if ( pFrom == nullptr || tree.getRoot() == nullptr )
            return kInvalidWidgetID;

        // (1) 조상으로 올라가며 규칙을 본다. 첫 Explicit(받을 수 있으면)이나 첫 Stop/Wrap 이 범위가 된다.
        const Widget*    pScope = tree.getRoot();
        UINavigationRule rule   = UINavigationRule::Escape;
        for ( const Widget* pWidget = pFrom; pWidget != nullptr; pWidget = pWidget->getParent() )
        {
            const WidgetNavigationEntry& entry = pWidget->getNavigation().getEntry( direction );
            if ( entry._rule == UINavigationRule::Explicit )
            {
                const Widget* pTarget          = tree.findWidgetByName( entry._target );
                const bool    bFocusableTarget = pTarget != nullptr && pTarget != pFrom && canReceiveFocus( *pTarget );
                if ( bFocusableTarget )
                    return pTarget->getID();
                continue;
            }
            if ( entry._rule == UINavigationRule::Stop || entry._rule == UINavigationRule::Wrap )
            {
                pScope = pWidget;
                rule   = entry._rule;
                break;
            }
        }

        vector<const Widget*> listCandidate;
        UINavigationSolverInternal::collectFocusable( *pScope, listCandidate );
        if ( direction == UINavigationDirection::Next || direction == UINavigationDirection::Previous )
            return UINavigationSolverInternal::findTabNeighbor( listCandidate, *pFrom, direction == UINavigationDirection::Next );

        // 스크롤 패널 안에서는 그 내용의 이웃이 먼저다. 꺼진 줄이 낸 틈 때문에 화면 밖 다음 줄이 패널 밖 단추보다 멀어져도 건너뛰지 않는다.
        for ( const PanelWidget* pPanel = pFrom->getParent(); pPanel != nullptr && pPanel != pScope; pPanel = pPanel->getParent() )
        {
            if ( pPanel->canScrollIntoView() == false )
                continue;
            vector<const Widget*> listInside;
            UINavigationSolverInternal::collectFocusable( *pPanel, listInside );
            const WidgetID inside = UINavigationSolverInternal::findSpatialNeighbor( listInside, *pFrom, direction );
            if ( inside != kInvalidWidgetID )
                return inside;
        }

        // (2) 공간 탐색 → (3) 없고 Wrap 이면 반대쪽 끝.
        WidgetID spatial = UINavigationSolverInternal::findSpatialNeighbor( listCandidate, *pFrom, direction );
        if ( spatial != kInvalidWidgetID || rule != UINavigationRule::Wrap )
            return spatial;
        return UINavigationSolverInternal::findWrapNeighbor( listCandidate, *pFrom, direction );
    }

    WidgetID UINavigationSolver::findFirstFocusable( const Widget& scope )
    {
        if ( UINavigationSolverInternal::isAncestorChainActive( scope ) == false )
            return kInvalidWidgetID;
        const Widget* pFirst = UINavigationSolverInternal::findFirstFocusableBelow( scope );
        return pFirst != nullptr ? pFirst->getID() : kInvalidWidgetID;
    }

    WidgetID UINavigationSolver::findRestoreFocus( const WidgetTree& tree, WidgetID stored, const WidgetID& preferred )
    {
        const Widget* pStored = stored != kInvalidWidgetID ? tree.findWidgetByID( stored ) : nullptr;
        if ( pStored != nullptr && canReceiveFocus( *pStored ) )
            return stored;
        // (1) 같은 컨테이너의 가까운 켜진 이웃, 없으면 한 단계 위로.
        for ( const Widget* pNode = pStored; pNode != nullptr && pNode->getParent() != nullptr; pNode = pNode->getParent() )
        {
            const PanelWidget*                   pParent     = pNode->getParent();
            const span<const unique_ptr<Widget>> listSibling = pParent->getChildren();
            const int32                          count       = static_cast<int32>( listSibling.size() );
            const int32                          self        = static_cast<int32>( pParent->findChildIndex( pNode ).value_or( static_cast<uint32>( count ) ) ); // 못 찾으면 형제 수
            for ( int32 distance = 1; self < count && distance < count; ++distance )
            {
                const int32 arrIndex[] = { self + distance, self - distance }; // 뒤 형제 먼저(목록에서 지운 줄의 다음 줄)
                for ( const int32 index : arrIndex )
                {
                    if ( index < 0 || index >= count )
                        continue;
                    const WidgetID found  = findFirstFocusable( *listSibling[static_cast<size_t>( index )] );
                    const Widget*  pFound = found != kInvalidWidgetID ? tree.findWidgetByID( found ) : nullptr;
                    if ( pFound != nullptr && canReceiveFocus( *pFound ) )
                        return found;
                }
            }
        }
        // (2) 화면의 처음 포커스 위젯 — 문서의 기본 포커스(목록처럼 자기는 받지 못하는 컨테이너면 그 안의 첫 위젯), 없거나 꺼졌으면 문서 순서의 첫 위젯.
        const Widget* pPreferred = preferred != kInvalidWidgetID ? tree.findWidgetByID( preferred ) : nullptr;
        WidgetID      first      = pPreferred != nullptr ? findFirstFocusable( *pPreferred ) : kInvalidWidgetID;
        if ( first != kInvalidWidgetID )
            return first;
        // (3) 없으면 무효 번호 — 화면 자체.
        return tree.getRoot() != nullptr ? findFirstFocusable( *tree.getRoot() ) : kInvalidWidgetID;
    }
} // namespace sw
