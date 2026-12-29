/**
 * @file NetInboundReader.h
 * @brief 네트워크 테스트가 받은 메시지를 하나씩 읽는 도우미 — `INetPeers::pollInbound` 는 쌓인 것을 한꺼번에 주므로, 담아 두고 차례로 꺼내 준다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw::test
{
    /**
     * @class NetInboundReader
     * @brief 엔드포인트 하나(또는 샤드 묶음)에서 꺼낸 메시지와 연결 사건을 담아 두고 하나씩 줍니다. 사라지면 읽지 않은 것은 버려진다.
     */
    class NetInboundReader
    {
    public:
        explicit NetInboundReader( INetPeers& peers )
            : _peers{ peers }
            , _inbound{}
            , _listEvent{}
            , _nextMessage{ 0 }
        {
        }

        /** @brief 다음 메시지를 @p outBuffer 에 담습니다. 담아 둔 것을 다 읽었으면 새로 꺼냅니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryReadMessage( int32& outConnectionID, NetChannelType& outChannel, SecretBuffer& outBuffer )
        {
            if ( _nextMessage == _inbound._listMessage.size() )
                poll();
            if ( _inbound._listMessage.empty() )
                return false;
            const NetInboundMessage& message = _inbound._listMessage[_nextMessage++];
            outConnectionID                  = message._connectionID;
            outChannel                       = message._channel;
            outBuffer.assign( _inbound._bytes.data() + message._offset, static_cast<size_t>( message._size ) );
            return true;
        }

        /**
         * @brief 지금까지 난 연결 사건을 모두 @p outListEvent 뒤에 붙입니다. 읽지 않은 메시지는 버립니다.
         * @details 메시지를 남긴 연결의 끊김 사건은 다음 꺼내기에 온다(`NetEndpoint::pollInbound`). 그래서 메시지가 나오지 않을 때까지 꺼낸다.
         */
        void takeEvents( vector<NetEndpointEvent>& outListEvent )
        {
            do
            {
                poll();
            } while ( _inbound._listMessage.empty() == false );
            outListEvent.insert( outListEvent.end(), _listEvent.begin(), _listEvent.end() );
            _listEvent.clear();
        }

    private:
        void poll()
        {
            _peers.pollInbound( _inbound );
            _listEvent.insert( _listEvent.end(), _inbound._listEvent.begin(), _inbound._listEvent.end() );
            _nextMessage = 0;
        }

    private:
        INetPeers&               _peers;
        NetInbound               _inbound;
        vector<NetEndpointEvent> _listEvent; ///< 메시지를 읽는 사이 나온 사건
        size_t                   _nextMessage;
    };
} // namespace sw::test
