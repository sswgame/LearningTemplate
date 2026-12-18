#include "pch.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( OnlineServerKitFactory::getEntries, const OnlineServerKitFactory, "Online server kit", RegistrationOrder::ByOrderThenName, true )
} // namespace sw

namespace sw
{
    expected<void> IOnlineServerKit::registerServerService( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, IOnlineServerService* pService )
    {
        if ( context._pHost->registerServerService( pService ) )
            return {};
        return unexpected( Error{ ErrorKind::AlreadyExists, "the method range of the kit is already taken", entry._name } );
    }

    expected<void> IOnlineServerKit::exposeImplementation( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, uint64 typeHash,
                                                           span<const utf8* const> listProviderKit, void* pObject )
    {
        const utf8* pProviderKit = nullptr;
        for ( const utf8* pListed : listProviderKit )
        {
            if ( string_view( pListed ) == entry._name )
                pProviderKit = pListed;
        }
        // 제공 키트 목록이 받는 쪽의 의존 순서를 정한다 — 목록 밖 키트가 걸면 받는 쪽보다 늦게 서서 빠질 수 있다.
        if ( pProviderKit == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the kit exposes an implementation of an interface whose provider kit list does not name it", entry._name } );
        for ( const OnlineServerKitContext::Implementation& implementation : context._listImplementation )
        {
            if ( implementation._typeHash == typeHash && implementation._pProviderKit == pProviderKit )
                return unexpected( Error{ ErrorKind::AlreadyExists, "the kit already exposes an implementation of the interface", entry._name } );
        }
        context._listImplementation.push_back( OnlineServerKitContext::Implementation{ typeHash, pObject, pProviderKit } );
        return {};
    }

    expected<void> IOnlineServerKit::addTTLRule( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, ServiceTTLRule rule, const ServiceTTLConfig& config )
    {
        config.applySweepLimits( rule );
        if ( rule._table.empty() || rule.isSchedulable() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the TTL rule needs a table, a positive expire-after (days in the kit config), a time reader or a TTL index, and sweep limits", entry._name } );
        for ( const ServiceTTLRule& other : context._listTTLRule )
        {
            if ( other._table == rule._table && other._keyPrefix == rule._keyPrefix )
            {
                Error error{ ErrorKind::AlreadyExists, "the TTL rule of the table is already registered", entry._name };
                error.appendDetail( " (" ).appendDetail( rule._table.view() ).appendDetail( ")" );
                return unexpected( error );
            }
        }
        context._listTTLRule.push_back( std::move( rule ) );
        return {};
    }

    expected<void> IOnlineServerKit::addSharedTTLRule( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, ServiceTTLRule rule, const ServiceTTLConfig& config )
    {
        if ( config._expireAfterDays == 0 )
            return {};
        for ( const ServiceTTLRule& other : context._listTTLRule )
        {
            const bool bSameRule = other._table == rule._table && other._keyPrefix == rule._keyPrefix && other._expireAfter == rule._expireAfter;
            if ( bSameRule )
                return {};
        }
        return addTTLRule( context, entry, std::move( rule ), config );
    }
} // namespace sw
