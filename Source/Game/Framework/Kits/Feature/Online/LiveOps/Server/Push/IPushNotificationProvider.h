/**
 * @file IPushNotificationProvider.h
 * @brief 푸시 알림 제공자 계약입니다. 기기 토큰으로 보내고 결과는 나중에 회수합니다. 구현은 `Provider/<제품>/` 안에 있으며 제품 이름은 그 폴더 밖에 쓰지 않습니다.
 * @details `send` 와 `sendToTopic` 은 서비스 스레드를 막지 않는다. 실제 제공자는 자기 HTTP 클라이언트(기반 계층의 `Online/HTTP`), 인증, 재시도 상태를 가진다.
 *          발송기가 서비스 스레드의 틱마다 `update` 로 제공자를 돌리고 `pollResults` 로 끝난 배달을 회수한다. 시각(@p now)은 서비스 시각(UTC 밀리초)이다.
 *          제공자는 `Provider/FCM/` · `Provider/APNS/` 이다. 자격(서비스 계정 키 · 인증 키)은 운영 비밀(환경 변수)에서만 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"

namespace sw
{
    /** @brief 푸시 알림 하나입니다. 문구는 로컬라이제이션 키와 인자로 이루어지며, 제공자가 키와 인자를 지원하면 그대로 보내고 아니면 게임이 풀어서 넣습니다. */
    struct PushNotificationMessage
    {
        static constexpr int32 kArgumentCount  = 4;
        static constexpr int32 kBadgeUnchanged = -1; ///< `_badgeCount` 가 이 값이면 배지를 건드리지 않는다

        string _titleKey{};
        string _bodyKey{};
        string _deepLink{};                    ///< 앱이 열 화면이다(예: "mailbox", "event/halloween")
        string _arrArgument[kArgumentCount]{}; ///< 본문에 들어갈 인자이다
        int32  _badgeCount{ kBadgeUnchanged };

        /** @brief 문구(제목 · 본문 키)가 있어 보이는 알림이면 true 입니다. 없으면 조용한 알림(데이터만)입니다. */
        bool hasAlert() const { return _titleKey.empty() == false || _bodyKey.empty() == false; }
        /** @brief 앞쪽에서 비지 않은 인자 수입니다(첫 빈 인자에서 멈춘다). */
        int32 countArguments() const
        {
            int32 count = 0;
            while ( count < kArgumentCount && _arrArgument[count].empty() == false )
            {
                ++count;
            }
            return count;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 배달 하나의 결과입니다. */
    enum class PushDeliveryStatus : uint8
    {
        Delivered = 0,
        InvalidToken, ///< 앱이 지워졌거나 토큰이 바뀌었다. 기기를 지운다
        Transient,    ///< 네트워크나 제공자 5xx 오류이다. 백오프 뒤 다시 보낸다
        RateLimited,  ///< 제공자가 늦추라고 했다. 기다릴 시간은 `_retryAfter` 이다
        Rejected      ///< 메시지가 틀렸거나 인증에 실패했다. 다시 보내지 않고 로그를 남긴다
    };
} // namespace sw

namespace sw
{
    /** @brief 제공자가 돌려주는 결과 하나입니다. */
    struct PushDeliveryResult
    {
        uint64             _deliveryID{ 0 };
        Duration           _retryAfter{};
        PushDeliveryStatus _status{ PushDeliveryStatus::Delivered };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PushDeliveryQueue
     * @brief 제공자가 끝난 배달의 결과를 `pollResults` 까지 쌓고, HTTP 로 보낸 요청 id 를 배달 id 로 이어 두는 곳입니다. 제공자 기반(`IPushNotificationProvider`)이 든다(서비스 스레드 하나).
     * @details 응답을 배달로 되돌리는 일(잇기 꺼내기)과 결과 쌓기 · 넘기기만 맡는다. 응답을 상태로 바꾸는 규칙 · 자격 버리기는 제품마다 달라 제공자에 남는다.
     */
    class PushDeliveryQueue
    {
    public:
        /** @brief 배달 @p deliveryID 를 끝내고 결과를 쌓습니다. */
        void complete( uint64 deliveryID, PushDeliveryStatus status, Duration retryAfter = Duration::zero() ) { _resultBuffer.push( PushDeliveryResult{ deliveryID, retryAfter, status } ); }
        /** @brief HTTP 요청 @p requestID 의 응답이 배달 @p deliveryID 의 것임을 적어 둡니다. */
        void trackRequest( uint64 requestID, uint64 deliveryID ) { _mapRequestToDelivery[requestID] = deliveryID; }
        /** @brief 요청 @p requestID 에 이어 둔 배달 id 를 꺼내고 잇기를 지웁니다. 이 큐가 이은 요청이 아니면(토큰 요청 등) 빈 값입니다. */
        [[nodiscard]] optional<uint64> takeDelivery( uint64 requestID )
        {
            const auto requestIt = _mapRequestToDelivery.find( requestID );
            if ( requestIt == _mapRequestToDelivery.end() )
                return nullopt;
            const uint64 deliveryID = requestIt->second;
            _mapRequestToDelivery.erase( requestIt );
            return deliveryID;
        }
        /** @brief 쌓인 결과를 @p outListResult 뒤에 붙이고 붙인 개수를 돌려줍니다(`IPushNotificationProvider::pollResults` 의 몸통). */
        int32 pollResults( vector<PushDeliveryResult>& outListResult ) { return static_cast<int32>( _resultBuffer.moveAllTo( outListResult ) ); }

    private:
        EventBuffer<PushDeliveryResult> _resultBuffer{};
        unordered_map<uint64, uint64>   _mapRequestToDelivery{}; ///< HTTP 요청 id → 배달 id
    };
} // namespace sw

namespace sw
{
    /**
     * @class IPushNotificationProvider
     * @brief 푸시 제공자입니다. 서비스 스레드 하나에서 씁니다.
     */
    class IPushNotificationProvider
    {
    public:
        IPushNotificationProvider()                                                                                                                                  = default;
        IPushNotificationProvider( const IPushNotificationProvider& )                                                                                                = delete;
        IPushNotificationProvider& operator=( const IPushNotificationProvider& )                                                                                     = delete;
        virtual ~IPushNotificationProvider()                                                                                                                         = default;
        virtual string_view getProviderID() const                                                                                                                    = 0;
        virtual void        send( uint64 deliveryID, const string& deviceToken, const string& locale, const PushNotificationMessage& message, UnixMilliseconds now ) = 0;
        /** @brief 이 제공자가 토픽 발송(`sendToTopic`)을 하면 true 입니다. 발송기는 토픽 발송을 토픽을 아는 제공자에게만 맡깁니다. */
        virtual bool supportsTopics() const { return false; }
        /**
         * @brief 토픽을 구독한 모든 기기에 한 번에 보냅니다(전체 대상 알림 — 계정마다 보내지 않는다). 토픽 이름 규칙은 제공자가 정하며, 틀리면 `Rejected` 로 끝납니다.
         * @details `supportsTopics` 가 true 인 제공자만 구현한다. 결과는 `pollResults` 로 같은 배달 id 에 돌려준다(`InvalidToken` 은 토픽에 없다).
         */
        virtual void sendToTopic( uint64 deliveryID, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now )
        {
            (void)deliveryID;
            (void)topic;
            (void)message;
            (void)now;
        }
        /** @brief 서비스 틱마다 한 번 불립니다. 제공자의 HTTP 전송과 인증 갱신을 돌립니다. */
        virtual void update( UnixMilliseconds now ) { (void)now; }
        /** @brief 끝난 배달의 결과를 @p outListResult 뒤에 붙이고 붙인 개수를 반환합니다. */
        int32 pollResults( vector<PushDeliveryResult>& outListResult ) { return _deliveryQueue.pollResults( outListResult ); }

    protected:
        PushDeliveryQueue _deliveryQueue{}; ///< 결과 쌓기 · 요청 잇기는 제공자마다 같아 기반이 든다
    };
} // namespace sw
