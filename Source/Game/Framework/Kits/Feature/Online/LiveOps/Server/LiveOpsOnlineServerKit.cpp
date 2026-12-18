#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsLogic.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsService.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/Fake/FakePushProvider.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSender.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Network/DevOnlineExtension.h"

// 라이브 운영 키트의 서버 조립 — 기간 이벤트 · 원격 설정 값 · 기기 등록 · 푸시 발송 서비스와 바인딩을 만든다.
// 실제 푸시 제공자(FCM · APNS, `PushProviderConfig`)는 설정이 있을 때만 만든다. 자격은 환경 변수에서 읽고, 없으면 서버 기동이 실패한다.
// 설정은 `LiveOpsKitConfig` 이다.

namespace sw
{
    class IPushNotificationProvider;

    template <typename T>
    class RegistrationSlot;

    /**
     * @struct LiveOpsDevExtension
     * @brief 라이브 운영 키트의 개발 대체물 값입니다. DevOnline 단위(이 파일 아래)가 올리고 단위가 없는 구성(배포)에서 `_bFakePush` 를 켜면 기동 오류다.
     */
    struct LiveOpsDevExtension
    {
        using CreateFakePushProviderFunction = unique_ptr<IPushNotificationProvider> ( * )();

        CreateFakePushProviderFunction _pCreateFakePushProvider{ nullptr }; ///< `_bFakePush` 가 발송기에 올리는 가짜 제공자("fake")를 만든다

        static RegistrationSlot<const LiveOpsDevExtension>& getDevOnline(); ///< 개발 대체물 칸(`SW_DEFINE_DEV_ONLINE_EXTENSION` 이 정의 — `DevOnlineExtension` 으로 읽는다)
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 푸시 발송기를 기반의 오프라인 푸시 창으로 내놓습니다. 우편함 키트가 접속하지 않은 계정의 새 우편에 부릅니다. */
        class LiveOpsOfflinePush final : public IOfflinePushSender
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

        /**
         * @class LiveOpsOnlineServerKit
         * @brief 라이브 운영 키트의 서버 조립입니다. 발송기는 맡긴 저장 일이 끝날 때까지(저장소를 내린 뒤) 살아 있어야 하므로 키트와 수명이 같습니다.
         */
        class LiveOpsOnlineServerKit final : public OnlineServerKit<>
        {
        public:
            LiveOpsOnlineServerKit()
                : _service{}
                , _server{}
                , _dispatcher{}
                , _offlinePush{ &_dispatcher }
                , _pFakeProvider{}
                , _providerSet{}
                , _afterDeleteAccount{ &_dispatcher }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                LiveOpsKitConfig kitConfig;
                expected<void>   settings = entry.readSettings( kitConfig );
                if ( settings.has_value() == false )
                    return settings;
                const expected<optional<AbsolutePath>> providersFile = entry.resolveFile( kitConfig._pushProvidersFile, "_pushProvidersFile" );
                if ( providersFile.has_value() == false )
                    return unexpected( providersFile.error() );
                const expected<optional<AbsolutePath>> trustFile = entry.resolveFile( kitConfig._pushTrustFile, "_pushTrustFile" );
                if ( trustFile.has_value() == false )
                    return unexpected( trustFile.error() );
                if ( _dispatcher.initialize( context._pStore, kitConfig ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the push dispatcher refused its settings (it logged which one)" } );
                // 오프라인 푸시는 우편함 키트가 접속하지 않은 계정의 새 우편에, 이벤트 운영은 GM 키트가 쓴다. 부르는 것은 모든 키트가 시작한 뒤다.
                expected<void> assembled = createPushProviders( *providersFile, *trustFile, context )
                                               .and_then( [&]
                { return registerFakePush( kitConfig._bFakePush ); } )
                                               .and_then( [&]
                { return registerServerService( context, entry, &_server ); } )
                                               .and_then( [&]
                { return exposeInterface<IOfflinePushSender>( context, entry, _offlinePush ); } )
                                               .and_then( [&]
                { return exposeInterface<ILiveEventControl>( context, entry, _service ); } )
                                               .and_then( [&]
                { return addTTLRule( context, entry, PushNotificationDispatcher::makeTopicClaimTTLRule( kitConfig._pushClaimTTL.getExpireAfter() ), kitConfig._pushClaimTTL ); } );
                if ( assembled.has_value() == false )
                    shutdown(); // 초기화에 실패한 키트는 shutdown 을 받지 않는다 — 만든 제공자를 여기서 내린다
                return assembled;
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the push dispatcher needs the cache router to count the per-account push limit across servers" } );
                _dispatcher.attachCache( *context._pRouter ); // 호스트가 선 뒤에야 라우터가 있다
                LiveOpsDependencies dependencies;
                dependencies._pStore        = context._pStore;
                dependencies._pBus          = context._pBus;
                dependencies._pRemoteConfig = context._pRemoteConfig;
                _service.initialize( dependencies );
                _server.initialize( &_service, &_dispatcher, context._metricRegistry );
                return {};
            }

            /** @brief 탈퇴한 계정의 기기 푸시 토큰과 메모리에 남은 재시도 배달을 지운다(`PushNotificationDispatcher::deleteAccountWithDeliveries`). 운영 이벤트 정의 · 토픽 알림 표에는 계정이 없다. */
            const IAfterDeleteAccount* getAfterDeleteAccount() const override { return &_afterDeleteAccount; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 요청. */
            int32 getOpenJobCount() const override { return _service.getPendingCount(); }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _server.shutdown();
                _service.shutdown();
                _dispatcher.detachCache();
            }

            void shutdown() override
            {
                // 저장소를 종료하고 남은 완료(배달 시작)를 돌린 뒤다 — 발송기가 빌려 쓰던 제공자를 내린다.
                _providerSet.shutdown();
            }

        private:
            /** @brief 설정 `_bFakePush` 이면 가짜 제공자를 발송기에 올립니다(DevOnline 단위가 만든다 — 그 단위가 없는 구성은 거절한다). */
            [[nodiscard]] expected<void> registerFakePush( bool bFakePush )
            {
                if ( bFakePush == false )
                    return {};
                const expected<const LiveOpsDevExtension*> devExtension = DevOnlineExtension<LiveOpsDevExtension>::require();
                if ( devExtension.has_value() == false )
                    return unexpected( devExtension.error() );
                _pFakeProvider = ( *devExtension )->_pCreateFakePushProvider();
                if ( _dispatcher.registerProvider( _pFakeProvider.get() ) )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "the fake push provider could not be registered" } );
            }

            /** @brief 설정 파일을 읽어 실제 푸시 제공자를 만들고 발송기에 등록합니다. 파일을 정하지 않았으면 실제 제공자가 없습니다. */
            [[nodiscard]] expected<void> createPushProviders( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, const OnlineServerKitContext& context )
            {
                HTTP2ConnectionDesc http2Settings;
                http2Settings._maxControlRepliesPerSecond = context._pConfig->_maxHTTP2ControlRepliesPerSecond;
                expected<void> providers                  = _providerSet.initialize( providersFile, trustFile, context._clock, http2Settings );
                if ( providers.has_value() == false )
                    return providers;
                for ( int32 index = 0; index < _providerSet.getProviderCount(); ++index )
                {
                    if ( _dispatcher.registerProvider( _providerSet.getProvider( index ) ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "push provider ids must be unique" } );
                }
                return {};
            }

        private:
            LiveOpsLogic                                                                                                                                       _service;
            LiveOpsService                                                                                                                                     _server;
            PushNotificationDispatcher                                                                                                                         _dispatcher;
            LiveOpsOfflinePush                                                                                                                                 _offlinePush;   ///< 발송기를 빌려 쓰므로 뒤에 선언한다
            unique_ptr<IPushNotificationProvider>                                                                                                              _pFakeProvider; ///< `_bFakePush` 의 가짜 제공자(DevOnline 단위가 만든다). 발송기가 빌려 쓴다
            OnlineProviderGroup<PushProviderConfig>                                                                                                            _providerSet;
            AfterDeleteAccountMember<PushNotificationDispatcher, &PushNotificationDispatcher::deleteAccountWithDeliveries, IAfterDeleteAccount::kFirstVersion> _afterDeleteAccount;
        };

        struct LiveOpsDevOnlineInternal
        {
            static unique_ptr<IPushNotificationProvider> createFakePushProvider()
            {
                return make_unique<FakePushProvider>();
            }

            static constexpr LiveOpsDevExtension kDevExtension{ &createFakePushProvider };
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEFINE_DEV_ONLINE_EXTENSION( LiveOpsDevExtension, "_bFakePush" )

    SW_REGISTER_ONLINE_SERVER_KIT( LiveOpsOnlineServerKit, OnlineServerKitName::kLiveOps );

    SW_REGISTER_DEV_ONLINE_EXTENSION( LiveOpsDevExtension, LiveOpsDevOnlineInternal::kDevExtension );
} // namespace sw
