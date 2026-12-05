#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/CacheEndpoint.h"

#include "Core/Base/BuildConfig.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/Driver/RESP/RESPCacheStore.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStoreDriver.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/DelayedStreamTransport.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Network/TransportSecurity.h"

namespace sw
{
    namespace
    {
        struct CacheStoreFactoryInternal
        {
            /** @brief RESP 저장소에 주는 운영 시계입니다. 상태가 없어 저장소들이 나눠 쓴다. */
            static const SystemMonotonicClock& getRESPClock()
            {
                static const SystemMonotonicClock s_clock{};
                return s_clock;
            }

            /** @brief `host[:port]` 의 호스트입니다(`NetAddress::parse` 와 같은 꼴). `[IPv6]` 는 대괄호를 벗기고, 쌍점이 둘 이상인 글은 포트 없는 IPv6 다 — TLS 서버 이름으로 쓰인다. */
            static string_view extractHost( string_view address )
            {
                if ( address.empty() == false && address.front() == '[' )
                {
                    const size_t close = address.find( ']' );
                    return close == string_view::npos ? string_view{} : address.substr( 1, close - 1 );
                }
                const size_t colon = address.find( ':' );
                return colon != address.rfind( ':' ) ? address : address.substr( 0, colon );
            }

            [[nodiscard]] static expected<void> applyQueryArgument( string_view name, string_view value, CacheEndpoint& outEndpoint )
            {
                if ( name == "prefix" )
                {
                    outEndpoint._keyPrefix = string( value );
                    return {};
                }
                if ( name == "user" )
                {
                    outEndpoint._userName = string( value );
                    return {};
                }
                if ( name == "ca" )
                {
                    outEndpoint._trustFile = string( value );
                    return {};
                }
                if ( name == "tls" )
                {
                    bool bOn = false;
                    if ( StringUtil::tryParseBool( value, bOn ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: tls must be a boolean (0, 1, true or false)" } );
                    outEndpoint._bTLS = bOn ? SW_TRUE : SW_FALSE;
                    return {};
                }
                if ( name == "timeoutMs" )
                {
                    int64      timeoutMs = 0;
                    const bool bRead     = StringUtil::parseInt64( value, timeoutMs ) && timeoutMs > 0 && Duration::parseKeyUnit( name, timeoutMs, outEndpoint._timeout );
                    if ( bRead == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: timeoutMs must be a positive integer that fits int64 nanoseconds" } );
                    return {};
                }
                return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: unknown argument", name } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    /**
     * @class CacheStoreSubsystem
     * @brief 캐시 키트의 캐시 드라이버입니다 — 이 키트의 모듈 서브시스템(`SW_MODULE_SUBSYSTEM( Engine, … )`)이고 `ICacheStoreDriver` 로 공개된다.
     * @details "memory" 캐시의 데이터(같은 프로세스의 저장소끼리 나눠 쓴다)와 그 시계를 값으로 든다 — 예전에는 소유자 없는 엔진 수명 값(`ScopeOwned`)이었다. 저장소는 이 데이터를
     *          주소로 들므로 키트가 내려가기(자식 범위가 걷히기) 전에 소멸해야 한다(서버 조립이 그렇게 한다 — 저장소 코드도 이 키트에 있다).
     *          `ICacheStoreDriver` 는 상속하지 않는다 — 서브시스템이 가진 어댑터 멤버가 구현하고, 등록이 그 멤버를 공개한다(`getPublishedPart`).
     */
    class CacheStoreSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "RespCacheStoreDriver";

        CacheStoreSubsystem()
            : _memoryClock{}
            , _memoryDatabase{ _memoryClock }
            , _driver{ *this }
        {
        }

        // Subsystem — 세울 것이 없다.
        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 저장소를 만들고 초기화합니다. 실패하면 그 이유입니다(대상에 비밀을 담지 않는다).
         * @param secret AUTH 비밀(`ServerSecret::read` 로 읽은 것)입니다. 쓰고 나면 호출한 쪽이 비웁니다.
         */
        expected<unique_ptr<ICacheStore>> createCacheStore( string_view driverName, string_view endpoint, string_view secret, Duration linkDelay );

        /** @brief 공개할 캐시 드라이버입니다(`ModuleSubsystemRegistration` 이 `ICacheStoreDriver` 로 공개한다). 이 서브시스템과 수명이 같습니다. */
        ICacheStoreDriver& getPublishedPart() { return _driver; }

    private:
        /** @brief 캐시 드라이버 능력입니다. 서브시스템의 같은 이름 함수로 넘깁니다(수명은 서브시스템과 같다). */
        class Driver final : public ICacheStoreDriver
        {
        public:
            explicit Driver( CacheStoreSubsystem& owner )
                : _owner{ owner }
            {
            }

            expected<unique_ptr<ICacheStore>> createCacheStore( string_view driverName, string_view endpoint, string_view secret, Duration linkDelay ) override
            {
                return _owner.createCacheStore( driverName, endpoint, secret, linkDelay );
            }

        private:
            CacheStoreSubsystem& _owner;
        };

        SystemMonotonicClock _memoryClock;    ///< "memory" 캐시의 시계 — 데이터보다 먼저 만들어지고 나중에 사라진다(선언 순서)
        MemoryCacheDatabase  _memoryDatabase; ///< "memory" 캐시의 데이터 — 같은 프로세스의 저장소끼리 나눠 쓴다
        Driver               _driver;         ///< `ICacheStoreDriver` 로 공개되는 부분
    };

    SW_MODULE_SUBSYSTEM( Engine, Process, CacheStoreSubsystem, ICacheStoreDriver );

    expected<unique_ptr<ICacheStore>> CacheStoreSubsystem::createCacheStore( string_view driverName, string_view endpoint, string_view secret, Duration linkDelay )
    {
        const bool bDelayLink = linkDelay > Duration::zero();
        if ( bDelayLink && build::kShipping )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_linkDelayMs is a development setting; shipping builds need 0", driverName } );
        if ( driverName == OnlineServerStoreDesc::kMemoryDriverName )
            return unique_ptr<ICacheStore>( make_unique<MemoryCacheStore>( &_memoryDatabase ) );
        if ( driverName != CacheEndpoint::kRESPDriverName )
            return unexpected( Error{ ErrorKind::Unsupported, "the cache driver is not in this build (memory, resp)", driverName } );
        CacheEndpoint  parsed;
        expected<void> endpointRead = CacheEndpoint::parseEndpoint( endpoint, parsed );
        if ( endpointRead.has_value() == false )
            return unexpected( endpointRead.error() );
        unique_ptr<ITLSContext> tlsContext;
        if ( parsed._bTLS == SW_TRUE )
        {
            expected<unique_ptr<ITLSContext>> created = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), parsed._trustFile, parsed._host );
            if ( created.has_value() == false )
                return unexpected( created.error() );
            tlsContext = std::move( *created );
        }
        RESPStoreDesc settings;
        settings._address                      = parsed._address;
        settings._keyPrefix                    = parsed._keyPrefix;
        settings._timeout                      = parsed._timeout;
        unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
        if ( transport == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "cache driver resp: this platform has no stream transport" } );
        if ( bDelayLink )
            transport = make_unique<DelayedStreamTransport>( std::move( transport ), linkDelay, CacheStoreFactoryInternal::getRESPClock() ); // 서버 버스(`CacheServerBus`)도 이 링크를 지난다
        settings._userName = parsed._userName;
        settings._password = SecretText( secret ); // 비밀은 통째로 비밀번호다. 쪼개면 `:` 가 든 비밀번호가 사용자 이름으로 갈린다
        StreamTransportDesc transportSettings;
        transportSettings._ioThreadCount       = 1;
        transportSettings._maxConnections      = 4;
        transportSettings._idleTimeoutSeconds  = Duration::zero(); // 캐시 연결은 조용해도 유지한다. 구독 연결이 그렇다
        unique_ptr<RESPCacheStore> store       = make_unique<RESPCacheStore>( CacheStoreFactoryInternal::getRESPClock() );
        const expected<void>       initialized = store->initialize( std::move( transport ), transportSettings, settings, std::move( tlsContext ) );
        settings._password.secureZero(); // 다시 이을 때 쓰는 사본은 저장소가 지닌다
        if ( initialized.has_value() == false )
            return unexpected( initialized.error() );
        return unique_ptr<ICacheStore>( std::move( store ) );
    }

    expected<void> CacheEndpoint::parseEndpoint( string_view endpoint, CacheEndpoint& outEndpoint )
    {
        outEndpoint               = CacheEndpoint{};
        const size_t      query   = endpoint.find( '?' );
        const string_view address = endpoint.substr( 0, query );
        outEndpoint._host         = string( CacheStoreFactoryInternal::extractHost( address ) );
        if ( outEndpoint._host.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint needs host:port" } );
        if ( PlatformSocketUtil::resolveAddress( address, kDefaultRESPPort, outEndpoint._address ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the cache endpoint is not a host:port that resolves to an IP address", address } );
        string_view rest = query == string_view::npos ? string_view{} : endpoint.substr( query + 1 );
        while ( rest.empty() == false )
        {
            const size_t      ampersand = rest.find( '&' );
            const string_view argument  = rest.substr( 0, ampersand );
            rest                        = ampersand == string_view::npos ? string_view{} : rest.substr( ampersand + 1 );
            string_view key;
            string_view value;
            if ( StringUtil::trySplitKeyValue( argument, key, value ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: an argument is not key=value", argument } );
            expected<void> result = CacheStoreFactoryInternal::applyQueryArgument( key, value, outEndpoint );
            if ( result.has_value() == false )
                return result;
        }
        const TransportProtection protection = outEndpoint._bTLS == SW_TRUE ? TransportProtection::VerifiedTLS : TransportProtection::Plaintext;
        return TransportSecurity::validate( outEndpoint._host, protection, "a cache host off this machine needs tls=1 in the cache endpoint" );
    }
} // namespace sw
