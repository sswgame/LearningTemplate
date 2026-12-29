#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatProtocol.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"

namespace sw
{
    ChatService::ChatService()
        : _completionScratchList{}
        , _deliveryScratchList{}
        , _topicScratchList{}
        , _topicSubscriptionMap{}
        , _pService{ nullptr }
    {
    }

    void ChatService::initialize( ChatLogic* pService, MetricRegistry& metricRegistry )
    {
        _pService = pService;
        initializeCalls( metricRegistry, OnlineServerKitName::kChat, pService != nullptr );
    }

    void ChatService::shutdown()
    {
        _topicSubscriptionMap.clear(); // 구독이 사라지며 버스 구독을 끊는다
        _calls.clear();
        _pService = nullptr;
        setReady( false );
    }

    void ChatService::onHostShutdown( OnlineServiceHost& /*host*/ )
    {
        _topicSubscriptionMap.clear();
    }

    void ChatService::handleCall( OnlineServerCall<ChatJoinMethod> call, const OnlineCallContext& context, const ChatChannelRequest& request )
    {
        _pService->joinChannel( context._accountID, request._channelID, context._now, call._callID );
    }

    void ChatService::handleCall( OnlineServerCall<ChatLeaveMethod> call, const OnlineCallContext& context, const ChatChannelRequest& request )
    {
        _pService->leaveChannel( context._accountID, request._channelID, call._callID );
    }

    void ChatService::handleCall( OnlineServerCall<ChatSendMethod> call, const OnlineCallContext& context, const ChatSendRequest& request )
    {
        _pService->sendMessage( context._accountID, request._channelID, request._text, context._now, call._callID );
    }

    void ChatService::handleCall( OnlineServerCall<ChatWhisperMethod> call, const OnlineCallContext& context, const ChatWhisperRequest& request )
    {
        _pService->sendWhisper( context._accountID, request._recipientID, request._text, context._now, call._callID );
    }

    void ChatService::handleCall( OnlineServerCall<ChatHistoryMethod> call, const OnlineCallContext& context, const ChatHistoryRequest& request )
    {
        _pService->readHistory( context._accountID, request._channelID, request._cursor, request._maxCount, call._callID );
    }

    void ChatService::handleCall( OnlineServerCall<ChatReportMethod> call, const OnlineCallContext& context, const ChatReportRequest& request )
    {
        _pService->reportMessage( context._accountID, request, context._now, call._callID );
    }

    void ChatService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        if ( _pService == nullptr )
            return;
        _pService->update( now );
        _calls.publishPendingCount();
        flushServiceOutput( host );
    }

    void ChatService::flushServiceOutput( OnlineServiceHost& host )
    {
        _topicScratchList.clear();
        _pService->pollBusTopicChanges( _topicScratchList );
        host.applyServerBusTopicChanges( _topicScratchList, this, _topicSubscriptionMap );

        completeAllByMethod( *_pService, _completionScratchList );

        _deliveryScratchList.clear();
        _pService->pollDeliveries( _deliveryScratchList );
        for ( const ChatDelivery& delivery : _deliveryScratchList )
        {
            BitWriter body;
            if ( ChatProtocol::MessageTypes::write( body, delivery._message ) == false )
                continue; // write 가 범위 밖 값을 로그에 남겼다
            for ( const AccountID recipientID : delivery._recipientIDs )
            {
                (void)host.sendPush( recipientID, ChatProtocol::Table::getPushTypeOf<ChatMessagePush>(), body ); // 그사이 떠난 계정이면 버린다
            }
        }
    }

    void ChatService::fillReply( ChatSendReply& reply, ChatCompletion& completion )
    {
        reply._message    = std::move( completion._message );
        reply._retryAfter = completion._retryAfter;
        reply._result     = completion._result._result;
    }

    void ChatService::fillReply( ChatHistoryReply& reply, ChatCompletion& completion )
    {
        reply._histories  = std::move( completion._histories );
        reply._nextCursor = std::move( completion._nextCursor );
        reply._result     = completion._result._result;
    }

    void ChatService::fillReply( ChatResultReply& reply, ChatCompletion& completion )
    {
        reply._retryAfter = completion._retryAfter;
        reply._result     = completion._result._result;
    }

    void ChatService::onAccountLeft( OnlineServiceHost& host, AccountID accountID )
    {
        if ( _pService == nullptr )
            return;
        _pService->removeAccount( accountID );
        flushServiceOutput( host );
    }

    void ChatService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        if ( _pService != nullptr )
            _pService->handleBusMessage( bus, message );
    }
} // namespace sw
