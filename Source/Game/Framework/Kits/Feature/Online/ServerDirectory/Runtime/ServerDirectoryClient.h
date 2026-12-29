/**
 * @file ServerDirectoryClient.h
 * @brief 서버 디렉터리 클라이언트입니다. 요청은 `call<ServerDirectoryGetStatusMethod>( onReply )` 이고, 응답은 호출 콜백이 받습니다.
 * @details - 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다. 오류 코드(`_errorCode`)는 `OnlineError::kOk`, 공통 오류, 키트 오류(`ServerDirectoryProtocol::kUnknownTypeError`) 중 하나이다.
 *          - 상태는 로그인 전에도 묻는다. 서버 고르기 화면과 점검 안내 화면이 쓴다. 배정은 로그인한 뒤에 한다.
 *
 *          언리얼 Online Services 의 비동기 호출과 완료 델리게이트에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    /**
     * @class ServerDirectoryClient
     * @brief 연결 하나의 서버 디렉터리 클라이언트입니다. 가벼우므로 부하 테스트 봇은 봇마다 하나씩 둡니다.
     */
    class SW_KIT_API ServerDirectoryClient final : public OnlineProtocolClient<ServerDirectoryClient, ServerDirectoryProtocol>
    {
    public:
        // OnlineProtocolClient 의 훅
        using OnlineProtocolClient::onCallSucceeded;
        void onPush( NetMessageKey<ServerDirectoryStatusPush>, const ServerDirectoryStatus& body ) { _status = body; }
        void onPush( NetMessageKey<ServerDirectoryChannelChangedPush>, const ChannelReply& body )
        {
            const bool bDropped = body._channelResult == ChannelResult::QueueTimedOut || body._channelResult == ChannelResult::Closed;
            _queueDropReason    = bDropped ? optional<ChannelResult>{ body._channelResult } : nullopt;
            applyChannelState( body );
        }
        void onCallSucceeded( NetMessageKey<ServerDirectoryGetStatusMethod>, const OnlineNoBody& /*request*/, const ServerDirectoryStatus& reply ) { _status = reply; }
        /** @brief 마지막으로 받은 공지와 점검입니다. 물은 답과 서버가 바뀔 때마다 보내는 알림이 함께 채웁니다(접속 중에 오른 공지를 다시 묻지 않고 보인다). */
        const ServerDirectoryStatus& getStatus() const { return _status; }
        void                         onCallSucceeded( NetMessageKey<ServerDirectoryListChannelsMethod>, const OnlineNoBody& /*request*/, const ChannelListReply& reply )
        {
            _channels      = reply;
            _channelNumber = reply._currentNumber;
            ++_channelRevision;
        }
        void onCallSucceeded( NetMessageKey<ServerDirectoryEnterChannelMethod>, const ChannelRequest& /*request*/, const ChannelReply& reply ) { applyChannelReply( reply ); }
        void onCallSucceeded( NetMessageKey<ServerDirectoryLeaveChannelMethod>, const OnlineNoBody& /*request*/, const ChannelReply& reply ) { applyChannelReply( reply ); }
        void onCallSucceeded( NetMessageKey<ServerDirectoryModerateChannelMethod>, const ChannelModerateRequest& /*request*/, const ChannelReply& reply ) { _moderationResult = reply._channelResult; }
        /** @brief 마지막 운영자 조치의 결과입니다. 한 적이 없으면 `UnknownChannel` 입니다. */
        ChannelResult getModerationResult() const { return _moderationResult; }
        /** @brief 마지막으로 받은 채널 목록입니다(채널 고르기 화면). */
        const ChannelListReply& getChannelList() const { return _channels; }
        /** @brief 지금 채널입니다(0 이면 없음). */
        uint32 getChannelNumber() const { return _channelNumber; }
        /** @brief 대기열에 서서 기다리는 채널입니다(0 이면 대기가 아니다). */
        uint32 getQueuedChannelNumber() const { return _queuedNumber; }
        /** @brief 대기 순번(1 부터)입니다. 대기가 아니면 0 입니다. 앞사람이 빠지면 서버가 주기마다 다시 알린다. */
        int32 getQueuePosition() const { return _queuePosition; }
        /** @brief 서버가 대기열에서 뺀 까닭(`QueueTimedOut` · `Closed`)입니다. 다음 이동 요청의 답이나 채널 알림이 지웁니다. */
        const optional<ChannelResult>& getQueueDropReason() const { return _queueDropReason; }
        /** @brief 채널 목록 · 지금 채널 · 대기가 바뀔 때마다 달라지는 수입니다(채널 고르기 화면이 다시 그린다). */
        uint64 getChannelRevision() const { return _channelRevision; }
        /** @brief 마지막 이동 요청의 결과입니다. 요청한 적이 없으면 `UnknownChannel` 입니다. */
        ChannelResult getChannelResult() const { return _channelResult; }
        // OnlineClientService
        /** @brief 서버는 끊긴 계정의 자리와 대기를 내놓고, 그 알림은 닿을 연결이 없다. 같은 계정으로 다시 붙으면 `onClientAccountChanged` 가 오지 않아 여기서 비운다. */
        void onClientDisconnected( OnlineServiceClient& /*client*/ ) override
        {
            _queueDropReason = nullopt;
            applyChannelState( ChannelReply{} );
        }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override // 서비스 상태는 계정과 무관하고 채널은 계정의 것이다
        {
            _channels         = ChannelListReply{};
            _channelNumber    = 0;
            _queuedNumber     = 0;
            _queuePosition    = 0;
            _queueDropReason  = nullopt;
            _channelResult    = ChannelResult::UnknownChannel;
            _moderationResult = ChannelResult::UnknownChannel;
            ++_channelRevision;
        }

    private:
        void applyChannelReply( const ChannelReply& reply )
        {
            _channelResult   = reply._channelResult;
            _queueDropReason = nullopt;
            applyChannelState( reply );
        }

        void applyChannelState( const ChannelReply& state )
        {
            _channelNumber = state._number;
            _queuedNumber  = state._queuedNumber;
            _queuePosition = state._queuePosition;
            ++_channelRevision;
        }

    private:
        ServerDirectoryStatus   _status{};
        ChannelListReply        _channels{};
        uint64                  _channelRevision{ 0 };
        uint32                  _channelNumber{ 0 };
        uint32                  _queuedNumber{ 0 };
        int32                   _queuePosition{ 0 };
        optional<ChannelResult> _queueDropReason{};
        ChannelResult           _channelResult{ ChannelResult::UnknownChannel };
        ChannelResult           _moderationResult{ ChannelResult::UnknownChannel };
    };
} // namespace sw
