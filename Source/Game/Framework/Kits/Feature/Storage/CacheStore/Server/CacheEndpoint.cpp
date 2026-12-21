#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/CacheEndpoint.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"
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
            /** @brief 엔드포인트 인자 하나(`이름=값`)를 @p outEndpoint 에 읽습니다. 모르는 이름이나 깨진 값은 오류입니다. */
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
                if ( name == "timeout" )
                {
                    int64      timeoutMs = 0;
                    const bool bRead     = StringUtil::parseInt64( value, timeoutMs ) && timeoutMs > 0 && Duration::fromKeyUnit( timeoutMs, constant::time::kNanosecondsPerMillisecond, outEndpoint._timeout );
                    if ( bRead == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: timeout must be a positive integer that fits int64 nanoseconds" } );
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
     * @details "memory" 캐시의 데이터(같은 프로세스의 저장소끼리 나눠 쓴다)와 그 시계를 값으로 든다. 저장소는 이 데이터를
     *          주소로 들므로 키트가 내려가기(자식 범위가 걷히기) 전에 소멸해야 한다(서버 조립이 그렇게 한다 — 저장소 코드도 이 키트에 있다).
     *          `ICacheStoreDriver` 는 상속하지 않는다 — 서브시스템이 가진 어댑터 멤버가 구현하고, 등록이 그 멤버를 공개한다(`getPublishedPart`).
     */
    class CacheStoreSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "RespCacheStoreDriver" );

        CacheStoreSubsystem()
            : _memoryClock{}
            , _memoryDatabase{ _memoryClock }
            , _driver{ _memoryDatabase }
        {
        }

        // Subsystem — 세울 것이 없다.

        /** @brief 공개할 캐시 드라이버입니다(`ModuleSubsystemRegistration` 이 `ICacheStoreDriver` 로 공개한다). 이 서브시스템과 수명이 같습니다. */
        ICacheStoreDriver& getPublishedPart() { return _driver; }

    private:
        /** @brief 캐시 드라이버 능력입니다. "memory" 캐시의 데이터를 참조로 듭니다(수명은 서브시스템과 같다). */
        class Driver final : public ICacheStoreDriver
        {
        public:
            explicit Driver( MemoryCacheDatabase& memoryDatabase )
                : _memoryDatabase{ memoryDatabase }
            {
            }

            /** @param secret AUTH 비밀(`ServerSecret::read` 로 읽은 것)입니다. 쓰고 나면 호출한 쪽이 비웁니다. */
            expected<unique_ptr<ICacheStore>> createCacheStore( string_view driverName, string_view endpoint, string_view secret, Duration linkDelay ) override;

        private:
            MemoryCacheDatabase& _memoryDatabase;
        };

        SystemMonotonicClock _memoryClock;    ///< "memory" 캐시의 시계 — 데이터보다 먼저 만들어지고 나중에 사라진다(선언 순서)
        MemoryCacheDatabase  _memoryDatabase; ///< "memory" 캐시의 데이터 — 같은 프로세스의 저장소끼리 나눠 쓴다
        Driver               _driver;         ///< `ICacheStoreDriver` 로 공개되는 부분
    };

    SW_MODULE_SUBSYSTEM( Engine, CacheStoreSubsystem, ICacheStoreDriver );

    expected<unique_ptr<ICacheStore>> CacheStoreSubsystem::Driver::createCacheStore( string_view driverName, string_view endpoint, string_view secret, Duration linkDelay )
    {
        const bool bDelayLink = linkDelay > Duration::zero();
        if ( bDelayLink && build::kShipping )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_linkDelay is a development setting; shipping builds need 0", driverName } );
        if ( driverName == OnlineServerStoreDesc::kMemoryDriverName )
            return unique_ptr<ICacheStore>( make_unique<MemoryCacheStore>( &_memoryDatabase ) );
        if ( driverName != CacheEndpoint::kRESPDriverName )
            return unexpected( Error{ ErrorKind::Unsupported, "the cache driver is not in this build (memory, resp)", driverName } );
        CacheEndpoint  parsed;
        expected<void> endpointRead = CacheEndpoint::parseEndpoint( endpoint, parsed );
        if ( endpointRead.has_value() == false )
            return unexpected( endpointRead.error() );
        const expected<void> secretChecked = parsed.validateSecret( secret );
        if ( secretChecked.has_value() == false )
            return unexpected( secretChecked.error() );
        unique_ptr<ITLSContext> tlsContext;
        if ( parsed._bTLS == SW_TRUE )
        {
            expected<unique_ptr<ITLSContext>> created = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), parsed._trustFile, parsed._host );
            if ( created.has_value() == false )
                return unexpected( created.error() );
            tlsContext = std::move( *created );
        }
        unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
        if ( transport == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "cache driver resp: this platform has no stream transport" } );
        if ( bDelayLink )
            transport = make_unique<DelayedStreamTransport>( std::move( transport ), linkDelay, SystemMonotonicClock::get() ); // 서버 버스(`CacheServerBus`)도 이 링크를 지난다
        RESPStoreDesc settings;
        settings._endpoint = std::move( parsed );
        settings._password = SecretText( secret ); // 비밀은 통째로 비밀번호다. 쪼개면 `:` 가 든 비밀번호가 사용자 이름으로 갈린다
        StreamTransportDesc transportSettings;
        transportSettings._ioThreadCount       = 1;
        transportSettings._maxConnections      = 4;
        transportSettings._idleTimeout         = Duration::zero(); // 캐시 연결은 조용해도 유지한다. 구독 연결이 그렇다
        unique_ptr<RESPCacheStore> store       = make_unique<RESPCacheStore>( SystemMonotonicClock::get() );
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
        NetHostPortText   parts;
        if ( NetAddress::splitHostPort( address, parts ) == false || parts._host.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint needs host:port" } );
        outEndpoint._host = string( parts._host ); // TLS 서버 이름으로 쓰인다
        if ( PlatformSocketUtil::resolveAddress( address, kDefaultRESPPort, outEndpoint._address ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the cache endpoint is not a host:port that resolves to an IP address", address } );
        const string_view arguments = query == string_view::npos ? string_view{} : endpoint.substr( query + 1 );
        expected<void>    result;
        if ( arguments.empty() == false )
        {
            unordered_set<string> uniqueSetName; // 같은 인자를 두 번 적으면 뒤가 말없이 이긴다 — `tls=1&tls=0` 이 평문으로 읽히는 길을 닫는다
            StringUtil::forEachToken( arguments, "&", {}, [&]( string_view argument )
            {
                string_view key;
                string_view value;
                if ( StringUtil::trySplitKeyValue( argument, key, value ) == false )
                    result = unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: an argument is not key=value", argument } );
                else if ( uniqueSetName.insert( string( key ) ).second == false )
                    result = unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: an argument is given twice", key } );
                else
                    result = CacheStoreFactoryInternal::applyQueryArgument( key, value, outEndpoint );
                return result.has_value();
            } );
        }
        if ( result.has_value() == false )
            return result;
        // 신뢰 파일은 TLS 에서만 쓰인다 — tls=1 없이 적으면 고정했다고 믿은 인증서가 말없이 무시된다
        if ( outEndpoint._trustFile.empty() == false && outEndpoint._bTLS == SW_FALSE )
            return unexpected( Error{ ErrorKind::InvalidArgument, "cache endpoint: ca needs tls=1, the trust file is ignored without TLS" } );
        const TransportProtection protection = outEndpoint._bTLS == SW_TRUE ? TransportProtection::VerifiedTLS : TransportProtection::Plaintext;
        return TransportSecurity::validate( outEndpoint._host, protection, "a cache host off this machine needs tls=1 in the cache endpoint" );
    }

    expected<void> CacheEndpoint::validateSecret( string_view secret ) const
    {
        if ( secret.empty() && TransportSecurity::isLocalHost( _host ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a cache host off this machine needs an AUTH password (the cache secret is empty)", _host } );
        return {};
    }
} // namespace sw
