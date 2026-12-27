#include "pch.h"

#include "Game/Framework/Client/View/SeatVoiceChat.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"

namespace sw
{
    uint32 SeatVoiceChat::update( const GameObjectManager* pManager, SeatNetSessionComponent* pSession, bool bTalking )
    {
        if ( pSession != nullptr )
        {
            for ( const SeatVoiceBlock& block : pSession->takeHeard() )
            {
                _playback.push( block );
            }
        }
        _playback.update();
        vector<vector<uint8>> packets;
        _capture.update( pManager, bTalking, packets );
        if ( pSession != nullptr )
        {
            for ( const vector<uint8>& packet : packets )
            {
                pSession->submitVoice( packet );
            }
        }
        return static_cast<uint32>( packets.size() );
    }

    void SeatVoiceChat::close()
    {
        _capture.close();
        _playback.release();
    }
} // namespace sw
