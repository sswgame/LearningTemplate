#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminService.h"

#include "Core/Math/SecureRandom.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IServerDirectoryControl.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountSessionControl.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    AdminService::AdminService()
        : _localCalls{}
        , _mapCallToRecord{}
        , _settings{}
        , _pLedgerPolicy{ nullptr }
    {
    }

    AdminService::~AdminService()
    {
        SW_ASSERT( _calls.isEmpty() && _localCalls.isEmpty() );
    }

    bool AdminService::initialize( ServiceStore& store, const ILedgerPolicy& ledgerPolicy, const AdminServiceDesc& settings, MetricRegistry& metricRegistry )
    {
        if ( settings._roleLimit.isSet() == false )
        {
            SW_LOG_ERROR_ID( "AdminService.AdminServiceNeedsSanctionLimit", "AdminService needs the per-role limits (kit settings _roleLimit: every length and grant limit above zero, every _sanctionRole and _scopedRole entry Support or higher, _rollbackRole Operator or higher, _contentTakeDownRole Support or higher)" );
            return false;
        }
        _store.linkStore( &store );
        _settings      = settings;
        _pLedgerPolicy = &ledgerPolicy;
        initializeCalls( metricRegistry, OnlineServerKitName::kAdmin, true );
        return true;
    }

    void AdminService::shutdown()
    {
        // 넘긴 점검 · 공지 · 라이브 이벤트 명령은 그 키트의 저장 완료(같은 저장소, 이 스레드)가 끝내므로 회수할 때마다 그 완료도 거둔다
        _store.flushUntilIdle( [this]
        { return getOpenJobCount() == 0; }, [this]
        { return pollForwardedCompletions(); } );
        _calls.abandonAll();
        _localCalls.clear();
        _mapCallToRecord.clear();
        setReady( false );
        _store.linkStore( nullptr );
    }

    void AdminService::submitCall( AccountID adminID, uint16 method, const AdminRequest& request, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now, const ReplyDelegate& onReply )
    {
        startCall( _localCalls.open( onReply ), adminID, method, request, idempotencyKey, now );
    }

    void AdminService::startCall( uint64 callID, AccountID adminID, uint16 method, const AdminRequest& request, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now )
    {
        AdminCallRecord record;
        record._now      = now; // 요청의 시각은 필수 인자다 — 마지막 틱 시각으로 메우지 않는다
        record._targetID = request._accountID;
        record._adminID  = adminID;
        record._method   = method;
        if ( AdminProtocol::isForwardedMethod( method ) )
            record._request = request;
        const int32 methodIndex  = AdminProtocol::Table::toIndex( method );
        _mapCallToRecord[callID] = std::move( record );

        AdminServiceResult refused{ AdminResult::Ok };
        if ( _store.hasStore() == false )
            refused = AdminServiceResult::fail( OnlineError::kUnavailable );
        else if ( adminID == kInvalidAccountID )
            refused = AdminServiceResult::fail( OnlineError::kUnauthenticated );
        else if ( methodIndex < 0 )
            refused = AdminServiceResult::fail( OnlineError::kForbidden ); // 모르는 명령이므로 누구도 가질 수 없는 등급이 필요하다
        if ( refused != AdminResult::Ok )
        {
            respondCall( callID, refused, AdminReply{} );
            return;
        }
        SW_ASSERT( _pLedgerPolicy != nullptr ); // 저장소가 있으면 `initialize` 를 지났다
        AdminCommand command{ *_pLedgerPolicy };
        command._request            = request;
        command._pNameIndex         = _settings._pNameIndex;
        command._pContentModeration = _settings._pContentModeration;
        command._roleLimit          = _settings._roleLimit;
        command._adminID            = adminID;
        command._keyHigh            = idempotencyKey.getHigh();
        command._keyLow             = idempotencyKey.getLow();
        command._issueSeed          = SecureRandom::nextUint64();
        command._now                = now;
        command._method             = method;
        _store.submit( [command = std::move( command )]( IServiceStoreConnection& connection )
        {
            ServiceStoreCallResult<AdminServiceResult, AdminReply> done;
            done._serviceResult = AdminStoreLogic::execute( connection, command, done._reply );
            return done;
        }, [this, callID]( ServiceStoreCallResult<AdminServiceResult, AdminReply>& done )
        { completeCall( callID, done._serviceResult, done._reply ); } );
    }

    void AdminService::seedRole( AccountID accountID, AdminRole role, UnixMilliseconds now )
    {
        const bool bInvalidSeed = _store.hasStore() == false || accountID == kInvalidAccountID || role == AdminRole::None || role >= AdminRole::Count;
        if ( bInvalidSeed )
            return;
        _store.submit( [accountID, role, now]( IServiceStoreConnection& connection )
        { return AdminStoreLogic::seedRole( connection, accountID, role, now ); },
                       [this]( AdminServiceResult result, ServiceStoreCompletion completion )
        { completeSeed( result, completion ); } );
    }

    void AdminService::update()
    {
        (void)pollForwardedCompletions();
        _calls.publishPendingCount();
    }

    void AdminService::onServiceTick( OnlineServiceHost& /*host*/, UnixMilliseconds /*now*/ )
    {
        // 요청마다 시각을 인자로 받으므로 틱 시각을 들고 있지 않는다
        update();
    }

    void AdminService::completeCall( uint64 callID, AdminServiceResult serviceResult, AdminReply& inoutReply )
    {
        const auto recordIt = _mapCallToRecord.find( callID );
        if ( recordIt == _mapCallToRecord.end() )
        {
            _calls.warnUnknownCall( callID );
            return;
        }
        const AdminCallRecord pending = std::move( recordIt->second ); // 알림 · 넘기기가 표를 건드려도 칸이 남게 꺼내 둔다(응답이 지울 줄은 이미 없다)
        _mapCallToRecord.erase( recordIt );
        inoutReply._targetAccountID     = pending._targetID; // 다시 보낸 명령의 답(저장 기록은 결과 한 바이트)도 대상을 안다
        const bool bLookupWithDirectory = pending._method == AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>() && serviceResult == AdminResult::Ok && _settings._pDirectory != nullptr;
        if ( bLookupWithDirectory ) // 신원은 저장소 조회가 채웠다(이름으로 찾았으면 계정 id 도). 접속 여부만 이 프로세스로 본다
            inoutReply._bOnline = _settings._pDirectory->isAccountOnline( inoutReply._identity._accountID ) ? SW_TRUE : SW_FALSE;
        const bool bRevoke = serviceResult == AdminResult::Ok && inoutReply._bRevokeSessions == SW_TRUE && inoutReply._bReplayed == SW_FALSE;
        if ( bRevoke && _settings._pSessionControl != nullptr )
        {
            const string_view reasonCode = inoutReply._sanction._reasonCode.empty() ? string_view( "sanction.suspended" ) : string_view( inoutReply._sanction._reasonCode );
            _settings._pSessionControl->revokeAccountSessions( pending._targetID, reasonCode, pending._now );
        }
        const bool bForwardToDirectory = AdminProtocol::getMethodGroup( pending._method ) == AdminMethodGroup::ServerDirectory && serviceResult == AdminResult::Ok;
        if ( bForwardToDirectory )
        {
            if ( forwardDirectoryCall( callID, pending ) )
                return; // 서버 디렉터리 키트의 완료가 응답한다
            serviceResult = AdminServiceResult::fail( OnlineError::kUnavailable );
        }
        const bool bForwardToLiveOps = AdminProtocol::getMethodGroup( pending._method ) == AdminMethodGroup::LiveEvent && serviceResult == AdminResult::Ok;
        if ( bForwardToLiveOps && forwardLiveEventCall( callID, pending, serviceResult, inoutReply ) )
            return; // 라이브 운영 키트의 완료가 응답한다
        const bool bBalanceMethod  = pending._method == AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>() || pending._method == AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>();
        const bool bBalanceChanged = bBalanceMethod && serviceResult == AdminResult::Ok && inoutReply._bReplayed == SW_FALSE;
        if ( bBalanceChanged && _settings._pBalanceNotification != nullptr )
            _settings._pBalanceNotification->notifyBalancesChanged( pending._targetID, inoutReply._listBalance ); // 대상 계정이 접속해 있으면 지갑이 바로 맞는다
        const bool bSanctionChanged = pending._method == AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() && serviceResult == AdminResult::Ok && inoutReply._bReplayed == SW_FALSE;
        if ( bSanctionChanged && _settings._pBus != nullptr )
            (void)ServiceSanctionStore::kChangedTopic.publish( *_settings._pBus, ServiceSanctionChanged{ pending._targetID } ); // 실패는 발행이 로그로 남겼다. 채팅은 묵힘 시한 안에 다시 읽는다
        respondCall( callID, serviceResult, inoutReply );
    }

    void AdminService::respondCall( uint64 callID, const AdminServiceResult& serviceResult, const AdminReply& reply )
    {
        _mapCallToRecord.erase( callID );
        if ( LocalCallTable::isLocal( callID ) )
        {
            OnlineResult<AdminReply> local; // 원격 클라이언트가 받는 것과 같은 모양이다 — 공통 범주는 `_errorCode`
            local._errorCode = serviceResult._errorCode;
            if ( serviceResult.isFailed() == false )
                local._reply = reply;
            (void)_localCalls.finish( callID, local );
        }
        else if ( finishCall( callID, serviceResult, reply ) == false ) // 모르는 번호를 조용히 넘기지 않는다
        {
            _calls.warnUnknownCall( callID );
        }
    }

    bool AdminService::forwardDirectoryCall( uint64 callID, const AdminCallRecord& pending ) const
    {
        IServerDirectoryControl* const pControl = _settings._pDirectoryControl;
        if ( pControl == nullptr )
            return false;
        const AdminRequest& request = pending._request;
        // 등급 확인을 쓰는 저장 일 안에서 다시 한다(라이브 운영 전달과 같다) — 앞 일의 확인과 쓰기 사이에 강등되면 쓰기가 Forbidden 이고 거절 감사 줄이 남는다.
        const ServiceOperator instigator{ pending._adminID, AdminStoreLogic::makeRoleGuard( pending._adminID, AdminProtocol::getRequiredRole( pending._method ) ) };
        switch ( pending._method )
        {
            case AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>():
            {
                ServerDirectoryMaintenanceChange change;
                change._listAllowedAccount = request._listAccountID;
                change._scope              = request._scope;
                change._messageKey         = request._messageKey;
                change._start              = request._start;
                change._end                = request._end;
                pControl->setMaintenance( change, instigator, request._memo, pending._now, callID );
                return true;
            }
            case AdminProtocol::Table::getIDOf<AdminClearMaintenanceMethod>():
            {
                pControl->clearMaintenance( request._scope, instigator, request._memo, pending._now, callID );
                return true;
            }
            case AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>():
            {
                ServerDirectoryAnnouncementChange change;
                change._text           = request._body;
                change._announcementID = request._announcementID;
                change._start          = request._start;
                change._end            = request._end;
                change._priority       = request._priority;
                change._bLiteralText   = request._bLiteralText;
                pControl->postAnnouncement( change, instigator, pending._now, callID );
                return true;
            }
            case AdminProtocol::Table::getIDOf<AdminRemoveAnnouncementMethod>():
            {
                pControl->removeAnnouncement( request._announcementID, instigator, pending._now, callID );
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    bool AdminService::forwardLiveEventCall( uint64 callID, const AdminCallRecord& pending, AdminServiceResult& inoutServiceResult, AdminReply& inoutReply ) const
    {
        ILiveEventControl* const pControl = _settings._pLiveEventControl;
        if ( pControl == nullptr )
        {
            inoutServiceResult = AdminServiceResult::fail( OnlineError::kUnavailable );
            return false;
        }
        const AdminRequest& request = pending._request;
        if ( pending._method == AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>() )
        {
            // 커서는 이 쪽이 시작하는 정의의 차례다. 응답 상한을 넘는 정의는 다음 쪽이 싣는다
            int32      offset     = 0;
            const bool bBadCursor = request._cursor.empty() == false && StringUtil::parseInt( request._cursor, offset ) == false;
            if ( bBadCursor || offset < 0 )
            {
                inoutServiceResult = AdminServiceResult::fail( OnlineError::kInvalidRequest );
                return false;
            }
            vector<string> listJSON;
            pControl->collectEventJSON( listJSON );
            for ( size_t index = static_cast<size_t>( offset ); index < listJSON.size(); ++index )
            {
                string& definitionJSON = listJSON[index];
                if ( static_cast<int32>( inoutReply._listLiveEvent.size() ) >= AdminProtocol::kMaxLiveEventCount )
                {
                    inoutReply._nextCursor = to_string( index );
                    break;
                }
                if ( definitionJSON.size() <= static_cast<size_t>( AdminProtocol::kMaxEventJSONSize ) )
                    inoutReply._listLiveEvent.push_back( AdminLiveEventView{ std::move( definitionJSON ) } );
                else
                    SW_LOG_ERROR_ID( "Admin.LiveEventTooLarge", "[Admin] 라이브 이벤트 정의 %# 바이트가 응답 상한 %# 를 넘어 목록에 싣지 못합니다", definitionJSON.size(), AdminProtocol::kMaxEventJSONSize );
            }
            return false;
        }
        // 등급 확인을 쓰는 저장 일 안에서 다시 한다 — 앞 일(AdminStoreLogic::execute)의 확인과 쓰기 사이에 강등되면 쓰기 커밋이 진다.
        const ServiceOperator instigator{ pending._adminID, AdminStoreLogic::makeRoleGuard( pending._adminID, AdminProtocol::getRequiredRole( pending._method ) ) };
        if ( pending._method == AdminProtocol::Table::getIDOf<AdminSetLiveEventMethod>() )
            pControl->setEventJSON( request._eventJSON, instigator, request._memo, pending._now, callID );
        else
            pControl->removeEvent( request._eventID, instigator, request._memo, pending._now, callID );
        return true;
    }

    void AdminService::finishForwardedCall( uint64 callID, AdminServiceResult result )
    {
        AdminReply reply;
        reply._result = result._result;
        respondCall( callID, result, reply );
    }

    int32 AdminService::pollForwardedCompletions()
    {
        vector<ServiceControlCompletion> listCompletion;
        if ( _settings._pLiveEventControl != nullptr )
            _settings._pLiveEventControl->pollControlCompletions( listCompletion );
        if ( _settings._pDirectoryControl != nullptr )
            _settings._pDirectoryControl->pollControlCompletions( listCompletion );
        for ( const ServiceControlCompletion& completion : listCompletion )
        {
            finishForwardedCall( completion._requestTag, completion._errorCode == OnlineError::kOk ? AdminServiceResult{ AdminResult::Ok } : AdminServiceResult::fail( completion._errorCode ) );
        }
        return static_cast<int32>( listCompletion.size() );
    }

    void AdminService::completeSeed( AdminServiceResult result, ServiceStoreCompletion completion )
    {
        if ( result != AdminResult::Ok && completion.isCancelled() == false ) // 종료 때문에 취소된 일은 오류가 아니다
            SW_LOG_ERROR_ID( "AdminService.AdminServiceCouldNotSeed", "AdminService could not seed the first administrator (result %#, error %#)", EnumNameCache::getEnumName( result._result ), static_cast<int32>( result._errorCode ) );
    }
} // namespace sw
