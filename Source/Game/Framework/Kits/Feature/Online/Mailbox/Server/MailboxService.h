/**
 * @file MailboxService.h
 * @brief 우편함 서비스(서버)입니다. 목록, 읽음, 수령, 모두 받기, 지우기를 저장소 작업으로 맡기고 완료에서 응답하며, 주기마다 만료 정리와 캠페인 다시 읽기를 맡깁니다.
 * @details - 프로토콜 표로 선다(`OnlineProtocolService`). 메서드마다 `handleCall` 이 저장소 작업 하나를 맡기고, 완료가 같은 표지로 응답한다. 저장소 완료는 호스트가 서비스 틱 전에 회수한다.
 *          - 수령과 모두 받기에는 멱등 키가 필수이다. 전송 계층의 응답 기억이 재시도를 받아 주고, 원장 쪽은 우편 토큰 분개 키가 중복을 막는다.
 *          - 만료 정리는 서버가 여러 대여도 된다. 우편마다 버전 조건과 분개 키를 쓰므로 하나만 이기고, 진 쪽은 실패 수에 들어간다.
 *          - 캠페인 목록은 메모리에 두고 `_campaignRefresh` 마다 다시 읽는다. 서버가 둘이면 그만큼 늦게 보일 수 있으며, 수령은 저장소가 막는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresenceTracker.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Network/Message/NetRequestClient.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct OnlineCallContext;
    class OnlineServiceHost;
    struct ScheduledRun;
    struct ServiceMailNotification;

    class IAccountDirectory;
    class AccountPresence;
    class IBalanceChangedListener;
    class ILedgerPolicy;
    class IOfflinePushSink;
    class IAccountBlockList;
    class IAccountNameIndex;
    class ServiceStore;
    class MetricCounter;
    class MetricRegistry;
    class ServiceScheduler;

    /** @brief 우편함 서비스 설정입니다. 포인터는 빌려 씁니다. */
    struct MailboxServiceDesc : MailboxDeliverySettings
    {
        int32                    _maxClaimAllCount{ 0 };           ///< 필수. 모두 받기 한 번에 받는 우편 수(`MailboxKitConfig::_maxClaimAllCount`). 0 이하면 `initialize` 가 거절한다
        int32                    _maxClaimAllScanCount{ 0 };       ///< 필수. 모두 받기 한 번에 훑는 우편 레코드 수(`MailboxKitConfig::_maxClaimAllScanCount`)
        Duration                 _claimedRetention{};              ///< 필수. 받은 우편을 남기는 기간이다(`MailboxKitConfig::_claimedRetentionDays`). 0 이하면 서지 않는다
        Duration                 _sweepInterval{};                 ///< 만료 정리 주기이다. 그 주기의 예약 작업(`mail.sweep`)으로 서버 하나만 돌린다(1 분 이상)
        ServiceScheduler*        _pScheduler{ nullptr };           ///< 필수. 서버 조립의 예약 테이블이다. 없으면 기동 실패다
        AccountPresence*         _pPresence{ nullptr };            ///< 다른 서버에 붙은 계정을 찾고 알림을 넘긴다. 서버 한 대 구성(`OnlineServerTopology`)에서만 null 이다
        IBalanceChangedListener* _pBalanceNotification{ nullptr }; ///< 수령 · 만료 반환으로 바뀐 잔액을 그 계정에 알린다. 경제 키트가 없으면 null 이다
        IOfflinePushSink*        _pOfflinePush{ nullptr };         ///< 접속하지 않은 계정의 기기 푸시이다(라이브 운영 키트). 없으면 오프라인 계정에는 알리지 않는다
        MailboxParcelSettings    _parcel{};                        ///< 필수. 소포 요금 · 배송 · 분실 · 하루 상한(`MailboxKitConfig::_parcel`)
        const IAccountNameIndex* _pNameIndex{ nullptr };           ///< 소포를 받는 사람을 이름으로 찾는다(계정 키트). 없으면 소포 보내기는 kUnavailable 이다
        const IAccountBlockList* _pBlockList{ nullptr };           ///< 받는 사람이 보낸 사람을 막았는지 본다(친구 키트). 그 키트가 없으면 차단도 없다
    };

    /** @class MailboxService @brief 우편함 요청 처리기입니다. 서비스 스레드에서 씁니다. */
    REFLECT( DevOnly )
    class SW_KIT_SERVER_API MailboxService final : public OnlineProtocolService<MailboxService, MailboxProtocol>
    {
    public:
        REFLECT_BODY( DevOnly );

        static constexpr const utf8* kSweepJobID = "mail.sweep";

        MailboxService();
        ~MailboxService() override;

        MailboxService( const MailboxService& )            = delete;
        MailboxService& operator=( const MailboxService& ) = delete;

        /**
         * @brief 설정 값이 범위 밖이면 false 를 반환합니다. 첫 `tick` 이 캠페인 읽기를 맡깁니다.
         * @param ledgerPolicy 수령이 볼 계정 상한과 이전 가능 여부다(화폐 카탈로그, 빌려 쓴다). 참조로 받는다. 정책 없이 서면 다른 계정이 맡긴 유료 재화도 받는다.
         */
        [[nodiscard]] bool initialize( ServiceStore& store, const ILedgerPolicy& ledgerPolicy, const MailboxServiceDesc& settings, MetricRegistry& metricRegistry );
        /** @brief 맡긴 작업(요청, 만료 정리, 캠페인)이 끝날 때까지 저장소를 회수합니다. 상한은 5초이며 저장소를 종료하기 전에 부릅니다. */
        void shutdown();

        /**
         * @brief 프로토콜 표의 메서드입니다. 요청 하나의 저장소 작업을 맡기고 완료에서 응답한다. 내려가는 중이면 일시 장애로 답하고, 캠페인은 목록의 첫 페이지에만 싣는다.
         * @details 로그인 · 본문 · 멱등 키는 기반이 먼저 걸렀다. 몸통과 메서드마다의 명시적 인스턴스는 .cpp 에 있다.
         */
        template <typename TMethod>
        void handleCall( OnlineServerCall<TMethod> call, const OnlineCallContext& context, const typename TMethod::Request& request );

        /** @brief 주기가 되면 만료 정리와 캠페인 다시 읽기 작업을 맡깁니다. 앞의 작업이 끝나지 않았으면 건너뜁니다. */
        void update( UnixMilliseconds now );
        // IOnlineServerService
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        // 예약 작업 — 만료 정리 회차를 차지했다
        void onScheduledRun( const ScheduledRun& run );

    private:
        /** @brief 만료 정리의 완료입니다. 지표 `mailbox_expired_total{action}` 을 갱신하며 바퀴가 남았으면 다음 틱에 바로 잇습니다. */
        void completeSweep( const MailboxSweepStats& stats, ServiceStoreCompletion completion );
        /** @brief 새 우편 알림의 완료입니다. 이 서버의 계정에는 알림을, 다른 서버의 계정에는 중계를, 접속하지 않은 계정에는 기기 푸시를 보냅니다. */
        void completeNotifications( ServiceStoreResult result, vector<ServiceMailNotification>& inoutListNotification );
        /** @brief 캠페인 다시 읽기의 완료입니다. 활성 캠페인과 곧 열릴 캠페인만 남겨 캐시를 바꿉니다. */
        void completeCampaignRefresh( ServiceStoreResult result, vector<ServiceMailCampaign>& inoutListCampaign, ServiceStoreCompletion completion );
        /** @brief 다른 서버에 있을 수 있는 계정을 찾은 답입니다. 붙어 있으면 중계하고, 아니면 기기 푸시를 보낸다. */
        void handleMailPresenceResult( AccountID accountID, const AccountPresenceResult& result, const MailboxNewMail& newMail );
        void sendOfflinePush( AccountID accountID );
        /** @brief 수령 · 소포 보내기로 바뀐 잔액을 그 계정에 알립니다(경제 키트의 `BalanceChanged`). 경제 키트가 없으면 하지 않는다. */
        void notifyAccountBalances( AccountID accountID, const MailboxServiceResult& serviceResult, const vector<LedgerBalance>& listBalance ) const;

    private:
        vector<ServiceMailCampaign> _listCampaign;
        MailboxServiceDesc          _settings;
        const ILedgerPolicy*        _pLedgerPolicy;        ///< `initialize` 의 원장 정책이다. 그 전에만 null 이다
        AccountPresenceTracker      _presenceFinds;        ///< 다른 서버에 붙은 계정을 찾는 새 우편 알림(`initialize` 가 묶고 `shutdown` 이 푼다)
        MetricCounter*              _arrExpiredCounter[3]; ///< discarded · returned · removed
        UnixMilliseconds            _now;
        ServiceTTLDuePass           _sweepPass; ///< 만료 정리가 돌고 있는 바퀴다. 묶음 사이에 이어 준다
        PROPERTY( Transient )
        ServicePeriodicJob _sweepJob;        ///< 만료 정리이다. 주기 없이 예약 회차로만 돈다
        ServicePeriodicJob _campaignJob;     ///< 캠페인 다시 읽기이다
        ServicePeriodicJob _notificationJob; ///< 새 우편 알림 가져가기이다
    };

    // 몸통은 .cpp 의 명시적 인스턴스다 — 프로토콜 표를 도는 다른 TU(테스트)가 몸통 없이 링크로 찾게 선언해 둔다.
    extern template void MailboxService::handleCall<MailboxMethod::List>( OnlineServerCall<MailboxMethod::List>, const OnlineCallContext&, const MailboxListRequest& );
    extern template void MailboxService::handleCall<MailboxMethod::MarkRead>( OnlineServerCall<MailboxMethod::MarkRead>, const OnlineCallContext&, const MailboxMailRequest& );
    extern template void MailboxService::handleCall<MailboxMethod::Claim>( OnlineServerCall<MailboxMethod::Claim>, const OnlineCallContext&, const MailboxMailRequest& );
    extern template void MailboxService::handleCall<MailboxMethod::ClaimAll>( OnlineServerCall<MailboxMethod::ClaimAll>, const OnlineCallContext&, const OnlineNoBody& );
    extern template void MailboxService::handleCall<MailboxMethod::Delete>( OnlineServerCall<MailboxMethod::Delete>, const OnlineCallContext&, const MailboxMailRequest& );
    extern template void MailboxService::handleCall<MailboxMethod::SendParcel>( OnlineServerCall<MailboxMethod::SendParcel>, const OnlineCallContext&, const MailboxParcelRequest& );
    extern template void MailboxService::handleCall<MailboxMethod::ReturnParcel>( OnlineServerCall<MailboxMethod::ReturnParcel>, const OnlineCallContext&, const MailboxMailRequest& );
} // namespace sw
