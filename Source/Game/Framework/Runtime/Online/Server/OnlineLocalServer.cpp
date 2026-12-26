/**
 * @file OnlineLocalServer.cpp
 * @brief 개발 구성의 프로세스 안 온라인 서버입니다. 전용 서버와 같은 설정 파일로 서버 조립(`OnlineServerRuntime`)을 세우고 루프백에서 평문으로 받습니다.
 * @details 세션은 창구(`IOnlineLocalServerFactory`)로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않습니다. 이 폴더(`Server/`)는 클라이언트 구성이 짓지 않으므로
 *          클라이언트 구성에는 공장이 없고 세션이 그 까닭을 돌려줍니다. 언리얼 PIE 의 전용 서버, UGS 의 에디터 안 서비스 자리다(기억).
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/ServerConfig.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"
#include "Game/Framework/Runtime/Online/Service/IOnlineLocalServer.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @class OnlineLocalServer @brief 세션이 드는 서버 조립 하나입니다. 지우면 만든 역순으로 내립니다. */
    class OnlineLocalServer final : public IOnlineLocalServer
    {
    public:
        OnlineLocalServer()
            : _metricRegistry{}
            , _runtime{}
        {
        }
        ~OnlineLocalServer() override { _runtime.shutdown(); }

        OnlineLocalServer( const OnlineLocalServer& )            = delete;
        OnlineLocalServer& operator=( const OnlineLocalServer& ) = delete;

        [[nodiscard]] expected<void> initialize( OnlineServerRuntimeDesc settings, UnixMilliseconds now )
        {
            settings._pMetricRegistry = &_metricRegistry;
            return _runtime.initialize( std::move( settings ), now );
        }

        uint16        getListenPort() const override { return _runtime.getListenPort(); }
        void          update( UnixMilliseconds now ) override { _runtime.update( now ); }
        ServiceStore* findStore() const override { return _runtime.getContext()._pStore; }

    private:
        MetricRegistry      _metricRegistry; ///< 내보내지 않는 프로세스 안 서버의 지표다. 런타임보다 먼저 서고 늦게 진다
        OnlineServerRuntime _runtime;
    };

    /** @class OnlineLocalServerFactory @brief 프로세스 안 서버를 만드는 모듈 창구입니다(`SW_MODULE_PROVIDER`). 이름 해시가 함수 서명 글이라 `sw` 에 둔다. */
    class OnlineLocalServerFactory final : public IOnlineLocalServerFactory
    {
    public:
        static constexpr const utf8* kModuleProviderName = "OnlineLocalServerFactory";

        expected<unique_ptr<IOnlineLocalServer>> createLocalServer( string_view serverConfigPath, const IClock& clock, UnixMilliseconds now ) override
        {
            const string            serverPath{ serverConfigPath };
            const string            onlinePath = OnlineServerConfig::makeConfigPath( serverConfigPath );
            ServerConfig            serverConfig;
            OnlineServerRuntimeDesc settings;
            if ( ConfigSubsystem::readConfigFile( serverConfig, ConfigSubsystem::resolveConfigPath( serverPath ) ) != ReadResult::Read ||
                 OnlineServerConfig::readFile( settings._config, ConfigSubsystem::resolveConfigPath( onlinePath ) ) != ReadResult::Read )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the server config or its online config could not be read", serverPath } );
            expected<void> stores = OnlineServerRuntime::resolveStores( serverConfig, settings._config, settings );
            if ( stores.has_value() == false )
                return unexpected( stores.error() );
            settings._config._ioThreadCount = 0; // 세션의 `update` 가 전송을 돌린다
            settings._bTLS                  = SW_FALSE;
            settings._pClock                = &clock;
            settings._listenAddress         = NetAddress::makeLoopback( 0 );
            // GM 리슨도 전용 서버처럼 `_adminServicePort` 를 따른다(없으면 GM 키트가 기동을 멈춘다). 주소는 `_adminListenAddress` 의 기본값(루프백의 아무 포트)이다.
            settings._bAdminListener              = serverConfig._adminServicePort > 0 ? SW_TRUE : SW_FALSE;
            settings._gamePort                    = static_cast<uint16>( serverConfig._gamePort ); // 디렉터리가 배정하는 게임 포트다(0 이면 티켓 손님이 열지 못한다) — 게임 서버는 이 프로세스가 띄우지 않는다
            unique_ptr<OnlineLocalServer> server  = make_unique<OnlineLocalServer>();
            expected<void>                started = server->initialize( std::move( settings ), now );
            if ( started.has_value() == false )
                return unexpected( started.error() ); // 만든 것은 `server` 의 소멸이 내린다
            return unique_ptr<IOnlineLocalServer>( std::move( server ) );
        }
    };

    SW_MODULE_PROVIDER( Engine, OnlineLocalServerFactory, IOnlineLocalServerFactory );
} // namespace sw
