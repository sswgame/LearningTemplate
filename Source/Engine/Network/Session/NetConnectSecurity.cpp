#include "pch.h"

#include "Engine/Network/Session/NetConnectSecurity.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Log/ScopedDeferredLog.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    NetConnectSecurity::NetConnectSecurity()
        : _mutex{}
        , _pProvider{ nullptr }
        , _pAuthenticator{ nullptr }
        , _providerRetiring{}
        , _refusedWhileUnbound{ 0 }
    {
    }

    void NetConnectSecurity::setProvider( INetSecurityProvider* pProvider )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _pProvider = pProvider;
        }
        _providerRetiring.reset();
        if ( pProvider != nullptr )
        {
            _providerRetiring = pProvider->subscribeRetiring( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
            { setProvider( nullptr ); } ) );
        }
    }

    INetSecurityProvider* NetConnectSecurity::findProvider() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _pProvider;
    }

    bool NetConnectSecurity::registerAuthenticator( INetConnectAuthenticator* pAuthenticator )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( pAuthenticator == nullptr || pAuthenticator == this )
            return false;
        if ( _pAuthenticator != nullptr && _pAuthenticator != pAuthenticator )
        {
            SW_LOG_ERROR_ID( "NetConnectSecurity.GameConnectAuthenticatorAlready", "A game connect authenticator is already bound - only one assembly may check game tickets" );
            return false;
        }
        _pAuthenticator = pAuthenticator;
        return true;
    }

    void NetConnectSecurity::unregisterAuthenticator( INetConnectAuthenticator* pAuthenticator )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _pAuthenticator == pAuthenticator )
            _pAuthenticator = nullptr;
    }

    bool NetConnectSecurity::isAuthenticatorBound() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _pAuthenticator != nullptr;
    }

    NetAuthenticationResult NetConnectSecurity::authenticate( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipalID )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _pAuthenticator == nullptr )
        {
            // 서비스가 서기 전이다 — 받지 않는다. 처음과 2 의 거듭제곱 번째만 알린다(공격 패킷으로 로그를 채우지 않게).
            const uint64 count = _refusedWhileUnbound.fetch_add( 1, std::memory_order_relaxed ) + 1;
            if ( ( count & ( count - 1 ) ) == 0 )
                SW_LOG_WARNING_ID( "NetConnectSecurity.GameConnectRefusedNo", "Game connect refused - no authenticator is bound yet (%# so far)", count );
            return NetAuthenticationResult::Rejected;
        }
        return _pAuthenticator->authenticate( pToken, tokenSize, outSecret, outPrincipalID );
    }
} // namespace sw
