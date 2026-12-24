#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IPartyQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        struct ChannelServiceInternal
        {
            /** @brief 저장소 스레드의 입장 금지 읽기 결과입니다. 하나라도 못 읽으면 모두 거절합니다. */
            struct EntryBans
            {
                vector<AccountID> _listBanned{};
                uint8             _bFailed{ SW_FALSE };
            };

            /** @brief 저장소 스레드의 운영자 조치 결과입니다. */
            struct Moderation
            {
                ChannelResult _result{ ChannelResult::NotAllowed };
                uint8         _bFailed{ SW_FALSE };
            };

            static EntryBans readBans( IServiceStoreConnection& connection, const vector<AccountID>& listAccount, const vector<uint32>& listNumber, uint64 serverID,
                                       UnixMilliseconds now )
            {
                const ServiceKey<ServiceServerScopeShape> serverScope{ serverID };
                EntryBans                                 bans;
                for ( size_t index = 0; index < listAccount.size(); ++index )
                {
                    ServiceSanctionState state;
                    if ( ServiceSanction::readState( connection, listAccount[index], state ) != ServiceStoreResult::Ok )
                    {
                        bans._bFailed = SW_TRUE;
                        return bans;
                    }
                    const ServiceKey<ServiceChannelScopeShape> scope{ static_cast<uint64>( listNumber[index] ) };
                    const UnixMilliseconds                     until = ServiceSanction::getScopedUntil( state, ServiceScopedSanctionKind::EntryBan, scope.view(), serverScope.view(), now );
                    if ( until > now )
                        bans._listBanned.push_back( listAccount[index] );
                }
                return bans;
            }

            /** @brief 운영자 권한을 같은 저장 일 안에서 다시 보고(읽은 버전이 커밋 조건), 제재와 감사 줄을 함께 씁니다. */
            static optional<ServiceStoreResult> moderate( ServiceCommitAttempt& attempt, const IStaffDirectory* pStaff, AccountID instigatorID, const ChannelModerateRequest& request,
                                                          UnixMilliseconds now, ChannelResult& outResult )
            {
                outResult = ChannelResult::NotAllowed;
                ServiceChannelOperatorRecord instigator;
                ServiceChannelOperatorRecord target;
                uint64                       instigatorVersion = 0;
                uint64                       targetVersion     = 0;
                if ( ServiceSanction::readOperator( attempt, instigatorID, instigator, instigatorVersion ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                if ( ServiceSanction::readOperator( attempt, request._targetID, target, targetVersion ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                bool bStaff = false;
                if ( pStaff != nullptr && pStaff->readIsStaff( attempt, request._targetID, bStaff ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;

                ServiceAuditEntry audit;
                audit._instigator = ServiceAuditLog::makeAccountInstigator( instigatorID );
                audit._action     = request._action == ChannelModerateAction::Kick ? "channel.kick" : "channel.mute";
                audit._subject    = ServiceKey<ServiceChannelScopeShape>{ static_cast<uint64>( request._number ) }.str();
                audit._memo       = request._memo;
                audit._time       = now;
                StringBuilder<constant::buffer::kMax128> after;
                after.appendFormat( "target=%# seconds=%#", request._targetID, request._lengthSeconds );
                audit._after = after.toString();

                const bool bOperator  = VectorUtil::contains( instigator._listChannel, request._number );
                const bool bProtected = VectorUtil::contains( target._listChannel, request._number ) || bStaff;
                if ( bOperator == false || bProtected )
                {
                    ServiceAuditLog::commitRejection( attempt, audit );
                    return ServiceStoreResult::Ok;
                }
                ServiceTransaction transaction;
                if ( request._action == ChannelModerateAction::Mute )
                {
                    ServiceSanctionState state;
                    if ( ServiceSanction::readState( attempt, request._targetID, state ) != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    const string_view      scope = audit._subject;
                    const UnixMilliseconds until = now + Duration::fromSeconds( request._lengthSeconds );
                    // 더 긴 제재(GM 이 건 것)는 운영자가 줄이지 못한다
                    if ( ServiceSanction::getScopedUntil( state, ServiceScopedSanctionKind::ChatMute, scope, {}, now ) > until )
                    {
                        ServiceAuditLog::commitRejection( attempt, audit );
                        return ServiceStoreResult::Ok;
                    }
                    if ( ServiceSanction::setScoped( state, ServiceScopedSanctionKind::ChatMute, scope, until, now ) == false )
                        return ServiceStoreResult::Unavailable;
                    ServiceSanction::stageWrite( transaction, request._targetID, state );
                }
                const NetIdempotencyKey unique = NetIdempotencyKey::create();
                ServiceAuditLog::stageEntry( transaction, audit, unique.getHigh(), unique.getLow() );
                const ServiceStoreResult committed = attempt.commit( transaction );
                if ( committed == ServiceStoreResult::Conflict )
                    return nullopt;
                outResult = ChannelResult::Ok;
                return committed;
            }

            static ChannelReply makeReply( ChannelResult result, uint32 number, int32 queuePosition = 0 )
            {
                return ChannelReply{ number, queuePosition, result };
            }
        };
    } // namespace

    ServerDirectoryService::ServerDirectoryService()
        : _channels{}
        , _channelDependencies{}
        , _mapTagToEnter{}
        , _listMoveScratch{}
        , _nextTag{ 1 }
        , _now{}
        , _nextRecheck{}
        , _pService{ nullptr }
    {
    }

    void ServerDirectoryService::initialize( ServerDirectoryLogic* pService, MetricRegistry& metricRegistry )
    {
        _pService = pService;
        initializeCalls( metricRegistry, OnlineServerKitName::kFolder, pService != nullptr );
    }

    expected<void> ServerDirectoryService::initializeChannels( const ChannelPolicy& policy, const ChannelDependencies& dependencies )
    {
        if ( policy._listChannel.empty() == false && dependencies._pStore == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "game channels need a store for sanctions, operators and audit" } );
        _channelDependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        return _channels.initialize( policy );
    }

    void ServerDirectoryService::shutdown()
    {
        _store.flushUntilIdle(); // 맡긴 읽기의 완료가 `this` 를 부르기 전에 거둔다
        _store.linkStore( nullptr );
        _mapTagToEnter.clear();
        detachHost();
        _calls.clear();
        _pService = nullptr;
        setReady( false );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::GetStatus> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        (void)respond( call, _pService->makeStatus( context._now ) );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::AssignServer> call, const OnlineCallContext& context, const ServerAssignmentRequest& request )
    {
        ServerAssignment assignment;
        (void)finish( call, _pService->assignServer( context._accountID, request, context._now, assignment ), assignment );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::ListServers> call, const OnlineCallContext& context, const ServerListRequest& request )
    {
        ServerListReply listReply;
        (void)finish( call, _pService->listServers( request._kind, context._now, listReply._listEntry ), listReply );
    }

    void ServerDirectoryService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        (void)attachHostOnce( host, { ServerDirectoryBus::kChangedTopic.getName() } );
        if ( _pService == nullptr )
            return;
        _pService->update( now );
        updateChannels( now );
        if ( _pService->takeStatusChange() == false )
            return;
        BitWriter body;
        if ( ServerDirectoryProtocol::MessageTypes::write( body, _pService->makeStatus( now ) ) )
            (void)host.sendPushToAll( ServerDirectoryMethod::Status::kKind, body );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::ListChannels> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        ChannelListReply reply;
        _channels.makeEntries( context._now, reply._listChannel );
        reply._currentNumber = _channels.getChannelOf( context._accountID );
        (void)respond( call, reply );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::EnterChannel> call, const OnlineCallContext& context, const ChannelRequest& request )
    {
        _now = context._now;
        if ( _channels.findDef( request._number ) == nullptr )
        {
            (void)respond( call, ChannelServiceInternal::makeReply( ChannelResult::UnknownChannel, _channels.getChannelOf( context._accountID ) ) );
            return;
        }
        const PendingEnter pending{ call, context._accountID, request._number };
        if ( _channelDependencies._pParty == nullptr )
        {
            submitEnter( pending, { context._accountID } );
            return;
        }
        const uint64 tag    = _nextTag++;
        _mapTagToEnter[tag] = pending;
        _channelDependencies._pParty->requestParty( context._accountID, tag, SW_DELEGATE_METHOD( PartyQueryDelegate, &ServerDirectoryService::onPartyFound, this ) );
    }

    void ServerDirectoryService::onPartyFound( uint64 tag, const PartyQueryAnswer& answer )
    {
        const auto pendingIt = _mapTagToEnter.find( tag );
        if ( pendingIt == _mapTagToEnter.end() )
            return;
        const PendingEnter pending = pendingIt->second;
        _mapTagToEnter.erase( pendingIt );
        if ( answer._bFailed == SW_TRUE )
        {
            (void)fail( pending._call, OnlineError::kUnavailable );
            return;
        }
        // 파티장이 옮기면 이 서버에 접속한 파티원이 함께 간다. 파티원 혼자 옮기면 혼자다
        vector<AccountID>        listMember{ pending._accountID };
        OnlineServiceHost* const pHost = getAttachedHost();
        if ( answer._leaderID == pending._accountID && pHost != nullptr )
        {
            for ( const AccountID memberID : answer._listMemberID )
            {
                StreamConnectionHandle connection;
                if ( memberID != pending._accountID && pHost->findConnection( memberID, connection ) )
                    listMember.push_back( memberID );
            }
        }
        submitEnter( pending, std::move( listMember ) );
    }

    void ServerDirectoryService::submitEnter( const PendingEnter& pending, vector<AccountID> listMember )
    {
        const vector<uint32>   listNumber( listMember.size(), pending._number );
        const uint64           serverID = _channelDependencies._serverID;
        const UnixMilliseconds now      = _now;
        _store.submit( [listMember, listNumber, serverID, now]( IServiceStoreConnection& connection )
        { return ChannelServiceInternal::readBans( connection, listMember, listNumber, serverID, now ); },
                       [this, pending, listMember]( ChannelServiceInternal::EntryBans bans )
        {
            const ChannelDef* const pDef = _channels.findDef( pending._number );
            if ( bans._bFailed == SW_TRUE || pDef == nullptr )
            {
                (void)fail( pending._call, OnlineError::kUnavailable );
                return;
            }
            const AccountID accountID = pending._accountID;
            ChannelResult   result    = ChannelResult::Ok;
            if ( VectorUtil::contains( bans._listBanned, accountID ) || _channels.isKicked( accountID, pending._number, _now ) )
                result = ChannelResult::Banned;
            else if ( isQualified( accountID, *pDef ) == false )
                result = ChannelResult::ConditionNotMet;
            int32 queuePosition = 0;
            if ( result == ChannelResult::Ok )
            {
                vector<AccountID> listEntering{ accountID };
                for ( const AccountID memberID : listMember )
                {
                    const bool bRefused   = VectorUtil::contains( bans._listBanned, memberID ) || _channels.isKicked( memberID, pending._number, _now );
                    const bool bCandidate = memberID != accountID && bRefused == false;
                    if ( bCandidate && isQualified( memberID, *pDef ) )
                        listEntering.push_back( memberID );
                }
                result = _channels.enter( listEntering, pending._number, _now, queuePosition );
            }
            const uint32 number = result == ChannelResult::Queued ? pending._number : _channels.getChannelOf( accountID );
            (void)respond( pending._call, ChannelServiceInternal::makeReply( result, number, queuePosition ) );
            applyMoves();
        } );
    }

    bool ServerDirectoryService::isQualified( AccountID accountID, const ChannelDef& def ) const
    {
        if ( def._requiredStat.empty() )
            return true;
        int64 value = 0;
        // 못 읽었거나 통계가 없으면 거절한다(클라이언트가 준 값은 받지 않는다)
        const IAccountStatSource* const pStats = _channelDependencies._pStats;
        return pStats != nullptr && pStats->findStat( accountID, def._requiredStat, value ) == AccountStatLookup::Found && value >= def._requiredStatValue;
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::LeaveChannel> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _channels.leave( context._accountID );
        (void)respond( call, ChannelServiceInternal::makeReply( ChannelResult::Ok, 0 ) );
        applyMoves();
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::ModerateChannel> call, const OnlineCallContext& context, const ChannelModerateRequest& request )
    {
        const AccountID instigatorID = context._accountID;
        const bool      bInside      = _channels.getChannelOf( instigatorID ) == request._number && _channels.getChannelOf( request._targetID ) == request._number;
        const uint32    number       = _channels.getChannelOf( instigatorID );
        if ( request._number == 0 || bInside == false )
        {
            (void)respond( call, ChannelServiceInternal::makeReply( ChannelResult::NotInChannel, number ) );
            return;
        }
        const bool bMute      = request._action == ChannelModerateAction::Mute;
        const bool bLength    = request._lengthSeconds > 0 && Duration::fromSeconds( request._lengthSeconds ) <= _channels.getPolicy()._operatorMaxMute;
        const bool bBadTarget = instigatorID == request._targetID || request._action >= ChannelModerateAction::Count;
        const bool bBadLength = bMute && bLength == false;
        if ( bBadTarget || bBadLength )
        {
            (void)respond( call, ChannelServiceInternal::makeReply( ChannelResult::NotAllowed, number ) );
            return;
        }
        const IStaffDirectory* const pStaff = _channelDependencies._pStaff;
        const UnixMilliseconds       now    = context._now;
        _store.submit( [pStaff, instigatorID, request, now]( IServiceStoreConnection& connection )
        {
            ChannelServiceInternal::Moderation moderation;
            const ServiceStoreResult           status = ServiceCommitRunner::run<ServiceStoreResult>( connection, "Channel.Moderate", [&]( ServiceCommitAttempt& attempt )
                      { return ChannelServiceInternal::moderate( attempt, pStaff, instigatorID, request, now, moderation._result ); } );
            moderation._bFailed                       = status == ServiceStoreResult::Ok ? SW_FALSE : SW_TRUE;
            return moderation;
        }, [this, call, request, number, now]( ChannelServiceInternal::Moderation moderation )
        {
            if ( moderation._bFailed == SW_TRUE )
            {
                (void)fail( call, OnlineError::kUnavailable );
                return;
            }
            const bool bKick = moderation._result == ChannelResult::Ok && request._action == ChannelModerateAction::Kick;
            if ( bKick && _channels.getChannelOf( request._targetID ) == request._number )
                _channels.kick( request._targetID, now );
            (void)respond( call, ChannelServiceInternal::makeReply( moderation._result, number ) );
            applyMoves();
        } );
    }

    void ServerDirectoryService::onAccountLeft( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        _channels.leave( accountID );
        applyMoves();
    }

    void ServerDirectoryService::updateChannels( UnixMilliseconds now )
    {
        _now                        = now;
        const ChannelPolicy& policy = _channels.getPolicy();
        if ( policy._listChannel.empty() )
            return;
        // 점검 창의 범위 `channel-<번호>`(또는 `all`)로 채널을 비운다
        for ( const ChannelDef& def : policy._listChannel )
        {
            StringBuilder<constant::buffer::kMax32> scope;
            scope.appendFormat( "channel-%#", def._number );
            _channels.setClosed( def._number, _pService->isBlockedByMaintenance( scope.view(), kInvalidAccountID, now ) );
        }
        _channels.update( now );
        applyMoves();
        if ( now < _nextRecheck )
            return;
        _nextRecheck = now + policy._sanctionRecheck;
        vector<AccountID> listAccount;
        _channels.getSeatedAccounts( listAccount );
        if ( listAccount.empty() )
            return;
        vector<uint32> listNumber;
        for ( const AccountID accountID : listAccount )
        {
            listNumber.push_back( _channels.getChannelOf( accountID ) );
        }
        const uint64 serverID = _channelDependencies._serverID;
        _store.submit( [listAccount, listNumber, serverID, now]( IServiceStoreConnection& connection )
        { return ChannelServiceInternal::readBans( connection, listAccount, listNumber, serverID, now ); },
                       [this]( ChannelServiceInternal::EntryBans bans )
        {
            // 못 읽으면 앉은 사람은 두고 다음 주기에 다시 읽는다(새 입장은 입장 때 거절된다)
            for ( const AccountID accountID : bans._listBanned )
            {
                _channels.leave( accountID );
            }
            applyMoves();
        } );
    }

    void ServerDirectoryService::applyMoves()
    {
        _channels.takeMoves( _listMoveScratch );
        OnlineServiceHost* const       pHost = getAttachedHost();
        IGroupChannelMembership* const pChat = _channelDependencies._pChat;
        for ( const ChannelMove& move : _listMoveScratch )
        {
            if ( pChat != nullptr && move._from != 0 )
                pChat->removeGroupMember( GroupChannelKind::Channel, move._from, move._accountID );
            if ( pChat != nullptr && move._to != 0 )
                pChat->addGroupMember( GroupChannelKind::Channel, move._to, move._accountID, _now );
            if ( pHost != nullptr )
                sendPushOrRelay( *pHost, nullptr, move._accountID, ServerDirectoryMethod::ChannelChanged::kName, ChannelServiceInternal::makeReply( ChannelResult::Ok, move._to ) );
        }
    }

    void ServerDirectoryService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        ServerDirectoryChanged changed;
        if ( _pService != nullptr && ServerDirectoryBus::kChangedTopic.readFromPeer( bus, message, changed ) )
            _pService->notifyChanged(); // 이 서버가 낸 것은 쓰기 완료 때 이미 다시 읽기를 걸었다
    }
} // namespace sw
