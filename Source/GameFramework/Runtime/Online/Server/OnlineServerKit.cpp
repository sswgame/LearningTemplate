#include "pch.h"

#include "GameFramework/Runtime/Online/Server/OnlineServerKit.h"

#include "GameFramework/Runtime/Online/Server/OnlineServerConfig.h"
#include "GameFramework/Runtime/Online/Service/Server/OnlineServiceHost.h"

namespace sw
{
    namespace
    {
        struct OnlineServerKitFactoryList
        {
            /** @brief 등록 목록입니다(함수 정적 — 정적 초기화 순서와 상관없이 처음 쓸 때 선다). */
            static SW_DEFINE_FACTORY_REGISTRATION_LIST( getList, "Online server kit" )
        };
    } // namespace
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

    bool OnlineServerKitRegistry::registerFactory( OnlineServerKitFactory* pFactory )
    {
        if ( pFactory == nullptr || pFactory->_pCreate == nullptr )
            return false;
        return FactoryRegistration::addTo( OnlineServerKitFactoryList::getList(), pFactory );
    }

    void OnlineServerKitRegistry::unregisterFactory( OnlineServerKitFactory* pFactory )
    {
        (void)OnlineServerKitFactoryList::getList().remove( pFactory ); // 올라 있지 않은 것을 빼는 것은 할 일이 없다
    }

    void OnlineServerKitRegistry::collectFactories( vector<OnlineServerKitFactory*>& outListFactory )
    {
        FactoryRegistration::collectAs( OnlineServerKitFactoryList::getList(), outListFactory );
    }

    OnlineServerKitFactory* OnlineServerKitRegistry::findFactory( string_view name )
    {
        vector<OnlineServerKitFactory*> listFactory;
        collectFactories( listFactory );
        for ( OnlineServerKitFactory* pFactory : listFactory )
        {
            if ( string_view( pFactory->_pName ) == name )
                return pFactory;
        }
        return nullptr;
    }
} // namespace sw
