/**
 * @file LocalServerBus.h
 * @brief 프로세스 안의 서버 간 버스입니다. 같은 허브(`LocalServerBusHub`)를 쓰는 버스끼리 주고받습니다(서버 한 대, 테스트의 "서버 둘").
 * @details 허브는 버스마다 받은편지함과 구독 주제를 갖고 잠금 하나로 직렬화한다(버스들이 다른 스레드여도 된다). 허브는 버스보다 오래 산다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/InboxHub.h"

#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"

namespace sw
{
    /** @brief 프로세스 안 버스들의 배달부입니다. 받은편지함 · 구독 주제는 메모리 캐시의 발행과 같은 `InboxHub` 가 맡는다. */
    using LocalServerBusHub = InboxHub<ServerBusMessage>;

    /**
     * @class LocalServerBus
     * @brief 허브 위의 버스 하나(서버 하나)입니다.
     */
    class SW_GAME_API LocalServerBus final : public IServerBusTransport
    {
    public:
        /** @brief @p pHub 는 빌려 쓴다(버스보다 오래 산다). */
        LocalServerBus( LocalServerBusHub* pHub, uint64 serverID );
        ~LocalServerBus() override;

        void   publish( string_view topic, const uint8* pData, int32 size ) override;
        void   subscribe( string_view topic ) override;
        void   unsubscribe( string_view topic ) override;
        int32  pollMessages( vector<ServerBusMessage>& outListMessage ) override;
        uint64 getServerID() const override { return _serverID; }

    private:
        LocalServerBusHub*  _pHub;
        uint64              _serverID;
        uint64              _inboxID;
        Subscription        _inboxSubscription; ///< 허브의 받은편지함. 버스가 사라지면 지운다
        IDAllocator<uint64> _sequenceAllocator;
    };
} // namespace sw
