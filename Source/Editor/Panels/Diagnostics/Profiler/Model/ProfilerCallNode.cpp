#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerCallNode.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include <algorithm>

namespace sw::editor
{
    void ProfilerCallNode::sortChildrenByTotal( vector<ProfilerCallNode>& inoutNodes )
    {
        vector<uint32> children;
        for ( ProfilerCallNode& node : inoutNodes )
        {
            children.clear();
            for ( uint32 child = node._firstChild; child != kNoParent; child = inoutNodes[child]._nextSibling )
            {
                children.push_back( child );
            }
            if ( children.size() < 2 )
                continue;
            VectorUtil::sort<SortStability::Stable>( children, [&inoutNodes]( uint32 left, uint32 right )
            { return inoutNodes[left]._totalNanos > inoutNodes[right]._totalNanos; } );
            node._firstChild = children[0];
            for ( size_t index = 0; index < children.size(); ++index )
            {
                inoutNodes[children[index]]._nextSibling = index + 1 < children.size() ? children[index + 1] : kNoParent;
            }
        }
    }

    void ProfilerCallNode::collectRoots( const vector<ProfilerCallNode>& nodes, vector<uint32>& outRoots )
    {
        outRoots.clear();
        for ( uint32 index = 0; index < static_cast<uint32>( nodes.size() ); ++index )
        {
            if ( nodes[index]._parent == kNoParent && nodes[index]._callCount > 0 )
                outRoots.push_back( index );
        }
        VectorUtil::sort<SortStability::Stable>( outRoots, [&nodes]( uint32 left, uint32 right )
        {
            if ( nodes[left]._threadIndex != nodes[right]._threadIndex )
                return nodes[left]._threadIndex < nodes[right]._threadIndex;
            return nodes[left]._totalNanos > nodes[right]._totalNanos;
        } );
    }

    void ProfilerCallTreeVisibleRange::reset( uint32 frameCapacity )
    {
        _frameCapacity = MathUtil::max( frameCapacity, 1u );
        _nodes.clear();
        _rootNodes.clear();
        _roots.clear();
        _threadNames.clear();
        _frames.clear();
        _nodeContributions.clear();
    }

    void ProfilerCallTreeVisibleRange::addFrame( const vector<ProfilerTimelineThread>& threads )
    {
        constexpr uint32     kNoParent = ProfilerCallNode::kNoParent;
        vector<Contribution> contributions;  // 창이 프레임별로 보관하므로 이동해 넘긴다(재사용하지 않는다)
        vector<uint32>&      paths = _paths; // 지금 경로(창 노드, 겹 순) — 끝이 지금 사건의 부모
        for ( const ProfilerTimelineThread& thread : threads )
        {
            const uint32 threadIndex = getOrCreateThread( thread._name ); // 스레드 번호는 프레임마다 다를 수 있어 이름으로 잇는다
            paths.clear();
            for ( const ProfilerTimelineEvent& event : thread._events )
            {
                // 녹화 링이 바깥 구간을 잃었으면(앞이 덮였다) 있는 데까지만 붙인다.
                if ( paths.size() > event._depth )
                    paths.resize( event._depth );
                const uint32 parent   = paths.empty() ? kNoParent : paths.back();
                const uint32 node     = getOrCreateNode( parent, threadIndex, event._slot, static_cast<uint16>( paths.size() ) );
                const uint32 share    = getOrCreateContribution( contributions, node );
                const uint64 duration = event.getDurationNanoseconds();
                contributions[share]._totalNanos += duration;
                contributions[share]._selfNanos += duration;
                ++contributions[share]._callCount;
                if ( parent != kNoParent )
                {
                    Contribution& parentShare = contributions[_nodeContributions[parent]]; // 부모는 경로에 있어 이번 프레임 몫이 이미 있다
                    parentShare._selfNanos -= MathUtil::min( parentShare._selfNanos, duration );
                }
                paths.push_back( node );
            }
        }
        for ( const Contribution& contribution : contributions )
        {
            ProfilerCallNode& node = _nodes[contribution._node];
            node._totalNanos += contribution._totalNanos;
            node._selfNanos += contribution._selfNanos;
            node._callCount += contribution._callCount;
            _nodeContributions[contribution._node] = kNoParent;
        }
        _frames.push_back( std::move( contributions ) );

        while ( _frames.size() > _frameCapacity )
        {
            for ( const Contribution& contribution : _frames.front() )
            {
                ProfilerCallNode& node = _nodes[contribution._node];
                node._totalNanos -= contribution._totalNanos;
                node._selfNanos -= contribution._selfNanos;
                node._callCount -= contribution._callCount;
            }
            _frames.pop_front();
        }
    }

    uint32 ProfilerCallTreeVisibleRange::getOrCreateContribution( vector<Contribution>& inoutContributions, uint32 node )
    {
        if ( _nodeContributions.size() < _nodes.size() )
            _nodeContributions.resize( _nodes.size(), ProfilerCallNode::kNoParent );
        if ( _nodeContributions[node] == ProfilerCallNode::kNoParent )
        {
            _nodeContributions[node] = static_cast<uint32>( inoutContributions.size() );
            inoutContributions.push_back( Contribution{ 0, 0, node, 0 } );
        }
        return _nodeContributions[node];
    }

    void ProfilerCallTreeVisibleRange::refreshOrder()
    {
        ProfilerCallNode::sortChildrenByTotal( _nodes );
        ProfilerCallNode::collectRoots( _nodes, _roots );
    }

    uint32 ProfilerCallTreeVisibleRange::countLiveNodes() const
    {
        uint32 count{ 0 };
        for ( const ProfilerCallNode& node : _nodes )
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
            const uint32* pRoot = VectorUtil::findIf( _rootNodes, [&]( const uint32 root )
            { return _nodes[root]._threadIndex == threadIndex && _nodes[root]._slot == slot; } );
            if ( pRoot != nullptr )
                return *pRoot;
        }
        else
        {
            for ( uint32 child = _nodes[parent]._firstChild; child != ProfilerCallNode::kNoParent; child = _nodes[child]._nextSibling )
            {
                if ( _nodes[child]._slot == slot )
                    return child;
                lastChild = child;
            }
        }

        const uint32     nodeIndex = static_cast<uint32>( _nodes.size() );
        ProfilerCallNode node{};
        node._slot        = slot;
        node._parent      = parent;
        node._threadIndex = threadIndex;
        node._firstChild  = ProfilerCallNode::kNoParent;
        node._nextSibling = ProfilerCallNode::kNoParent;
        node._depth       = depth;
        _nodes.push_back( node );
        if ( parent == ProfilerCallNode::kNoParent )
            _rootNodes.push_back( nodeIndex );
        else if ( lastChild == ProfilerCallNode::kNoParent )
            _nodes[parent]._firstChild = nodeIndex;
        else
            _nodes[lastChild]._nextSibling = nodeIndex;
        return nodeIndex;
    }

    uint32 ProfilerCallTreeVisibleRange::getOrCreateThread( const string& name )
    {
        const optional<uint32> found = VectorUtil::findIndex<uint32>( _threadNames, name );
        if ( found.has_value() )
            return *found;
        _threadNames.push_back( name );
        return static_cast<uint32>( _threadNames.size() - 1 );
    }
} // namespace sw::editor
