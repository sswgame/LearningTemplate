#include "pch.h"

#include "Core/Foundation/Constants.h"

#include "GameFramework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryKitConfig.h"
#include "GameFramework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "GameFramework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"
#include "GameFramework/Runtime/Online/Server/OnlineServerConfig.h"
#include "GameFramework/Runtime/Online/Server/OnlineServerKit.h"
#include "GameFramework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "GameFramework/Runtime/Online/Store/Server/ServiceStore.h"

// 서버 디렉터리 키트의 서버 조립 — 점검 · 공지 · 접속 서버 배정 서비스와 바인딩을 만든다.
// 이 서버를 디렉터리에 등록하는 일(하트비트)은 키트가 아니라 런타임이 온라인 설정의 `_publicAddress` 로 한다.
// 설정은 `ServerDirectoryKitConfig` 이다.

namespace sw
{
    namespace
    {
        /**
         * @class ServerDirectoryOnlineServerKit
         * @brief 서버 디렉터리 키트의 서버 조립입니다.
         */
        class ServerDirectoryOnlineServerKit final : public OnlineServerKit<>
        {
        public:
            ServerDirectoryOnlineServerKit()
                : _service{}
                , _server{}
                , _settings{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                ServerDirectoryKitConfig kitConfig;
                if ( expected<void> result = entry.readSettings( kitConfig ); result.has_value() == false )
                    return result;
                static_cast<ServerDirectoryPolicy&>( _settings ) = kitConfig._refresh;
                _settings._listServerKind                        = std::move( kitConfig._listServerKind );
                // 점검 · 공지 창은 GM 키트가 `start` 에서 읽는다(GM 키트의 선택 의존). 점검 받아들이기 정책은 같은 서버의 `gameConnect` 가 게임 포트에 건다.
                const ServiceTTLConfig& announcementTTL = kitConfig._endedAnnouncementTTL;
                return registerServerService( context, entry, &_server )
                    .and_then( [&]
                { return exposeInterface<IServerDirectoryControl>( context, entry, _service ); } )
                    .and_then( [&]
                { return exposeInterface<IConnectAdmission>( context, entry, _service.getConnectAdmission() ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ServerDirectoryLogic::makeAnnouncementTTLRule( announcementTTL.getExpireAfterMs() ), announcementTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ServerDirectoryLogic::makeMaintenanceTTLRule( announcementTTL.getExpireAfterMs() ), announcementTTL ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the server directory needs a cache" } );
                ServerDirectoryDependencies dependencies;
                dependencies._pStore            = context._pStore;
                dependencies._pRouter           = context._pRouter;
                dependencies._pBus              = context._pBus;
                _settings._seatReservationTTLMs = static_cast<int64>( context._pConfig->_seatReservationSeconds ) * constant::time::kMillisecondsPerSecond;
                _settings._connectKind          = context._serverDescriptor._kind;
                _service.initialize( dependencies, _settings );
                // 게임 포트의 점검 정책은 표를 읽은 뒤에만 선다. 못 읽으면 모르는 채로 받거나 모두 거절하는 서버가 되므로 기동을 멈춘다(폴백 없음)
                if ( _service.loadNow( context._nowMs, Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( ServiceStore::kStopDrainMilliseconds ) ) ) == false )
                {
                    _service.shutdown();
                    return unexpected( Error{ ErrorKind::ExternalFailure, "the server directory could not read its maintenance and notice tables at startup" } );
                }
                _server.initialize( &_service, context._pMetricRegistry );
                return {};
            }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 서버 등록 · 배정 요청. */
            int32 getOpenJobCount() const override { return _service.getPendingCount(); }

            /** @brief 서버 목록 · 점검 공지 표에는 계정이 없다. */
            const IAfterDeleteAccount* getAfterDeleteAccount() const override { return nullptr; }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _server.shutdown();
                _service.shutdown();
            }

        private:
            ServerDirectoryLogic       _service;
            ServerDirectoryService     _server;
            ServerDirectoryLogicConfig _settings;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_SERVER_KIT( ServerDirectoryOnlineServerKit, OnlineServerKitName::kDirectory );
} // namespace sw
