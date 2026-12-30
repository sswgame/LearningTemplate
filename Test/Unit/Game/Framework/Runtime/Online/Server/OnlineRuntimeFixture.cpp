#include "pch.h"

#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::test
{
    namespace
    {
        /** @brief 설정으로 서는 조립(`OnlineRuntimeFixture`)에 테스트 로그인을 올리는 키트입니다. 설정의 `testLogin` 이 고릅니다. */
        class TestLoginServerKit final : public OnlineServerKit<>
        {
        public:
            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                return registerServerService( context, entry, &_service );
            }

            [[nodiscard]] expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                (void)context;
                return {};
            }

            /** @brief 테스트 키트는 표가 없다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            void stop() override {}

        private:
            TestLoginLogic _service{};
        };
    } // namespace

    expected<void> OnlineRuntimeFixture::fromConfig( string_view serverJSON, string_view onlineJSON, UnixMilliseconds serverNow )
    {
        ServerConfig              serverConfig;
        OnlineServerRuntime::Desc settings;
        if ( ConfigReader::readConfigJSON( serverConfig, serverJSON, "server config" ) == false || ConfigReader::readConfigJSON( settings._config, onlineJSON, "online config" ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the server or online config text could not be read" } );
        expected<void> stores = OnlineServerRuntime::resolveStores( serverConfig, settings._config, settings );
        if ( stores.has_value() == false )
            return stores;
        settings._config._ioThreadCount = 0;
        settings._bTLS                  = SW_FALSE;
        settings._pMetricRegistry       = &_metricRegistry;
        settings._pTransport            = _serverTransport.get();
        settings._listenAddress         = NetAddress::makeLoopback( kPort );
        return _runtime.initialize( std::move( settings ), serverNow );
    }

    const OnlineServerKitAutoRegister<TestLoginServerKit> s_testLoginServerKitAutoRegister{ "testLogin" };
} // namespace sw::test
