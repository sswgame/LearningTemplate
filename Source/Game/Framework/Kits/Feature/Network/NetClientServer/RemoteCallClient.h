/**
 * @file RemoteCallClient.h
 * @brief 반사 함수 원격 호출의 클라이언트 쪽입니다 — `Server` 함수를 부르고 `Client` · `Multicast` 함수를 받는다(메시지 표 · 대상 표 · 호출 정책은 `RemoteCallServer.h`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Event/EventBuffer.h"

#include "Engine/Network/NetMessageBodyCodec.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"
#include "Game/Framework/Runtime/Online/RateLimit/TokenBucket.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectMetadataBox.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;
    class NetMessageRouter;

    struct FunctionInfo;
    struct TypeInfo;

    /** @brief 서버가 돌려준 거절 하나입니다(`RemoteCallClient::pollRejections`). */
    struct RemoteCallRejectNotification
    {
        uint32          _sequence{ 0 }; ///< `callServer` 가 돌려준 순번
        RemoteCallError _error{ RemoteCallError::UnknownTarget };
    };

    /**
     * @class RemoteCallClient
     * @brief 클라이언트 쪽입니다. 서버의 `Server` 함수를 부르고, 서버가 부른 `Client` · `Multicast` 함수를 등록한 대상에서 부릅니다.
     * @code
     *     client.initialize( &peers, &router );
     *     const uint32 sequence = client.callServer( avatarID, *HubAvatar::StaticType(), "attackCreature", { ReflectedValue::make( creatureID ) } );
     *     client.pollRejections( listNotification ); // sequence 가 있으면 서버가 받지 않았다
     * @endcode
     */
    class SW_KIT_API RemoteCallClient : public NetTableHandler<RemoteCallClient, NetRemoteCallMessage::Table, NetRemoteCallMessage::Call, NetRemoteCallMessage::Rejected>
    {
    public:
        RemoteCallClient();

        /** @param pRouter 월드 세대를 묻는 라우터. 없으면(직접 전달하는 테스트) 세대 0 이다 */
        void initialize( INetPeers* pPeers, const NetMessageRouter* pRouter )
        {
            _pPeers  = pPeers;
            _pRouter = pRouter;
        }
        /** @brief 서버가 부를 대상(`Client` · `Multicast` 함수를 가진)을 등록하고 그 등록을 소유하는 구독을 돌려줍니다(풀리면 내린다). 계약을 어기거나 같은 id 가 있으면 오류를 남기고 빈 구독입니다. */
        [[nodiscard]] Subscription registerTarget( uint32 targetID, const TypeInfo& type, void* pInstance );
        /**
         * @brief 서버 대상 @p targetID 의 `Server` 함수를 부릅니다. @p type 은 서버가 그 대상에 등록한 타입이며, 이름 · 역할 · 인자 수를 보내기 전에 여기서 봅니다.
         * @return 보낸 호출의 순번(1 부터)입니다. 그 이름의 `Server` 함수가 없거나, 인자가 많거나 그 타입으로 바뀌지 않거나, 비신뢰 호출이 1 KB 를 넘거나, 보내지 못하면 오류를 남기고 0 입니다
         */
        [[nodiscard]] uint32 callServer( uint32 targetID, const TypeInfo& type, string_view functionName, const vector<ReflectedValue>& listArgument );

        NetHandleResult receive( NetRemoteCallMessage::Call, const NetMessageContext& context, BitReader& body );
        /** @brief 보류의 열쇠는 대상 번호다 — 같은 대상의 호출끼리 순서를 지킨다. */
        uint64          readHoldKey( NetRemoteCallMessage::Call, BitReader& body ) const;
        NetHandleResult receive( NetRemoteCallMessage::Rejected, const NetMessageContext& context, const RemoteCallRejectedBody& body );

        /** @brief 쌓인 거절 알림을 @p outListNotification 뒤에 옮깁니다. */
        void   pollRejections( vector<RemoteCallRejectNotification>& outListNotification );
        uint64 getInvokedCount() const { return _invokedCount; }

    private:
        /** @brief 대상의 구독이 풀렸습니다(번호는 대상 id + 1 — 0 은 빈 구독이다). */
        void releaseTarget( uint64 registrationID );

    private:
        RemoteCallTargets                                _targets;
        NotificationBuffer<RemoteCallRejectNotification> _rejections; ///< 게임이 꺼내지 않아도 상한에서 오래된 것을 버린다
        NetMessageWriter                                 _messageWriter;
        INetPeers*                                       _pPeers;
        const NetMessageRouter*                          _pRouter; ///< 월드 세대를 묻는다(소유하지 않음)
        uint64                                           _invokedCount;
        IDAllocator<uint32>                              _sequenceAllocator;
        SubscriptionList<>                               _targetSubscriptions; ///< 대상의 구독 — 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다
    };
} // namespace sw
