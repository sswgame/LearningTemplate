#include "pch.h"

#include "Foundation/Network/Connection/ShardedNetPeers.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    ShardedNetPeers::ShardedNetPeers()
        : _listShard{}
        , _shardInbound{}
        , _connectionStride{ 0 }
    {
    }

    ShardedNetPeers::~ShardedNetPeers() = default;

    bool ShardedNetPeers::initialize( const vector<NetEndpoint*>& listShard, int32 connectionStride )
    {
        shutdown();
        if ( listShard.empty() || connectionStride < 1 )
        {
            SW_LOG_ERROR_ID( "ShardedNetPeers.ShardConnectionStride", "ShardedNetPeers: %# shard(s) with connection stride %# - sharded peers need at least one shard and a stride of 1 or more",
                             static_cast<int32>( listShard.size() ), connectionStride );
            return false;
        }
        const int64 foldedLimit = static_cast<int64>( listShard.size() ) * static_cast<int64>( connectionStride );
        if ( foldedLimit > static_cast<int64>( MathUtil::kMaxInt32 ) )
        {
            SW_LOG_ERROR_ID( "ShardedNetPeers.ShardXStride", "ShardedNetPeers:%# shard(s) x stride %# does not fit a connection ID", static_cast<int32>( listShard.size() ), connectionStride );
            return false;
        }
        for ( const NetEndpoint* pShard : listShard )
        {
            if ( pShard == nullptr )
            {
                SW_LOG_ERROR_ID( "ShardedNetPeers.ShardHostMissing", "ShardedNetPeers:a shard host is missing" );
                return false;
            }
        }
        _listShard        = listShard;
        _connectionStride = connectionStride;
        return true;
    }

    void ShardedNetPeers::shutdown()
    {
        _listShard.clear();
        _shardInbound.clear();
        _connectionStride = 0;
    }

    optional<int32> ShardedNetPeers::findShardIndex( int32 connectionID ) const
    {
        if ( connectionID < 0 || _connectionStride < 1 )
            return nullopt;
        const int32 shardIndex = connectionID / _connectionStride;
        if ( shardIndex >= getShardCount() )
            return nullopt;
        return shardIndex;
    }

    NetEndpoint* ShardedNetPeers::findShard( int32 connectionID, int32& outLocalConnectionID ) const
    {
        outLocalConnectionID             = constant::invalid_index::kInt32;
        const optional<int32> shardIndex = findShardIndex( connectionID );
        if ( shardIndex.has_value() == false )
            return nullptr;
        outLocalConnectionID = connectionID - *shardIndex * _connectionStride;
        return _listShard[static_cast<size_t>( *shardIndex )];
    }

    int32 ShardedNetPeers::sendTo( NetSendTarget target, NetChannelKind channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        int32        localConnectionID = constant::invalid_index::kInt32;
        NetEndpoint* pTargetShard      = findShard( target._connectionID, localConnectionID );
        if ( target._kind == NetSendTarget::Kind::Connection )
            return pTargetShard != nullptr ? pTargetShard->sendTo( NetSendTarget::connection( localConnectionID ), channel, pData, size, mode ) : 0;
        int32 sentCount = 0;
        for ( NetEndpoint* pShard : _listShard )
        {
            // 샤드는 null 이 아니다(`initialize` 가 거절한다). 빠진 대상(null)과 바로 견주면 분석기가 샤드도 null 일 수 있다고 본다.
            const bool bExceptShard = pTargetShard != nullptr && pShard == pTargetShard;
            sentCount += pShard->sendTo( NetSendTarget::all( bExceptShard ? localConnectionID : constant::invalid_index::kInt32 ), channel, pData, size, mode );
        }
        return sentCount;
    }

    void ShardedNetPeers::disconnect( int32 connectionID, NetLinger linger )
    {
        int32        localConnectionID = constant::invalid_index::kInt32;
        NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        if ( pShard != nullptr )
            pShard->disconnect( localConnectionID, linger );
    }

    void ShardedNetPeers::pollInbound( NetInbound& outInbound )
    {
        outInbound.clear();
        for ( int32 shardIndex = 0; shardIndex < getShardCount(); ++shardIndex )
        {
            _listShard[static_cast<size_t>( shardIndex )]->pollInbound( _shardInbound );
            for ( NetEndpointEvent event : _shardInbound._listEvent )
            {
                event._connectionID = makeConnectionID( shardIndex, event._connectionID );
                outInbound._listEvent.push_back( event );
            }
            // 바이트는 한 아레나로 옮기고 메시지 범위를 그만큼 민다 — 사건은 모두 메시지 목록과 따로 쌓여 사건이 메시지보다 앞에 오는 약속이 그대로다.
            const int32 byteBase = static_cast<int32>( outInbound._bytes.size() );
            outInbound._bytes.append( _shardInbound._bytes.data(), _shardInbound._bytes.size() );
            for ( NetInboundMessage message : _shardInbound._listMessage )
            {
                message._connectionID = makeConnectionID( shardIndex, message._connectionID );
                message._offset += byteBase;
                outInbound._listMessage.push_back( message );
            }
            for ( NetDeliveryNotification notification : _shardInbound._listDeliveryNotification )
            {
                notification._connectionID = makeConnectionID( shardIndex, notification._connectionID );
                outInbound._listDeliveryNotification.push_back( notification );
            }
        }
        _shardInbound.clear(); // 마지막 샤드의 평문을 다음 poll 까지 들고 있지 않는다
    }

    bool ShardedNetPeers::isServer() const
    {
        return _listShard.empty() == false && _listShard.front()->isServer();
    }

    NetConnectionState ShardedNetPeers::getConnectionState( int32 connectionID ) const
    {
        int32              localConnectionID = constant::invalid_index::kInt32;
        const NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        return pShard != nullptr ? pShard->getConnectionState( localConnectionID ) : NetConnectionState::Disconnected;
    }

    bool ShardedNetPeers::getConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const
    {
        int32              localConnectionID = constant::invalid_index::kInt32;
        const NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        return pShard != nullptr && pShard->getConnectionStats( localConnectionID, outStats );
    }

    NetAddress ShardedNetPeers::getConnectionAddress( int32 connectionID ) const
    {
        int32              localConnectionID = constant::invalid_index::kInt32;
        const NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        return pShard != nullptr ? pShard->getConnectionAddress( localConnectionID ) : NetAddress{};
    }

    uint64 ShardedNetPeers::getConnectionPrincipal( int32 connectionID ) const
    {
        int32              localConnectionID = constant::invalid_index::kInt32;
        const NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        return pShard != nullptr ? pShard->getConnectionPrincipal( localConnectionID ) : 0;
    }

    int32 ShardedNetPeers::getConnectedCount() const
    {
        int32 connectedCount = 0;
        for ( const NetEndpoint* pShard : _listShard )
        {
            connectedCount += pShard->getConnectedCount();
        }
        return connectedCount;
    }

    optional<int32> ShardedNetPeers::getClientIndex() const
    {
        if ( getShardCount() != 1 )
            return nullopt;
        return _listShard.front()->getClientIndex();
    }

    void ShardedNetPeers::collectConnected( vector<int32>& outListConnection ) const
    {
        outListConnection.clear();
        vector<int32> listShardConnection;
        for ( int32 shardIndex = 0; shardIndex < getShardCount(); ++shardIndex )
        {
            _listShard[static_cast<size_t>( shardIndex )]->collectConnected( listShardConnection );
            for ( const int32 localConnectionID : listShardConnection )
            {
                outListConnection.push_back( makeConnectionID( shardIndex, localConnectionID ) );
            }
        }
    }

    bool ShardedNetPeers::isConnectionSaturated( int32 connectionID ) const
    {
        int32              localConnectionID = constant::invalid_index::kInt32;
        const NetEndpoint* pShard            = findShard( connectionID, localConnectionID );
        return pShard != nullptr && pShard->isConnectionSaturated( localConnectionID );
    }

    void ShardedNetPeers::addSentKindStats( NetMessageKindStatsTable& outTable ) const
    {
        for ( const NetEndpoint* pShard : _listShard )
        {
            pShard->addSentKindStats( outTable );
        }
    }
} // namespace sw
