#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    bool MinigameNetMessage::isValidName( string_view name )
    {
        return StringUtil::isTokenText( name, kMaxNameLength, "_" );
    }

    MinigameReplicationServer::MinigameReplicationServer()
        : _listEntry{}
        , _listBarrier{}
        , _joining{}
        , _writer{}
        , _pPeers{ nullptr }
        , _entryIDAllocator{}
        , _bChanged{ SW_FALSE }
    {
    }

    void MinigameReplicationServer::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _listEntry.clear();
        _listBarrier.clear();
        _joining.clear();
        _bChanged = SW_FALSE;
    }

    bool MinigameReplicationServer::addEntry( string_view name, const SubLevelPlacement& placement, bool bReleased, MonotonicNanoseconds deadline )
    {
        const bool bRefused = MinigameNetMessage::isValidName( name ) == false || _listEntry.size() >= MinigameNetMessage::kMaxEntry || _pPeers == nullptr ||
                              findEntryIndex( name ).has_value();
        if ( bRefused )
        {
            SW_LOG_ERROR_ID( "MinigameReplication.EntryRefused", "Minigame '%#' is not replicated - its name is not [a-z0-9_], it is already listed, or %# sub-levels are listed (limit %#)", name,
                             static_cast<uint32>( _listEntry.size() ), MinigameNetMessage::kMaxEntry );
            return false;
        }
        MinigameNetEntry entry;
        entry._name      = string( name );
        entry._placement = placement;
        entry._entryID   = _entryIDAllocator.allocate();
        entry._bReleased = bReleased ? SW_TRUE : SW_FALSE;
        NetPeerBarrier barrier{ deadline };
        if ( bReleased == false )
            barrier.addAllInWorld( *_pPeers );
        _listEntry.push_back( std::move( entry ) );
        _listBarrier.push_back( std::move( barrier ) );
        _bChanged = SW_TRUE;
        return true;
    }

    void MinigameReplicationServer::removeEntry( string_view name )
    {
        const optional<size_t> index = findEntryIndex( name );
        if ( index.has_value() == false )
            return;
        VectorUtil::removeAt( _listEntry, *index );
        VectorUtil::removeAt( _listBarrier, *index );
        _bChanged = SW_TRUE;
    }

    bool MinigameReplicationServer::isReady( string_view name, MonotonicNanoseconds now ) const
    {
        const optional<size_t> index = findEntryIndex( name );
        return index.has_value() && _listBarrier[*index].isPassed( now );
    }

    void MinigameReplicationServer::releaseEntry( string_view name )
    {
        const optional<size_t> index = findEntryIndex( name );
        if ( index.has_value() == false || _listEntry[*index]._bReleased == SW_TRUE )
            return;
        NetPeerBarrier& barrier = _listBarrier[*index];
        if ( barrier.getWaitingCount() != 0 )
        {
            SW_LOG_WARNING_ID( "MinigameReplication.NotEveryoneReady", "Minigame '%#' starts while %# connections have not read its map - they add it when they have", name,
                               static_cast<uint32>( barrier.getWaitingCount() ) );
        }
        barrier.clear();
        _listEntry[*index]._bReleased = SW_TRUE;
        _bChanged                     = SW_TRUE;
    }

    optional<size_t> MinigameReplicationServer::findEntryIndex( string_view name ) const
    {
        return VectorUtil::findIndexIf( _listEntry, [name]( const MinigameNetEntry& entry )
        { return string_view( entry._name ) == name; } );
    }

    void MinigameReplicationServer::update()
    {
        const bool bNothingToSend = _bChanged == SW_FALSE && _joining.empty();
        if ( _pPeers == nullptr || bNothingToSend )
            return;
        // 실을 수 없는 값(유한하지 않은 자리)이면 오류 로그가 남고 이번 목록은 나가지 않는다 — 매 갱신 되풀이하지 않고 목록이 바뀔 때 다시 쓴다
        const bool bWritten = _writer.writeMessage<MinigameNetMessage::Table, MinigameNetStateMessage>( MinigameStateBody{ _listEntry } );
        if ( bWritten && _bChanged == SW_TRUE )
        {
            (void)_writer.send( *_pPeers, NetSendTarget::all() ); // 방금 들어온 연결도 월드 안이라 함께 받는다
        }
        else if ( bWritten )
        {
            for ( const int32 connectionID : _joining.getConnections() )
            {
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) ); // 그새 떠났으면 보낼 곳이 없다
            }
        }
        _bChanged = SW_FALSE;
        _joining.clear();
    }

    NetHandleResult MinigameReplicationServer::receive( NetMessageKey<MinigameNetReadyMessage>, const NetMessageContext& context, const MinigameReadyBody& body )
    {
        // 기다리던 연결의 답만 센다 — 모르는 번호(이미 나온 하위 레벨) · 두 번째 답은 할 일이 없다.
        const optional<size_t> index = VectorUtil::findIndexBy<&MinigameNetEntry::_entryID>( _listEntry, body._entryID );
        if ( index.has_value() == false )
            return NetHandleResult::Handled;
        const bool bWaited = _listBarrier[*index].remove( context._connectionID );
        if ( bWaited && body._bLoaded == false )
            SW_LOG_WARNING_ID( "MinigameReplication.ClientNotLoaded", "Connection %# could not add minigame '%#' - it plays on without it", context._connectionID, _listEntry[*index]._name );
        return NetHandleResult::Handled;
    }

    void MinigameReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _joining.onPeerEnteredWorld( connectionID );
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            if ( _listEntry[index]._bReleased == SW_FALSE )
                _listBarrier[index].add( connectionID );
        }
    }

    void MinigameReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        _joining.onPeerLeftWorld( connectionID );
        for ( NetPeerBarrier& barrier : _listBarrier )
        {
            (void)barrier.remove( connectionID );
        }
    }
} // namespace sw
