#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        struct MinigameReplicationServerInternal
        {
            static void writeFloat3( BitWriter& writer, const float3& value )
            {
                writer.writeFloat( value._x );
                writer.writeFloat( value._y );
                writer.writeFloat( value._z );
            }
        };
    } // namespace

    bool MinigameNetMessage::isValidName( string_view name )
    {
        return StringUtil::isTokenText( name, kMaxNameLength, "_" );
    }
} // namespace sw

namespace sw
{
    MinigameReplicationServer::MinigameReplicationServer()
        : _listEntry{}
        , _listPending{}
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
        _listPending.clear();
        _joining.clear();
        _bChanged = SW_FALSE;
    }

    bool MinigameReplicationServer::addEntry( string_view name, const SubLevelPlacement& placement, bool bReleased, MonotonicNanoseconds deadline )
    {
        const bool bRefused = MinigameNetMessage::isValidName( name ) == false || _listEntry.size() >= MinigameNetMessage::kMaxEntry || _pPeers == nullptr ||
                              VectorUtil::findBy<&MinigameNetEntry::_name>( _listEntry, string( name ) ) != nullptr;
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
        Pending pending;
        pending._deadline = deadline;
        if ( bReleased == false )
            _pPeers->collectInWorld( pending._listConnection );
        _listEntry.push_back( std::move( entry ) );
        _listPending.push_back( std::move( pending ) );
        _bChanged = SW_TRUE;
        return true;
    }

    void MinigameReplicationServer::removeEntry( string_view name )
    {
        const optional<size_t> index = findEntryIndex( name );
        if ( index.has_value() == false )
            return;
        VectorUtil::removeAt( _listEntry, *index );
        VectorUtil::removeAt( _listPending, *index );
        _bChanged = SW_TRUE;
    }

    bool MinigameReplicationServer::isReady( string_view name, MonotonicNanoseconds now ) const
    {
        const optional<size_t> index = findEntryIndex( name );
        return index.has_value() && ( _listPending[*index]._listConnection.empty() || now >= _listPending[*index]._deadline );
    }

    void MinigameReplicationServer::releaseEntry( string_view name )
    {
        const optional<size_t> index = findEntryIndex( name );
        if ( index.has_value() == false || _listEntry[*index]._bReleased == SW_TRUE )
            return;
        vector<int32>& listConnection = _listPending[*index]._listConnection;
        if ( listConnection.empty() == false )
        {
            SW_LOG_WARNING_ID( "MinigameReplication.NotEveryoneReady", "Minigame '%#' starts while %# connections have not read its map - they add it when they have", name,
                               static_cast<uint32>( listConnection.size() ) );
        }
        listConnection.clear();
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
        writeState();
        if ( _bChanged == SW_TRUE )
        {
            (void)_writer.send( *_pPeers, NetSendTarget::all() ); // 방금 들어온 연결도 월드 안이라 함께 받는다
        }
        else
        {
            for ( const int32 connectionID : _joining.getConnections() )
            {
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) ); // 그새 떠났으면 보낼 곳이 없다
            }
        }
        _bChanged = SW_FALSE;
        _joining.clear();
    }

    void MinigameReplicationServer::writeState()
    {
        using Internal    = MinigameReplicationServerInternal;
        BitWriter& writer = _writer.beginMessage<MinigameNetMessage::Table, MinigameNetMessage::State>();
        writer.writeVarUint( _listEntry.size() );
        for ( const MinigameNetEntry& entry : _listEntry )
        {
            writer.writeVarUint( entry._entryID );
            writer.writeBool( entry._bReleased == SW_TRUE );
            writer.writeBlob( reinterpret_cast<const uint8*>( entry._name.data() ), static_cast<int32>( entry._name.size() ) );
            Internal::writeFloat3( writer, entry._placement._position );
            Internal::writeFloat3( writer, entry._placement._rotation );
        }
    }

    NetHandleResult MinigameReplicationServer::receive( MinigameNetMessage::Ready, const NetMessageContext& context, BitReader& body )
    {
        const uint32 entryID = body.readVarUint<uint32>();
        const bool   bLoaded = body.readBool();
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        // 기다리던 연결의 답만 센다 — 모르는 번호(이미 나온 하위 레벨) · 두 번째 답은 할 일이 없다.
        const optional<size_t> index = VectorUtil::findIndexBy<&MinigameNetEntry::_entryID>( _listEntry, entryID );
        if ( index.has_value() == false )
            return NetHandleResult::Handled;
        const bool bWaited = VectorUtil::removeSingle( _listPending[*index]._listConnection, context._connectionID ) > 0;
        if ( bWaited && bLoaded == false )
            SW_LOG_WARNING_ID( "MinigameReplication.ClientNotLoaded", "Connection %# could not add minigame '%#' - it plays on without it", context._connectionID, _listEntry[*index]._name );
        return NetHandleResult::Handled;
    }

    void MinigameReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _joining.onPeerEnteredWorld( connectionID );
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            if ( _listEntry[index]._bReleased == SW_FALSE && VectorUtil::contains( _listPending[index]._listConnection, connectionID ) == false )
                _listPending[index]._listConnection.push_back( connectionID );
        }
    }

    void MinigameReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        _joining.onPeerLeftWorld( connectionID );
        for ( Pending& pending : _listPending )
        {
            (void)VectorUtil::removeSingle( pending._listConnection, connectionID );
        }
    }
} // namespace sw
