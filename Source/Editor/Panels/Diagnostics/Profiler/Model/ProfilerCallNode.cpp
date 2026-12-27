#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerCallNode.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include <algorithm>

namespace sw::editor
{
    void ProfilerCallNode::sortChildrenByTotal( vector<ProfilerCallNode>& inoutListNode )
    {
        vector<uint32> listChild;
        for ( ProfilerCallNode& node : inoutListNode )
        {
            listChild.clear();
            for ( uint32 child = node._firstChild; child != kNoParent; child = inoutListNode[child]._nextSibling )
            {
                listChild.push_back( child );
            }
            if ( listChild.size() < 2 )
                continue;
            VectorUtil::sort<SortStability::Stable>( listChild, [&inoutListNode]( uint32 left, uint32 right )
            { return inoutListNode[left]._totalNanos > inoutListNode[right]._totalNanos; } );
            node._firstChild = listChild[0];
            for ( size_t index = 0; index < listChild.size(); ++index )
            {
                inoutListNode[listChild[index]]._nextSibling = index + 1 < listChild.size() ? listChild[index + 1] : kNoParent;
            }
        }
    }

    void ProfilerCallNode::collectRoots( const vector<ProfilerCallNode>& listNode, vector<uint32>& outListRoot )
    {
        outListRoot.clear();
        for ( uint32 index = 0; index < static_cast<uint32>( listNode.size() ); ++index )
        {
            if ( listNode[index]._parent == kNoParent && listNode[index]._callCount > 0 )
                outListRoot.push_back( index );
        }
        VectorUtil::sort<SortStability::Stable>( outListRoot, [&listNode]( uint32 left, uint32 right )
        {
            if ( listNode[left]._threadIndex != listNode[right]._threadIndex )
                return listNode[left]._threadIndex < listNode[right]._threadIndex;
            return listNode[left]._totalNanos > listNode[right]._totalNanos;
        } );
    }

    void ProfilerCallTreeVisibleRange::reset( uint32 frameCapacity )
    {
        _frameCapacity = MathUtil::max( frameCapacity, 1u );
        _listNode.clear();
        _listRootNode.clear();
        _listRoot.clear();
        _listThreadName.clear();
        _listFrame.clear();
        _listNodeContribution.clear();
    }

    void ProfilerCallTreeVisibleRange::addFrame( const vector<ProfilerTimelineThread>& listThread )
    {
        constexpr uint32     kNoParent = ProfilerCallNode::kNoParent;
        vector<Contribution> listContribution;     // 창이 프레임별로 보관하므로 이동해 넘긴다(재사용하지 않는다)
        vector<uint32>&      listPath = _listPath; // 지금 경로(창 노드, 겹 순) — 끝이 지금 사건의 부모
        for ( const ProfilerTimelineThread& thread : listThread )
        {
            const uint32 threadIndex = getOrCreateThread( thread._name ); // 스레드 번호는 프레임마다 다를 수 있어 이름으로 잇는다
            listPath.clear();
            for ( const ProfilerTimelineEvent& event : thread._listEvent )
            {
                // 녹화 링이 바깥 구간을 잃었으면(앞이 덮였다) 있는 데까지만 붙인다.
                if ( listPath.size() > event._depth )
                    listPath.resize( event._depth );
                const uint32 parent   = listPath.empty() ? kNoParent : listPath.back();
                const uint32 node     = getOrCreateNode( parent, threadIndex, event._slot, static_cast<uint16>( listPath.size() ) );
                const uint32 share    = getOrCreateContribution( listContribution, node );
                const uint64 duration = event.getDurationNanoseconds();
                listContribution[share]._totalNanos += duration;
                listContribution[share]._selfNanos += duration;
                ++listContribution[share]._callCount;
                if ( parent != kNoParent )
                {
                    Contribution& parentShare = listContribution[_listNodeContribution[parent]]; // 부모는 경로에 있어 이번 프레임 몫이 이미 있다
                    parentShare._selfNanos -= MathUtil::min( parentShare._selfNanos, duration );
                }
                listPath.push_back( node );
            }
        }
        for ( const Contribution& contribution : listContribution )
        {
            ProfilerCallNode& node = _listNode[contribution._node];
            node._totalNanos += contribution._totalNanos;
            node._selfNanos += contribution._selfNanos;
            node._callCount += contribution._callCount;
            _listNodeContribution[contribution._node] = kNoParent;
        }
        _listFrame.push_back( std::move( listContribution ) );

        while ( _listFrame.size() > _frameCapacity )
        {
            for ( const Contribution& contribution : _listFrame.front() )
            {
                ProfilerCallNode& node = _listNode[contribution._node];
                node._totalNanos -= contribution._totalNanos;
                node._selfNanos -= contribution._selfNanos;
                node._callCount -= contribution._callCount;
            }
            _listFrame.pop_front();
        }
    }

    uint32 ProfilerCallTreeVisibleRange::getOrCreateContribution( vector<Contribution>& inoutListContribution, uint32 node )
    {
        if ( _listNodeContribution.size() < _listNode.size() )
            _listNodeContribution.resize( _listNode.size(), ProfilerCallNode::kNoParent );
        if ( _listNodeContribution[node] == ProfilerCallNode::kNoParent )
        {
            _listNodeContribution[node] = static_cast<uint32>( inoutListContribution.size() );
            inoutListContribution.push_back( Contribution{ 0, 0, node, 0 } );
        }
        return _listNodeContribution[node];
    }

    void ProfilerCallTreeVisibleRange::refreshOrder()
    {
        ProfilerCallNode::sortChildrenByTotal( _listNode );
        ProfilerCallNode::collectRoots( _listNode, _listRoot );
    }

    uint32 ProfilerCallTreeVisibleRange::countLiveNodes() const
    {
        uint32 count{ 0 };
        for ( const ProfilerCallNode& node : _listNode )
        {
            if ( node._callCount > 0 )
                ++count;
        }
        return count;
    }

    uint32 ProfilerCallTreeVisibleRange::getOrCreateNode( uint32 parent, uint32 threadIndex, uint32 slot, uint16 depth )
    {
        uint32 lastChild = ProfilerCallNode::kNoParent;
        if ( parent == ProfilerCallNode::kNoParent )
        {
            const uint32* pRoot = VectorUtil::findIf( _listRootNode, [&]( const uint32 root )
            { return _listNode[root]._threadIndex == threadIndex && _listNode[root]._slot == slot; } );
            if ( pRoot != nullptr )
                return *pRoot;
        }
        else
        {
            for ( uint32 child = _listNode[parent]._firstChild; child != ProfilerCallNode::kNoParent; child = _listNode[child]._nextSibling )
            {
                if ( _listNode[child]._slot == slot )
                    return child;
                lastChild = child;
            }
        }

        const uint32     nodeIndex = static_cast<uint32>( _listNode.size() );
        ProfilerCallNode node{};
        node._slot        = slot;
        node._parent      = parent;
        node._threadIndex = threadIndex;
        node._firstChild  = ProfilerCallNode::kNoParent;
        node._nextSibling = ProfilerCallNode::kNoParent;
        node._depth       = depth;
        _listNode.push_back( node );
        if ( parent == ProfilerCallNode::kNoParent )
            _listRootNode.push_back( nodeIndex );
        else if ( lastChild == ProfilerCallNode::kNoParent )
            _listNode[parent]._firstChild = nodeIndex;
        else
            _listNode[lastChild]._nextSibling = nodeIndex;
        return nodeIndex;
    }

    uint32 ProfilerCallTreeVisibleRange::getOrCreateThread( const string& name )
    {
        const optional<uint32> found = VectorUtil::findIndex<uint32>( _listThreadName, name );
        if ( found.has_value() )
            return *found;
        _listThreadName.push_back( name );
        return static_cast<uint32>( _listThreadName.size() - 1 );
    }
} // namespace sw::editor
