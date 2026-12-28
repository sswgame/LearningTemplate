#include "pch.h"

#include "Engine/World/Navigation/NavClusterGraph.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct NavClusterGraphInternal
        {
            /** @brief A* 열린 목록의 한 칸입니다(추정 총비용이 작은 것이 먼저, 같으면 자리가 작은 것 — 결정적). */
            struct OpenNode
            {
                float32 _estimate{ 0.0f };
                uint32  _cluster{ 0 };

                bool operator>( const OpenNode& other ) const { return _estimate != other._estimate ? _estimate > other._estimate : _cluster > other._cluster; }
            };

            static bool isTileBefore( const NavCluster& lhs, const NavCluster& rhs ) { return lhs._tileZ != rhs._tileZ ? lhs._tileZ < rhs._tileZ : lhs._tileX < rhs._tileX; }
        };
    } // namespace

    void NavClusterGraph::clear()
    {
        _clusters.clear();
        _edges.clear();
    }

    bool NavClusterGraph::build( vector<NavCluster> clusters, const vector<NavClusterLink>& links )
    {
        clear();
        const uint32           clusterCount = static_cast<uint32>( clusters.size() );
        vector<NavClusterLink> sortedList;
        sortedList.reserve( links.size() );
        for ( const NavClusterLink& link : links )
        {
            if ( link._from >= clusterCount || link._to >= clusterCount )
            {
                SW_LOG_ERROR_ID( "NavClusterGraph.LinkOutOfRange", "Navmesh cluster link %# -> %# is outside the %# clusters - the cluster graph is left empty", link._from, link._to, clusterCount );
                return false;
            }
            if ( link._from != link._to )
                sortedList.push_back( link );
        }
        VectorUtil::sortUnique( sortedList, []( const NavClusterLink& lhs, const NavClusterLink& rhs )
        {
            return lhs._from != rhs._from ? lhs._from < rhs._from : lhs._to < rhs._to;
        } );
        _clusters = std::move( clusters );
        _edges.reserve( sortedList.size() );
        size_t linkIndex = 0;
        for ( uint32 clusterIndex = 0; clusterIndex < clusterCount; ++clusterIndex )
        {
            NavCluster& cluster = _clusters[clusterIndex];
            cluster._firstEdge  = static_cast<uint32>( _edges.size() );
            for ( ; linkIndex < sortedList.size() && sortedList[linkIndex]._from == clusterIndex; ++linkIndex )
            {
                const uint32 target = sortedList[linkIndex]._to;
                _edges.push_back( NavClusterEdge{ target, float3::getDistance( cluster._center, _clusters[target]._center ) } );
            }
            cluster._edgeCount = static_cast<uint32>( _edges.size() ) - cluster._firstEdge;
        }
        if ( isWellFormed() == false )
        {
            SW_LOG_ERROR_ID( "NavClusterGraph.ClustersOutOfOrder", "Navmesh clusters are not in tile order or hold non-finite centers - the cluster graph is left empty" );
            clear();
            return false;
        }
        return true;
    }

    uint32 NavClusterGraph::findCluster( int32 tileX, int32 tileZ, const float3& position ) const
    {
        NavCluster key{};
        key._tileX       = tileX;
        key._tileZ       = tileZ;
        const auto first = std::lower_bound( _clusters.begin(), _clusters.end(), key, &NavClusterGraphInternal::isTileBefore );
        uint32     found = kNoCluster;
        float32    best  = MathUtil::kMaxFloat;
        // 같은 타일의 덩어리는 중심이 가까운 것으로 고른다(다리 위 · 아래처럼 겹친 층은 높이까지 잰다). 아직 오르지 않은 타일에는 폴리곤이 없어 소속을 정확히 물을 곳이 없고,
        // 오른 타일의 폴리곤은 장애물이 다시 지어 쿠킹한 소속표와 어긋난다 — 잘못 고른 덩어리는 다가가며 다시 계획한다(파일 머리말).
        for ( auto it = first; it != _clusters.end() && it->_tileX == tileX && it->_tileZ == tileZ; ++it )
        {
            const float32 distanceSquared = float3::getDistanceSquared( it->_center, position );
            if ( distanceSquared < best )
            {
                best  = distanceSquared;
                found = static_cast<uint32>( it - _clusters.begin() );
            }
        }
        return found;
    }

    bool NavClusterGraph::tryGetRoute( uint32 start, uint32 goal, vector<uint32>& outRoutes ) const
    {
        using Internal = NavClusterGraphInternal;
        outRoutes.clear();
        const uint32 clusterCount = static_cast<uint32>( _clusters.size() );
        if ( start >= clusterCount || goal >= clusterCount )
            return false;
        if ( start == goal )
        {
            outRoutes.push_back( start );
            return true;
        }
        const float3&              goalCenter = _clusters[goal]._center;
        vector<float32>            costs( clusterCount, MathUtil::kMaxFloat );
        vector<uint32>             parents( clusterCount, kNoCluster );
        vector<Internal::OpenNode> openList;
        costs[start] = 0.0f;
        openList.push_back( Internal::OpenNode{ float3::getDistance( _clusters[start]._center, goalCenter ), start } );
        const std::greater<> compare{};
        while ( openList.empty() == false )
        {
            std::pop_heap( openList.begin(), openList.end(), compare );
            const Internal::OpenNode node = openList.back();
            openList.pop_back();
            if ( node._cluster == goal )
                break;
            const NavCluster& cluster = _clusters[node._cluster];
            // 낡은 칸(더 싼 길로 다시 넣은 뒤 남은 것)은 건너뛴다.
            if ( node._estimate > costs[node._cluster] + float3::getDistance( cluster._center, goalCenter ) + MathUtil::kCoarseEpsilon )
                continue;
            for ( uint32 edgeIndex = cluster._firstEdge; edgeIndex < cluster._firstEdge + cluster._edgeCount; ++edgeIndex )
            {
                const NavClusterEdge& edge = _edges[edgeIndex];
                const float32         cost = costs[node._cluster] + edge._cost;
                if ( cost >= costs[edge._target] )
                    continue;
                costs[edge._target]   = cost;
                parents[edge._target] = node._cluster;
                openList.push_back( Internal::OpenNode{ cost + float3::getDistance( _clusters[edge._target]._center, goalCenter ), edge._target } );
                std::push_heap( openList.begin(), openList.end(), compare );
            }
        }
        if ( parents[goal] == kNoCluster )
            return false;
        for ( uint32 cluster = goal; cluster != kNoCluster; cluster = parents[cluster] )
        {
            outRoutes.push_back( cluster );
        }
        VectorUtil::reverse( outRoutes );
        return true;
    }

    void NavClusterGraph::write( ByteWriter& writer ) const
    {
        writer.writeUint32( static_cast<uint32>( _clusters.size() ) );
        for ( const NavCluster& cluster : _clusters )
        {
            writer.writePod( cluster );
        }
        writer.writeUint32( static_cast<uint32>( _edges.size() ) );
        for ( const NavClusterEdge& edge : _edges )
        {
            writer.writePod( edge );
        }
    }

    bool NavClusterGraph::read( ByteReader& reader )
    {
        return StagedRead::into( *this, [&reader]( NavClusterGraph& staged )
        {
            const bool bRead = reader.readCountedList( staged._clusters, sizeof( NavCluster ), [&reader]( NavCluster& cluster ) -> bool
            {
                cluster = reader.readPod<NavCluster>();
                return reader.hasFailed() == false;
            } ) && reader.readCountedList( staged._edges, sizeof( NavClusterEdge ), [&reader]( NavClusterEdge& edge ) -> bool
            {
                edge = reader.readPod<NavClusterEdge>();
                return reader.hasFailed() == false;
            } );
            return bRead && staged.isWellFormed();
        } );
    }

    bool NavClusterGraph::isWellFormed() const
    {
        using Internal         = NavClusterGraphInternal;
        const uint64 edgeCount = _edges.size();
        uint64       nextEdge  = 0;
        for ( size_t clusterIndex = 0; clusterIndex < _clusters.size(); ++clusterIndex )
        {
            const NavCluster& cluster = _clusters[clusterIndex];
            const bool        bOrder  = clusterIndex == 0 || Internal::isTileBefore( _clusters[clusterIndex - 1], cluster ) ||
                                        ( _clusters[clusterIndex - 1]._tileX == cluster._tileX && _clusters[clusterIndex - 1]._tileZ == cluster._tileZ );
            // 간선 묶음은 클러스터 순으로 빈틈없이 잇는다.
            const bool bEdges   = cluster._firstEdge == nextEdge && static_cast<uint64>( cluster._edgeCount ) <= edgeCount - nextEdge;
            const bool bInOrder = bOrder && bEdges;
            if ( bInOrder == false || cluster._center.isFinite() == false )
                return false;
            nextEdge += cluster._edgeCount;
        }
        if ( nextEdge != edgeCount )
            return false;
        for ( const NavClusterEdge& edge : _edges )
        {
            const bool bCostInvalid = MathUtil::isFinite( edge._cost ) == false || edge._cost < 0.0f;
            if ( edge._target >= _clusters.size() || bCostInvalid )
                return false;
        }
        return true;
    }
} // namespace sw
