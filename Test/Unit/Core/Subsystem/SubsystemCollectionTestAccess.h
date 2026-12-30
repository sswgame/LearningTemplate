/**
 * @file SubsystemCollectionTestAccess.h
 * @brief 테스트가 `SubsystemCollection` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Subsystem/SubsystemCollection.h"

#if defined( SW_SHIPPING )
    #error "SubsystemCollectionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SubsystemCollectionTestAccess @brief `SubsystemCollection` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SubsystemCollectionTestAccess
    {
        using Node  = SubsystemCollection::SortedOrder::Node;
        using Graph = SubsystemCollection::SortedOrder::Graph;

        static bool            sort( SubsystemCollection& self ) { return self.sort(); }
        static expected<Graph> computeGraph( const vector<Node>& listNode ) { return SubsystemCollection::SortedOrder::computeGraph( listNode ); }

        static const vector<SubsystemCollection::SubsystemTiming>& getInitTimings( const SubsystemCollection& self ) { return self._listInitTiming; }
    };
} // namespace sw
