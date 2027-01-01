#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsLogic.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsService.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 라이브 운영 키트의 서버 조립 — 기간 이벤트 · 원격 설정 값 · 기기 등록 · 푸시 발송 서비스와 바인딩을 만든다.
// 실제 푸시 제공자(FCM · APNS, `PushProviderConfig`)는 설정이 있을 때만 만든다. 자격은 환경 변수에서 읽고, 없으면 서버 기동이 실패한다.
// 설정은 `LiveOpsKitConfig` 이다.

namespace sw
{
    namespace
    {
        /** @brief 푸시 발송기를 기반의 오프라인 푸시 창으로 내놓습니다. 우편함 키트가 접속하지 않은 계정의 새 우편에 부릅니다. */
        class LiveOpsOfflinePush final : public IOfflinePushSink
        {
        public:
            explicit LiveOpsOfflinePush( PushNotificationDispatcher* pDispatcher )
                : _pDispatcher{ pDispatcher }
            {
            }

            void sendOfflinePush( AccountID accountID, string_view titleKey, string_view bodyKey, string_view deepLink, UnixMilliseconds now ) override
            {
                PushNotificationMessage message;
                message._titleKey = string( titleKey );
                message._bodyKey  = string( bodyKey );
                message._deepLink = string( deepLink );
                _pDispatcher->notifyAccount( accountID, message, now );
            }

        private:
            PushNotificationDispatcher* _pDispatcher;
        };

        /** @brief 이벤트 열림 조회를 일정에 따라 열리는 기능의 키트에 내놓는 창입니다. */
        class LiveOpsEventQuery final : public ILiveEventQuery
        {
        public:
            explicit LiveOpsEventQuery( const LiveOpsLogic* pService )
                : _region{}
                , _pService{ pService }
            {
            }

            void setRegion( string_view region ) { _region = string( region ); }

            bool isLiveEventOpen( string_view eventID, AccountID accountID, UnixMilliseconds now ) const override
            {
                // 서버가 여는 기능이라 클라이언트 빌드 하한(`_minBuildVersion`)으로 닫지 않는다
                return _pService->isEventActive( eventID, accountID, _region, ~uint32{ 0 }, now );
            }

        private:
            string              _region;
            const LiveOpsLogic* _pService;
        };

        /**
         * @class LiveOpsOnlineServerKit
         * @brief 라이브 운영 키트의 서버 조립입니다. 발송기는 맡긴 저장 일이 끝날 때까지(저장소를 내린 뒤) 살아 있어야 하므로 키트와 수명이 같습니다.
         */
        class LiveOpsOnlineServerKit final : public OnlineServerKit<>
        {
        public:
            LiveOpsOnlineServerKit()
                : _logic{}
                , _service{}
                , _dispatcher{}
                , _offlinePush{ &_dispatcher }
                , _eventQuery{ &_logic }
                , _providerSet{}
                , _accountDeletionListener{ &_dispatcher }
                , _settings{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                expected<void> settings = entry.readSettings( _settings );
                if ( settings.has_value() == false )
                    return settings;
                const LiveOpsKitConfig& kitConfig = _settings;
                if ( _dispatcher.initialize( context._pStore, kitConfig ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the push dispatcher refused its settings (it logged which one)" } );
                // 오프라인 푸시는 우편함 키트가 접속하지 않은 계정의 새 우편에, 이벤트 운영은 GM 키트가 쓴다. 부르는 것은 모든 키트가 시작한 뒤다.
                expected<void> assembled = createPushProviders( entry, context, kitConfig )
                                               .and_then( [&]
                { return registerServerService( context, entry, &_service ); } )
                                               .and_then( [&]
                { return exposeInterface<IOfflinePushSink>( context, entry, _offlinePush ); } )
                                               .and_then( [&]
                { return exposeInterface<ILiveEventControl>( context, entry, _logic ); } )
                                               .and_then( [&]
                { return exposeInterface<ILiveEventQuery>( context, entry, _eventQuery ); } )
                                               .and_then( [&]
                { return addTTLRule( context, entry, PushNotificationDispatcher::makeTopicClaimTTLRule( kitConfig._pushClaimTTL.getExpireAfter() ), kitConfig._pushClaimTTL ); } )
                                               .and_then( [&]
                { return addTTLRule( context, entry, LiveOpsLogic::makeEventTTLRule( kitConfig._endedEventTTL.getExpireAfter() ), kitConfig._endedEventTTL ); } );
                if ( assembled.has_value() == false )
                    shutdown(); // 초기화에 실패한 키트는 shutdown 을 받지 않는다 — 만든 제공자를 여기서 내린다
                return assembled;
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the push dispatcher needs the cache router to count the per-account push limit across servers" } );
                _dispatcher.attachCache( *context._pRouter ); // 호스트가 선 뒤에야 라우터가 있다
                LiveOpsLogic::Dependencies dependencies;
                dependencies._pStore            = context._pStore;
                dependencies._pBus              = context._pBus;
                dependencies._pRemoteConfig     = context._pRemoteConfig;
                dependencies._eventReloadPeriod = _settings._eventReloadPeriod;
                dependencies._eventStartGrace   = _settings._eventStartGrace;
                _logic.initialize( dependencies );
                _eventQuery.setRegion( context._serverDescriptor._region );
                _service.initialize( &_logic, &_dispatcher, context._metricRegistry );
                return {};
            }

            /** @brief 탈퇴한 계정의 기기 푸시 토큰과 메모리에 남은 재시도 배달을 지운다(`PushNotificationDispatcher::deleteAccountWithDeliveries`). 운영 이벤트 정의 · 토픽 알림 표에는 계정이 없다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return &_accountDeletionListener; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 요청과 보내는 중인 푸시(토픽 표를 쓴 서버가 보내지 않고 내려가면 그 알림은 아무도 보내지 않는다). */
            int32 getOpenJobCount() const override { return _logic.getPendingCount() + _dispatcher.getOpenJobCount(); }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _service.shutdown();
                _logic.shutdown();
                _dispatcher.detachCache();
            }

            void shutdown() override
            {
                // 저장소를 종료하고 남은 완료(배달 시작)를 돌린 뒤다 — 발송기가 빌려 쓰던 제공자를 내린다.
                _providerSet.shutdown();
            }

        private:
            /** @brief 설정 파일을 읽어 실제 푸시 제공자를 만들고 발송기에 등록합니다. 파일을 정하지 않았으면 실제 제공자가 없습니다. */
            [[nodiscard]] expected<void> createPushProviders( const OnlineServerKitEntry& entry, const OnlineServerKitContext& context, const LiveOpsKitConfig& kitConfig )
            {
                expected<void> providers = _providerSet.initialize( entry, context, kitConfig._pushProvidersFile, kitConfig._pushTrustFile );
                if ( providers.has_value() == false )
                    return providers;
                for ( int32 index = 0; index < _providerSet.getProviderCount(); ++index )
                {
                    if ( _dispatcher.registerProvider( _providerSet.getProvider( index ) ) == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "push provider ids must be unique" } );
                }
                return {};
            }

        private:
            LiveOpsLogic                                                                                                                                                 _logic;
            LiveOpsService                                                                                                                                               _service;
            PushNotificationDispatcher                                                                                                                                   _dispatcher;
            LiveOpsOfflinePush                                                                                                                                           _offlinePush; ///< 발송기를 빌려 쓰므로 뒤에 선언한다
            LiveOpsEventQuery                                                                                                                                            _eventQuery;
            OnlineProviderGroup<PushProviderConfig>                                                                                                                      _providerSet;
            AccountDeletionListenerMember<PushNotificationDispatcher, &PushNotificationDispatcher::deleteAccountWithDeliveries, IAccountDeletionListener::kFirstVersion> _accountDeletionListener;
            LiveOpsKitConfig                                                                                                                                             _settings; ///< `initialize` 가 읽어 `start` 가 로직에 넘긴다
        };
    } // namespace

    const OnlineServerKitAutoRegister<LiveOpsOnlineServerKit> s_liveOpsOnlineServerKitAutoRegister{ OnlineServerKitName::kLiveOps };
} // namespace sw
