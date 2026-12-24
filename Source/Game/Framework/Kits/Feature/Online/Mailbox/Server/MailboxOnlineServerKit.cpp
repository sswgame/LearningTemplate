#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxService.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 우편함 키트의 서버 조립 — 우편함 서비스를 만든다. 수령은 원장 이동이라 계정 잔액 상한과 이전 가능 여부를 경제 키트의 원장 정책(화폐 카탈로그, 필수 의존)으로 받는다. 설정은 `MailboxKitConfig` 이다.

namespace sw
{
    namespace
    {
        /**
         * @class MailboxOnlineServerKit
         * @brief 우편함 키트의 서버 조립입니다.
         */
        // 원장 정책은 필수다. 수령이 계정 상한과 이전 불가 자산을 가르는 기준이라 경제 키트 없이 서면 다른 계정이 맡긴 유료 재화도 받는다.
        class MailboxOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<const ILedgerPolicy>,
                                                                    OnlineKitOptional<AccountPresence, IBalanceChangedListener, IOfflinePushSink, const IAccountNameIndex, const IAccountBlockList>>
        {
        public:
            MailboxOnlineServerKit()
                : _service{}
                , _settings{}
                , _accountDeletionHook{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                MailboxKitConfig kitConfig;
                expected<void>   result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                static_cast<MailboxDeliveryPolicy&>( _settings ) = kitConfig._delivery;
                _settings._sweepInterval                         = kitConfig._sweepInterval;
                _settings._maxClaimAllCount                      = kitConfig._maxClaimAllCount;
                _settings._maxClaimAllScanCount                  = kitConfig._maxClaimAllScanCount;
                _settings._claimedRetention                      = Duration::fromDays( kitConfig._claimedRetentionDays );
                _settings._parcel                                = kitConfig._parcel;
                expected<void> registerServerServiceResult       = registerServerService( context, entry, &_service );
                if ( registerServerServiceResult.has_value() == false )
                    return registerServerServiceResult;
                const ServiceTTLConfig& campaignTTL = kitConfig._endedCampaignTTL;
                return addTTLRule( context, entry, ServiceMailCampaign::makeCampaignTTLRule( campaignTTL.getExpireAfter() ), campaignTTL ).and_then( [&]
                { return addTTLRule( context, entry, ServiceMailCampaign::makeClaimTTLRule( campaignTTL.getExpireAfter() ), campaignTTL ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                _settings._pPresence            = interfaces.find<AccountPresence>();         // 계정 키트(다른 서버에 붙은 계정)
                _settings._pBalanceNotification = interfaces.find<IBalanceChangedListener>(); // 경제 키트(수령 · 만료 반환의 잔액 변경 알림)
                _settings._pOfflinePush         = interfaces.find<IOfflinePushSink>();        // 라이브 운영 키트(접속하지 않은 계정의 기기 푸시)
                _settings._pScheduler           = context._pScheduler;                        // 만료 정리를 예약 작업(`mail.sweep`)으로 서버 하나만 돌린다
                _settings._pNameIndex           = interfaces.find<const IAccountNameIndex>(); // 계정 키트(소포를 받는 사람)
                _settings._pBlockList           = interfaces.find<const IAccountBlockList>(); // 친구 키트(차단)
                if ( _service.initialize( *context._pStore, interfaces.get<const ILedgerPolicy>(), _settings, context._metricRegistry ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the mailbox service needs a store, a sweep interval of at least a minute and a claimed-mail retention" } );
                return {};
            }

            /** @brief 탈퇴한 계정의 받은 우편 · 보낸 기록 · 캠페인 수령을 지운다(`MailboxStoreLogic::deleteAccount`). */
            const IAccountDeletionHook* getAccountDeletionHook() const override { return &_accountDeletionHook; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 끝나지 않은 우편 호출. */
            int32 getOpenJobCount() const override { return _service.getOpenJobCount(); }

            void stop() override
            {
                // 맡긴 요청 · 만료 정리 · 캠페인 읽기를 회수한다 — 저장소를 종료하기 전.
                if ( isStarted() )
                    _service.shutdown();
            }

        private:
            MailboxService                                                                                      _service;
            MailboxServiceDesc                                                                                  _settings;
            AccountDeletionHookFunction<&MailboxStoreLogic::deleteAccount, IAccountDeletionHook::kFirstVersion> _accountDeletionHook;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_SERVER_KIT( MailboxOnlineServerKit, OnlineServerKitName::kMailbox );
} // namespace sw
