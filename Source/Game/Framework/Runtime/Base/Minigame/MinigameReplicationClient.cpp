#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    MinigameReplicationClient::MinigameReplicationClient()
        : _entries{}
        , _writer{}
        , _pPeers{ nullptr }
        , _bKnown{ SW_FALSE }
    {
    }

    void MinigameReplicationClient::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _entries.clear();
        _bKnown = SW_FALSE;
    }

    void MinigameReplicationClient::sendReady( uint32 entryID, bool bLoaded )
    {
        if ( _pPeers == nullptr )
            return;
        if ( _writer.writeMessage<MinigameNetMessage::Table, MinigameNetReadyMessage>( MinigameReadyBody{ entryID, bLoaded } ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다 — 서버는 떠난 연결을 기다리지 않는다
    }

    NetHandleResult MinigameReplicationClient::receive( NetMessageKey<MinigameNetStateMessage>, const NetMessageContext& /*context*/, const MinigameStateBody& body )
    {
        for ( const MinigameNetEntry& entry : body._entries )
        {
            const bool bTwice = VectorUtil::findBy<&MinigameNetEntry::_entryID>( body._entries, entry._entryID ) != &entry;
            const bool bBadID = entry._entryID == 0 || bTwice;
            if ( bBadID || MinigameNetMessage::isValidName( entry._name ) == false )
                return NetHandleResult::Malformed; // 이름은 파일 경로가 된다 — 정해진 글자 밖이면 받지 않는다
        }
        _entries = body._entries;
        _bKnown  = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void MinigameReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _entries.clear();
        _bKnown = SW_FALSE;
    }
} // namespace sw
