#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IPartyQuery.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        constexpr size_t kRecheckBatchSize = 64; ///< 저장 일 하나가 다시 읽는 계정 수이다. 틱마다 하나씩이라 20Hz 서버에서 초당 1,280 명이다
        constexpr size_t kMaxMoveLogCount  = 8;  ///< 한 번에 이보다 많이 옮기면(채널 비우기) 사람마다 적지 않고 한 줄로 묶는다

        /** @brief 계정의 서버 전체 배정 창 `directory/assign/<계정 16진>` 입니다(휘발 저장소). 값은 창 안에서 센 수다. */
        constexpr utf8 kServerAssignWindowKeyLayout[] = "directory/assign/%x";
        using ServerAssignWindowKey                   = ServiceKey<kServerAssignWindowKeyLayout>;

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

        EntryBans readBans( IServiceStoreConnection& connection, const vector<ChannelLogic::Seat>& listSeat, uint64 serverID, UnixMilliseconds now )
        {
            const ServiceKey<kServiceServerScopeFormat> serverScope{ serverID };
            EntryBans                                   bans;
            for ( const ChannelLogic::Seat& seat : listSeat )
            {
                ServiceSanctionState state;
                if ( ServiceSanctionStore::readState( connection, seat._accountID, state ) != ServiceStoreResult::Ok )
                {
                    bans._bFailed = SW_TRUE;
                    return bans;
                }
                const ServiceKey<kServiceChannelScopeFormat> scope{ static_cast<uint64>( seat._number ) };
                const UnixMilliseconds                       until = ServiceSanctionStore::getScopedUntil( state, ServiceScopedSanctionType::EntryBan, scope.view(), serverScope.view(), now );
                if ( until > now )
                    bans._listBanned.push_back( seat._accountID );
            }
            return bans;
        }
    } // namespace

    ServerDirectoryService::ServerDirectoryService()
        : _channels{}
        , _channelDependencies{}
        , _mapTagToEnter{}
        , _listMoveScratch{}
        , _listQueueChangeScratch{}
        , _nextTag{ 1 }
        , _now{}
        , _listMaintenanceScope{}
        , _bRecheckPending{ SW_FALSE }
        , _pService{ nullptr }
    {
    }

    void ServerDirectoryService::initialize( ServerDirectoryLogic* pService, MetricRegistry& metricRegistry )
    {
        _pService = pService;
        initializeCalls( metricRegistry, OnlineServerKitName::kServerDirectory, pService != nullptr );
    }

    expected<void> ServerDirectoryService::initializeChannels( const ChannelSettings& policy, const ChannelDependencies& dependencies )
    {
        if ( policy._listChannel.empty() == false && dependencies._pStore == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "game channels need a store for sanctions, operators and audit" } );
        _channelDependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        _listMaintenanceScope.clear();
        for ( const ChannelDef& def : policy._listChannel )
        {
            StringBuilder<constant::buffer::kMax32> scope;
            scope.appendFormat( "channel-%#", def._number );
            _listMaintenanceScope.push_back( scope.toString() );
        }
        return _channels.initialize( policy );
    }

    void ServerDirectoryService::shutdown()
    {
        detachCallWindow( [this]( uint64 callID )
        { (void)failCall( callID, OnlineError::kUnavailable ); } );
        _store.flushUntilIdle(); // 맡긴 읽기의 완료가 `this` 를 부르기 전에 거둔다
        _store.linkStore( nullptr );
        _mapTagToEnter.clear();
        detachHost();
        _calls.clear();
        _pService = nullptr;
        setReady( false );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryGetStatusMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        (void)respond( call, _pService->makeStatus( context._now ) );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryAssignServerMethod> call, const OnlineCallContext& context, const ServerAssignmentRequest& request )
    {
        recordCallWindow( call._callID, ServerAssignWindowKey{ context._accountID }.view(), _pService->getAssignLimit(),
                          [this, call, accountID = context._accountID, now = context._now, request]( const SharedWindowDecision& decision )
        {
            if ( decision._result == SharedWindowResult::OverLimit )
            {
                (void)failRateLimited( call._callID, decision._retryAfter );
                return;
            }
            if ( decision.isAllowed() == false )
            {
                (void)fail( call, decision.getError() ); // 캐시가 세지 못했다
                return;
            }
            ServerAssignment assignment;
            (void)finish( call, _pService->assignServer( accountID, request, now, assignment ), assignment );
        } );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryListServersMethod> call, const OnlineCallContext& context, const ServerListRequest& request )
    {
        ServerListReply listReply;
        (void)finish( call, _pService->listServers( request._type, context._now, listReply._listEntry ), listReply );
    }

    void ServerDirectoryService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        (void)attachHostOnce( host, { ServerDirectoryLogic::kChangedTopic.getName() } );
        if ( _pService == nullptr )
            return;
        _pService->update( now );
        updateChannels( now );
        if ( _pService->takeStatusChange() == false )
            return;
        BitWriter body;
        if ( ServerDirectoryProtocol::MessageTypes::write( body, _pService->makeStatus( now ) ) )
            (void)host.sendPushToAll( ServerDirectoryProtocol::Table::getPushTypeOf<ServerDirectoryStatusPush>(), body );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryListChannelsMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        ChannelListReply reply;
        _channels.makeEntries( reply._listChannel );
        for ( ChannelEntry& entry : reply._listChannel )
        {
            entry._experiencePercent = _channels.computeExperiencePercent( entry._number, context._accountID, context._now, _channelDependencies._pEvents );
        }
        reply._currentNumber = _channels.getChannelOf( context._accountID );
        (void)respond( call, reply );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryEnterChannelMethod> call, const OnlineCallContext& context, const ChannelRequest& request )
    {
        _now = context._now;
        if ( _channels.findDef( request._number ) == nullptr )
        {
            (void)respond( call, _channels.makeReply( context._accountID, ChannelResult::UnknownChannel ) );
            return;
        }
        const PendingEnter pending{ call, context._accountID, request._number, request._bAutoAssign };
        if ( _channelDependencies._pParty == nullptr )
        {
            submitEnter( pending, { context._accountID } );
            return;
        }
        const uint64 tag    = _nextTag++;
        _mapTagToEnter[tag] = pending;
        _channelDependencies._pParty->requestParty( context._accountID, tag, SW_DELEGATE_METHOD( PartyQueryDelegate, &ServerDirectoryService::onPartyFound, this ) );
    }

    void ServerDirectoryService::onPartyFound( uint64 tag, const PartyQueryResult& answer )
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
                if ( memberID != pending._accountID && pHost->tryGetConnection( memberID, connection ) )
                    listMember.push_back( memberID );
            }
        }
        submitEnter( pending, std::move( listMember ) );
    }

    void ServerDirectoryService::submitEnter( const PendingEnter& pending, vector<AccountID> listMember )
    {
        vector<ChannelLogic::Seat> listSeat;
        for ( const AccountID memberID : listMember )
        {
            listSeat.push_back( ChannelLogic::Seat{ memberID, pending._number } );
        }
        const uint64           serverID = _channelDependencies._serverID;
        const UnixMilliseconds now      = _now;
        _store.submit( [listSeat, serverID, now]( IServiceStoreConnection& connection )
        { return readBans( connection, listSeat, serverID, now ); },
                       [this, pending, listMember = std::move( listMember )]( const EntryBans& bans )
        {
            const ChannelDef* const pDef = _channels.findDef( pending._number );
            if ( bans._bFailed == SW_TRUE || pDef == nullptr )
            {
                (void)fail( pending._call, OnlineError::kUnavailable );
                return;
            }
            const AccountID accountID = pending._accountID;
            // 저장소를 다녀오는 사이 끊긴 계정은 앉히지 않는다(onAccountLeft 는 이미 지나갔다)
            OnlineServiceHost* const pHost = getAttachedHost();
            StreamConnectionHandle   connection;
            if ( pHost != nullptr && pHost->tryGetConnection( accountID, connection ) == false )
            {
                (void)fail( pending._call, OnlineError::kUnavailable );
                return;
            }
            // 앉히는 지금 고른다. 클라이언트가 목록을 읽은 뒤 · 저장소를 다녀오는 사이에 플레이어가 고른 채널이 자동 배정을 이긴다
            const optional<ChannelReply> chosen = pending._bAutoAssign == SW_TRUE ? _channels.findSeat( accountID ) : nullopt;
            if ( chosen.has_value() )
            {
                (void)respond( pending._call, *chosen );
                return;
            }
            ChannelResult result = ChannelResult::Ok;
            if ( VectorUtil::contains( bans._listBanned, accountID ) || _channels.isKicked( accountID, pending._number, _now ) )
                result = ChannelResult::Banned;
            else if ( isQualified( accountID, *pDef ) == false )
                result = ChannelResult::ConditionNotMet;
            if ( result == ChannelResult::Ok )
            {
                vector<AccountID> listEntering{ accountID };
                for ( const AccountID memberID : listMember )
                {
                    const bool bRefused   = VectorUtil::contains( bans._listBanned, memberID ) || _channels.isKicked( memberID, pending._number, _now );
                    const bool bPresent   = pHost == nullptr || pHost->tryGetConnection( memberID, connection );
                    const bool bCandidate = memberID != accountID && bRefused == false && bPresent;
                    if ( bCandidate && isQualified( memberID, *pDef ) )
                        listEntering.push_back( memberID );
                }
                result = _channels.enter( listEntering, pending._number, _now );
            }
            (void)respond( pending._call, _channels.makeReply( accountID, result ) );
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
        return pStats != nullptr && pStats->findStat( accountID, def._requiredStat, value ) == AccountStatLookupResult::Found && value >= def._requiredStatValue;
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryLeaveChannelMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _channels.leave( context._accountID );
        (void)respond( call, _channels.makeReply( context._accountID, ChannelResult::Ok ) );
        applyMoves();
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryModerateChannelMethod> call, const OnlineCallContext& context, const ChannelModerateRequest& request )
    {
        const AccountID     instigatorID = context._accountID;
        const ChannelResult checked      = _channels.evaluateModeration( instigatorID, request );
        if ( checked != ChannelResult::Ok )
        {
            (void)respond( call, _channels.makeReply( instigatorID, checked ) );
            return;
        }
        const IStaffDirectory* const pStaff = _channelDependencies._pStaff;
        const UnixMilliseconds       now    = context._now;
        _store.submit( [pStaff, instigatorID, request, now]( IServiceStoreConnection& connection )
        {
            Moderation               moderation;
            const ServiceStoreResult status = ChannelModeration::apply( connection, pStaff, instigatorID, request, now, moderation._result );
            moderation._bFailed             = status == ServiceStoreResult::Ok ? SW_FALSE : SW_TRUE;
            return moderation;
        }, [this, call, request, instigatorID, now]( Moderation moderation )
        {
            if ( moderation._bFailed == SW_TRUE )
            {
                (void)fail( call, OnlineError::kUnavailable );
                return;
            }
            const bool bDone = moderation._result == ChannelResult::Ok;
            const bool bKick = bDone && request._action == ChannelModerateAction::Kick;
            if ( bKick && _channels.getChannelOf( request._targetID ) == request._number )
                _channels.kick( request._targetID, now );
            const bool bMuted = bDone && request._action == ChannelModerateAction::Mute;
            if ( bMuted && _channelDependencies._pChat != nullptr )
                _channelDependencies._pChat->invalidateSanctionCache( request._targetID );
            if ( bMuted && _channelDependencies._pBus != nullptr )
                (void)ServiceSanctionStore::kChangedTopic.publish( *_channelDependencies._pBus, ServiceSanctionChanged{ request._targetID } ); // 실패는 발행이 로그로 남겼다
            (void)respond( call, _channels.makeReply( instigatorID, moderation._result ) );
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
        _now                          = now;
        const ChannelSettings& policy = _channels.getPolicy();
        if ( policy._listChannel.empty() )
            return;
        // 점검 창의 범위 `channel-<번호>`(또는 `all`)로 채널을 비운다
        for ( size_t index = 0; index < policy._listChannel.size(); ++index )
        {
            _channels.setClosed( policy._listChannel[index]._number, _pService->isBlockedByMaintenance( _listMaintenanceScope[index], kInvalidAccountID, now ), now );
        }
        _channels.update( now );
        applyMoves();
        submitRecheck( now );
    }

    void ServerDirectoryService::submitRecheck( UnixMilliseconds now )
    {
        if ( _bRecheckPending == SW_TRUE )
            return;
        vector<ChannelLogic::Seat> listSeat;
        _channels.takeRecheckSeats( now, kRecheckBatchSize, listSeat );
        if ( listSeat.empty() )
            return;
        _bRecheckPending      = SW_TRUE;
        const uint64 serverID = _channelDependencies._serverID;
        _store.submit( [listSeat, serverID, now]( IServiceStoreConnection& connection )
        { return readBans( connection, listSeat, serverID, now ); },
                       [this, listSeat]( const EntryBans& bans )
        {
            _bRecheckPending = SW_FALSE;
            // 못 읽으면 앉은 사람은 두고 다음 주기에 다시 읽는다(새 입장은 입장 때 거절된다)
            for ( const ChannelLogic::Seat& seat : listSeat )
            {
                if ( VectorUtil::contains( bans._listBanned, seat._accountID ) )
                    _channels.leaveSeat( seat );
            }
            applyMoves();
        } );
    }

    int32 ServerDirectoryService::getExperiencePercent( AccountID accountID ) const
    {
        return _channels.computeExperiencePercent( _channels.getChannelOf( accountID ), accountID, _now, _channelDependencies._pEvents );
    }

    void ServerDirectoryService::applyMoves()
    {
        _channels.takeMoves( _listMoveScratch );
        OnlineServiceHost* const       pHost    = getAttachedHost();
        IGroupChannelMembership* const pChat    = _channelDependencies._pChat;
        const bool                     bLogEach = _listMoveScratch.size() <= kMaxMoveLogCount;
        if ( bLogEach == false )
            SW_LOG_INFO_ID( "ServerDirectory.ChannelsMoved", "계정 %# 개가 한 번에 채널을 옮겼습니다", _listMoveScratch.size() );
        for ( const ChannelMove& move : _listMoveScratch )
        {
            if ( bLogEach )
                SW_LOG_INFO_ID( "ServerDirectory.ChannelMoved", "account %# moved from channel %# to %#", move._accountID, move._from, move._to );
            if ( pChat != nullptr && move._from != 0 )
                pChat->removeGroupMember( GroupChannelType::Channel, move._from, move._accountID );
            if ( pChat != nullptr && move._to != 0 )
                pChat->addGroupMember( GroupChannelType::Channel, move._to, move._accountID, _now );
            if ( pHost != nullptr )
                (void)sendLocalPush<ServerDirectoryChannelChangedPush>( *pHost, move._accountID, _channels.makeReply( move._accountID, ChannelResult::Ok ) );
        }
        // 이동 뒤에 보낸다. 자리와 대기가 함께 바뀐 계정은 대기에서 빠진 까닭이 마지막에 남는다
        _listQueueChangeScratch.clear();
        _channels.takeQueueChanges( _listQueueChangeScratch );
        if ( pHost == nullptr )
            return;
        for ( const ChannelQueueChange& change : _listQueueChangeScratch )
        {
            (void)sendLocalPush<ServerDirectoryChannelChangedPush>( *pHost, change._accountID, _channels.makeReply( change._accountID, change._result ) );
        }
    }

    void ServerDirectoryService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        ServerDirectoryChanged changed;
        if ( _pService != nullptr && ServerDirectoryLogic::kChangedTopic.readFromPeer( bus, message, changed ) )
            _pService->notifyChanged(); // 이 서버가 낸 것은 쓰기 완료 때 이미 다시 읽기를 걸었다
    }
} // namespace sw
