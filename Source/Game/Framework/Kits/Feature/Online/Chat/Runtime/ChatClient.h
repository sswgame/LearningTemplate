/**
 * @file ChatClient.h
 * @brief 채팅 클라이언트입니다. 요청은 `call<ChatSendMethod>( request, onReply )` 이고, 이 클래스는 메시지 알림(이벤트 버퍼)을 받습니다. 게임 스레드에서 씁니다.
 * @details - 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다. 응답은 메서드마다 따로이고 업무 결과는 `_reply._result`(도메인 값만), 공통 범주(로그인 없음, 전송)는 `_errorCode` 로 온다.
 *          - 받은 메시지(채널과 귓속말)는 `makeMessagePoller` 로 꺼낸다. 서버 쪽 헤더(`Server/Chat/…`)는 include 하지 않는다. 클라이언트 Shipping 빌드에도 포함되기 때문이다.
 *
 *          언리얼 Online Services 의 비동기 호출과 완료 델리게이트에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    /**
     * @class ChatClient
     * @brief 연결 하나의 채팅 클라이언트입니다.
     */
    class SW_KIT_API ChatClient final : public OnlineProtocolClient<ChatClient, ChatProtocol>
    {
    public:
        ChatClient();

        /** @brief 받은 메시지(채널과 귓속말)를 꺼내는 창구입니다. 표는 클라이언트마다 한 곳만 받을 수 있습니다. */
        NotificationPoller<ChatMessage> makeMessagePoller() { return NotificationPoller<ChatMessage>{ _messageBuffer }; }

        // OnlineProtocolClient 의 훅
        void onPush( NetMessageKey<ChatMessagePush>, const ChatMessage& body ) { _messageBuffer.push( body ); }
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override { _messageBuffer.clear(); }

    private:
        NotificationBuffer<ChatMessage> _messageBuffer; ///< 서버 푸시라 게임이 꺼내지 않으면 최근 것만 남긴다
    };
} // namespace sw
