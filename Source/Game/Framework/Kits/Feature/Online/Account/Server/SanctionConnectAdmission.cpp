#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/SanctionConnectAdmission.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    SanctionConnectAdmission::SanctionConnectAdmission()
        : _mutex{}
        , _mapAccountToBlockedUntil{}
        , _mapAccountToReadCount{}
        , _store{}
        , _serverScope{}
        , _busListener{ *this }
        , _subscription{}
        , _pPeers{ nullptr }
        , _readCount{ 0 }
        , _now{}
    {
    }

    SanctionConnectAdmission::~SanctionConnectAdmission() = default;

    void SanctionConnectAdmission::start( OnlineServiceHost& host, ServiceStore& store, INetPeers& peers, uint64 serverID, UnixMilliseconds now )
    {
        _store.linkStore( &store );
        _pPeers       = &peers;
        _serverScope  = ServiceKey<kServiceServerScopeFormat>{ serverID }.str();
        _now          = now;
        _subscription = host.subscribeServerBus( ServiceSanctionStore::kChangedTopic.getName(), &_busListener );
    }

    void SanctionConnectAdmission::stop()
    {
        _subscription.reset();
        _store.flushUntilIdle(); // 완료가 이 객체를 부르므로 모두 거둔 뒤에 놓는다
        _store.linkStore( nullptr );
        // 상대는 비우지 않는다 — 시한 안에 못 거둔 읽기가 저장소를 내릴 때 끝나며 쓸 수 있다
    }

    void SanctionConnectAdmission::update( UnixMilliseconds now )
    {
        _now = now;
        scoped_lock<mutex> lock{ _mutex };
        ContainerUtil::removeIf( _mapAccountToBlockedUntil, [now]( const auto& entry )
        { return now >= entry.second; } );
    }

    NetAuthenticationResult SanctionConnectAdmission::evaluateAdmission( AccountID accountID ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return ContainerUtil::contains( _mapAccountToBlockedUntil, accountID ) ? NetAuthenticationResult::Rejected : NetAuthenticationResult::Accepted; // 끝난 제재는 `update` 가 지운다
    }

    SanctionConnectAdmission::BusListener::BusListener( SanctionConnectAdmission& admission )
        : _admission{ admission }
    {
    }

    void SanctionConnectAdmission::BusListener::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        ServiceSanctionChanged changed;
        // 자기 서버가 낸 것도 받는다 — 로비와 게임을 한 프로세스에서 도는 서버의 GM 쓰기다
        if ( ServiceSanctionStore::kChangedTopic.read( bus, message, changed ) == ServerBusReadResult::Read )
            _admission.readSanction( changed._accountID );
    }

    void SanctionConnectAdmission::readSanction( AccountID accountID )
    {
        // shortcut: 버스는 최대 한 번 배달하고 못 읽은 제재는 다시 읽지 않아 그 게임 연결이 남는다(GM 이 다시 걸면 끊긴다). 배달이나 읽기를 놓친 일이 보이면 접속한 계정의 제재를 주기로 다시 읽는다
        const uint64 readCount            = ++_readCount;
        _mapAccountToReadCount[accountID] = readCount;
        _store.submit( [accountID]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<ServiceSanctionState> read;
            read._result = ServiceSanctionStore::readState( connection, accountID, read._value );
            return read;
        }, [this, accountID, readCount]( const ServiceStoreRead<ServiceSanctionState>& read, ServiceStoreCompletion completion )
        {
            const auto readIt = _mapAccountToReadCount.find( accountID );
            if ( readIt == _mapAccountToReadCount.end() || readIt->second != readCount )
                return; // 뒤에 시작한 읽기가 더 새 값을 본다
            _mapAccountToReadCount.erase( readIt );
            if ( read.isOk() )
                applyBlock( accountID, ServiceSanctionStore::getLoginBlockedUntil( read._value, _now, _serverScope ) );
            else if ( completion.isCancelled() == false )
                SW_LOG_WARNING_ID( "SanctionConnectAdmission.ReadFailed", "바뀐 제재를 읽지 못해 게임 접속을 그대로 두었다(저장소 결과 %#)", static_cast<int32>( read._result ) );
        } );
    }

    void SanctionConnectAdmission::applyBlock( AccountID accountID, UnixMilliseconds blockedUntil )
    {
        const bool bBlocked = blockedUntil > _now;
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( bBlocked )
                _mapAccountToBlockedUntil[accountID] = blockedUntil;
            else
                _mapAccountToBlockedUntil.erase( accountID );
        }
        if ( bBlocked )
            disconnectAccount( accountID ); // 목록에 넣은 뒤라 끊는 사이에 티켓으로 다시 들어오지 못한다
    }

    void SanctionConnectAdmission::disconnectAccount( AccountID accountID )
    {
        vector<int32> listConnection;
        _pPeers->collectConnected( listConnection );
        for ( const int32 connectionID : listConnection )
        {
            if ( _pPeers->getConnectionPrincipal( connectionID ) == accountID )
                _pPeers->disconnect( connectionID, NetLinger::none() );
        }
    }
} // namespace sw
