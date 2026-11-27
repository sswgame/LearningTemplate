#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderManager.h"

#include "GameFramework/Kits/Feature/Online/Account/Server/Platform/Provider/Apple/AppleLoginProvider.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "GameFramework/Runtime/Online/Security/NetSecurity.h"

namespace sw
{
    PlatformLoginProviderManager::PlatformLoginProviderManager()
        : _listEntry{}
    {
    }

    PlatformLoginProviderManager::~PlatformLoginProviderManager()
    {
        shutdown();
    }

    expected<void> PlatformLoginProviderManager::initialize( const vector<PlatformLoginProviderConfig>& listSettings, string_view trustFile, const IClock& clock )
    {
        shutdown();
        for ( const PlatformLoginProviderConfig& settings : listSettings )
        {
            Entry& entry      = _listEntry.emplace_back();
            entry._httpClient = make_unique<OwnedHTTPClient>( clock );
            if ( entry._httpClient->initialize() == false )
            {
                shutdown();
                return unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP client of the platform login provider", settings._name } );
            }
            const expected<void> tlsReady = entry._httpClient->registerConfiguredHost( settings._jwksURL, trustFile, "platformTrustFile" ).and_then( [&]
            {
                return entry._httpClient->registerConfiguredHost( settings._profileURL, trustFile, "platformTrustFile" );
            } );
            if ( tlsReady.has_value() == false )
            {
                const Error error = OnlineProviderFile::makeProviderError( tlsReady.error(), settings._name );
                shutdown();
                return unexpected( error );
            }
            if ( settings._kind == PlatformLoginProviderKind::AppleSignIn )
            {
                // 교환 · 철회는 JWKS 와 다른 클라이언트로 한다(클라이언트의 응답은 소유한 쪽이 모두 회수한다).
                entry._secondHTTPClient        = make_unique<OwnedHTTPClient>( clock );
                const string         tokenURL  = settings._tokenURL.empty() ? string( AppleLoginProvider::kDefaultTokenURL ) : settings._tokenURL;
                const string         revokeURL = settings._revokeURL.empty() ? string( AppleLoginProvider::kDefaultRevokeURL ) : settings._revokeURL;
                const expected<void> secondReady =
                    entry._secondHTTPClient->initialize()
                        ? entry._secondHTTPClient->registerConfiguredHost( tokenURL, trustFile, "platformTrustFile" ).and_then( [&]
                {
                    return entry._secondHTTPClient->registerConfiguredHost( revokeURL, trustFile, "platformTrustFile" );
                } )
                        : expected<void>{ unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP client" } ) };
                if ( secondReady.has_value() == false )
                {
                    const Error error = OnlineProviderFile::makeProviderError( secondReady.error(), settings._name );
                    shutdown();
                    return unexpected( error );
                }
                entry._provider = AppleLoginProvider::create( settings, &game::getSubsystem<INetSecurityProvider>(), &entry._httpClient->get(), &entry._secondHTTPClient->get() );
            }
            else
                entry._provider = PlatformLoginProviderConfig::create( settings, &game::getSubsystem<INetSecurityProvider>(), &entry._httpClient->get() );
            if ( entry._provider == nullptr )
            {
                shutdown();
                return unexpected( Error{ ErrorKind::InvalidArgument, "the platform login provider has invalid settings", settings._name } );
            }
        }
        return {};
    }

    void PlatformLoginProviderManager::shutdown()
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._httpClient != nullptr )
                entry._httpClient->shutdown(); // 날아가던 요청을 끝내고 TLS 컨텍스트를 놓는다
            if ( entry._secondHTTPClient != nullptr )
                entry._secondHTTPClient->shutdown();
        }
        _listEntry.clear();
    }
} // namespace sw
