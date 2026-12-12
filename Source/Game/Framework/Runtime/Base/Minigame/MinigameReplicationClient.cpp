#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        struct MinigameReplicationInternal
        {
            static float3 readFloat3( BitReader& reader )
            {
                float3 value{};
                value._x = reader.readFiniteFloat();
                value._y = reader.readFiniteFloat();
                value._z = reader.readFiniteFloat();
                return value;
            }
        };
    } // namespace

    MinigameReplicationClient::MinigameReplicationClient()
        : _listEntry{}
        , _writer{}
        , _pPeers{ nullptr }
        , _bKnown{ SW_FALSE }
    {
    }

    void MinigameReplicationClient::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _listEntry.clear();
        _bKnown = SW_FALSE;
    }

    void MinigameReplicationClient::sendReady( uint32 entryID, bool bLoaded )
    {
        if ( _pPeers == nullptr )
            return;
        BitWriter& writer = _writer.beginMessage<MinigameNetMessage::Table, MinigameNetMessage::Ready>();
        writer.writeVarUint( entryID );
        writer.writeBool( bLoaded );
        (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다 — 서버는 떠난 연결을 기다리지 않는다
    }

    NetHandleResult MinigameReplicationClient::receive( MinigameNetMessage::State, const NetMessageContext& context, BitReader& body )
    {
        (void)context;
        using Internal                 = MinigameReplicationInternal;
        const uint32             count = body.readCount( MinigameNetMessage::kMaxEntry );
        vector<MinigameNetEntry> listEntry;
        vector<uint8>            nameBytes;
        for ( uint32 index = 0; index < count; ++index )
        {
            MinigameNetEntry entry;
            entry._entryID   = body.readVarUint<uint32>();
            entry._bReleased = body.readBool() ? SW_TRUE : SW_FALSE;
            if ( body.readBlob( nameBytes, MinigameNetMessage::kMaxNameLength ) == false )
                return NetHandleResult::Malformed;
            const string_view name{ reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() };
            entry._placement._position = Internal::readFloat3( body );
            entry._placement._rotation = Internal::readFloat3( body );
            const bool bTwice          = VectorUtil::findBy<&MinigameNetEntry::_entryID>( listEntry, entry._entryID ) != nullptr;
            const bool bBadID          = entry._entryID == 0 || bTwice;
            if ( bBadID || MinigameNetMessage::isValidName( name ) == false )
                return NetHandleResult::Malformed; // 이름은 파일 경로가 된다 — 정해진 글자 밖이면 받지 않는다
            entry._name = string( name );
            listEntry.push_back( std::move( entry ) );
        }
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        _listEntry = std::move( listEntry );
        _bKnown    = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void MinigameReplicationClient::onWorldOpened( uint32 generation )
    {
        (void)generation;
        _listEntry.clear();
        _bKnown = SW_FALSE;
    }
} // namespace sw
