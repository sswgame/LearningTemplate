#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Admin/Editor/AdminToolSubsystem.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/WallClock.h"

#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Reflection/EnumNameCache.h"

#include <limits>

namespace sw::editor
{
    AdminToolSubsystem::AdminToolSubsystem()
        : _fake{ WallClock::nowUnixMilliseconds() }
        , _live{}
        , _pActive{ &_fake }
        , _connection{}
        , _onCredentials{}
        , _onFrame{}
        , _lookup{}
        , _lookupAudit{}
        , _reports{}
        , _liveEvents{}
        , _statusLine{}
        , _completedCount{ 0 }
        , _pendingCount{ 0 }
        , _lookupAccountID{ kInvalidAccountID }
        , _lastResult{ AdminResult::Ok }
        , _lastMethod{ 0 }
        , _bHasLookup{ SW_FALSE }
        , _bLastReplayed{ SW_FALSE }
    {
    }

    AdminToolSubsystem::~AdminToolSubsystem()
    {
        // 연결을 닫으면 날아가던 요청의 답(Cancelled)이 `onReply` 로 온다. 멤버 소멸 순서에 맡기면 `_connection` 보다 뒤에 선언한 결과 칸이 먼저 사라져 사라진 칸에 썼다.
        disconnectLive();
    }

    void AdminToolSubsystem::useFake()
    {
        _pActive = &_fake;
    }

    void AdminToolSubsystem::useLiveClient( AdminClient* pClient )
    {
        _live.bind( pClient );
        _pActive = &_live;
    }

    expected<void> AdminToolSubsystem::connectLive( string_view address, string_view gameBuild )
    {
        if ( expected<void> opened = _connection.open( address, gameBuild ); opened.has_value() == false )
        {
            useFake();
            StringBuilder<constant::buffer::kMax256> statusLine;
            statusLine.appendFormat( "GM connection failed: %# (%#)", opened.error().message(), opened.error().detail() );
            _statusLine = string( statusLine.view() );
            return opened;
        }
        useLiveClient( _connection.getAdminClient() );
        _statusLine = "Connecting to the GM port...";
        return {};
    }

    expected<void> AdminToolSubsystem::connectWithLogin( string_view address, string_view gameBuild, string_view loginName, string_view password )
    {
        const utf8* pRefusal = nullptr;
        if ( _onCredentials.isBound() == false )
            pRefusal = "no login handler is bound - the tool assembly must bind one (bindCredentialsHandler)";
        else if ( loginName.empty() || password.empty() )
            pRefusal = "the account name and the password are required";
        else if ( _onCredentials.get()( loginName, password ) == false )
            pRefusal = "the login handler refused the account name or the password";
        if ( pRefusal != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> statusLine;
            statusLine.appendFormat( "GM connection failed: %#", pRefusal );
            _statusLine = string( statusLine.view() );
            return unexpected( Error{ ErrorKind::InvalidArgument, pRefusal } );
        }
        return connectLive( address, gameBuild );
    }

    void AdminToolSubsystem::disconnectLive()
    {
        useFake(); // 클라이언트를 가리키는 제공자를 먼저 떼고 닫는다
        _live.bind( nullptr );
        _connection.close();
        _statusLine = "Back to the in-memory provider";
    }

    void AdminToolSubsystem::resetToFreshEditor()
    {
        disconnectLive(); // 날아가던 요청의 답(Cancelled)이 여기서 온다 — 결과 칸은 그 뒤에 비운다
        _fake            = FakeAdminProvider{ WallClock::nowUnixMilliseconds() };
        _lookup          = AdminReply{};
        _lookupAudit     = AdminReply{};
        _reports         = AdminReply{};
        _liveEvents      = AdminReply{};
        _completedCount  = 0;
        _pendingCount    = 0;
        _lookupAccountID = kInvalidAccountID;
        _lastResult      = AdminResult::Ok;
        _lastMethod      = 0;
        _bHasLookup      = SW_FALSE;
        _bLastReplayed   = SW_FALSE;
        _statusLine.clear();
    }

    void AdminToolSubsystem::updateConnection()
    {
        _connection.update( SystemMonotonicClock{}.nowMilliseconds() );
        if ( _onFrame.isBound() )
            _onFrame.get()();
    }

    AdminRequest AdminToolSubsystem::makeLookupRequest( AccountID accountID )
    {
        AdminRequest request;
        request._accountID = accountID;
        return request;
    }

    AdminRequest AdminToolSubsystem::makeReportsRequest( bool bOpen )
    {
        AdminRequest request;
        request._reportStatus = bOpen ? ServiceReportStatus::Open : ServiceReportStatus::Resolved;
        request._maxCount     = AdminProtocol::kMaxReportListCount;
        return request;
    }

    void AdminToolSubsystem::requestLookup( AccountID accountID )
    {
        send( { AdminMethod::LookupAccount::kID, makeLookupRequest( accountID ) } );
    }

    void AdminToolSubsystem::requestAdjust( AccountID accountID, string_view assetID, int64 amount, bool bRefund, string_view memo )
    {
        AdminRequest request;
        request._accountID = accountID;
        request._assetID   = LedgerAssetID::parseOrEmpty( assetID ); // 규칙 밖 글은 빈 id 로 보내 서버가 거절한다
        request._amount    = amount;
        request._bRefund   = bRefund ? SW_TRUE : SW_FALSE;
        request._memo      = string( memo );
        send( { AdminMethod::AdjustAsset::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestSanction( AccountID accountID, ServiceSanctionKind kind, int64 durationSeconds, string_view reasonCode, string_view memo )
    {
        AdminRequest request;
        request._accountID    = accountID;
        request._sanctionKind = kind;
        request._reasonCode   = string( reasonCode );
        request._memo         = string( memo );
        // 예전에는 음수 기간이 0(해제)이 되고 큰 기간은 넘쳐 음수 시각이 되었다.
        int64 untilMs = 0;
        if ( AdminToolSubsystem::tryMakeEndMs( WallClock::nowUnixMilliseconds().count(), durationSeconds, untilMs ) == false )
        {
            rejectLocally( AdminMethod::SetSanction::kID );
            return;
        }
        request._until = UnixMilliseconds{ untilMs };
        send( { AdminMethod::SetSanction::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestAudit( string_view subjectPrefix )
    {
        AdminRequest request;
        request._subject  = string( subjectPrefix );
        request._maxCount = kAuditRequestCount;
        send( { AdminMethod::ListAudit::kID, std::move( request ) } );
    }

    void AdminToolSubsystem::requestReports( bool bOpen )
    {
        send( { AdminMethod::ListReports::kID, makeReportsRequest( bOpen ) } );
    }

    void AdminToolSubsystem::requestResolveReport( string_view reportKey, ServiceReportStatus status, string_view memo )
    {
        AdminRequest request;
        request._reportKey    = string( reportKey );
        request._reportStatus = status;
        request._memo         = string( memo );
        send( { AdminMethod::ResolveReport::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestSetMaintenance( string_view scope, string_view messageKey, int64 durationSeconds, string_view memo )
    {
        const int64  nowMs = WallClock::nowUnixMilliseconds().count();
        AdminRequest request;
        request._scope      = string( scope );
        request._messageKey = string( messageKey );
        request._start      = UnixMilliseconds{ nowMs };
        request._memo       = string( memo );
        // 예전에는 음수 기간이 0(해제할 때까지)이 되어 끝나지 않는 점검이 걸렸다.
        int64 endMs = 0;
        if ( AdminToolSubsystem::tryMakeEndMs( nowMs, durationSeconds, endMs ) == false )
        {
            rejectLocally( AdminMethod::SetMaintenance::kID );
            return;
        }
        request._end = UnixMilliseconds{ endMs };
        send( { AdminMethod::SetMaintenance::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestClearMaintenance( string_view scope, string_view memo )
    {
        AdminRequest request;
        request._scope = string( scope );
        request._memo  = string( memo );
        send( { AdminMethod::ClearMaintenance::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestPostAnnouncement( uint64 announcementID, string_view text, int32 priority, int64 durationSeconds, string_view memo )
    {
        const int64  nowMs = WallClock::nowUnixMilliseconds().count();
        AdminRequest request;
        request._announcementID = announcementID;
        request._body           = string( text );
        request._priority       = priority;
        request._bLiteralText   = SW_TRUE;
        request._start          = UnixMilliseconds{ nowMs };
        request._memo           = string( memo );
        int64 endMs             = 0;
        if ( AdminToolSubsystem::tryMakeEndMs( nowMs, durationSeconds, endMs ) == false )
        {
            rejectLocally( AdminMethod::PostAnnouncement::kID );
            return;
        }
        request._end = UnixMilliseconds{ endMs };
        send( { AdminMethod::PostAnnouncement::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestRemoveAnnouncement( uint64 announcementID, string_view memo )
    {
        AdminRequest request;
        request._announcementID = announcementID;
        request._memo           = string( memo );
        send( { AdminMethod::RemoveAnnouncement::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestLiveEvents()
    {
        send( { AdminMethod::ListLiveEvents::kID, AdminRequest{} } );
    }

    void AdminToolSubsystem::requestPutLiveEvent( string_view definitionJSON, string_view memo )
    {
        AdminRequest request;
        request._eventJSON = string( definitionJSON );
        request._memo      = string( memo );
        send( { AdminMethod::PutLiveEvent::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::requestRemoveLiveEvent( string_view eventID, string_view memo )
    {
        AdminRequest request;
        request._eventID = string( eventID );
        request._memo    = string( memo );
        send( { AdminMethod::RemoveLiveEvent::kID, std::move( request ), NetIdempotencyKey::create() } );
    }

    void AdminToolSubsystem::send( const AdminSendDesc& desc )
    {
        ++_pendingCount;
        _fake.setNow( WallClock::nowUnixMilliseconds() ); // 메모리 제공자는 시계를 읽지 않는다 — 도구의 뿌리인 세션이 명령마다 넣는다
        AdminClient::ReplyDelegate onReplyDelegate = desc._route == ReplyRoute::Refresh
                                                       ? SW_DELEGATE_METHOD( AdminClient::ReplyDelegate, &AdminToolSubsystem::onRefreshReply, this )
                                                       : SW_DELEGATE_METHOD( AdminClient::ReplyDelegate, &AdminToolSubsystem::onReply, this );
        _pActive->sendCommand( desc._method, desc._request, desc._key, std::move( onReplyDelegate ) );
    }

    string AdminToolSubsystem::makeReplyLine( const AdminClient::Reply& reply )
    {
        StringBuilder<constant::buffer::kMax128> line;
        if ( reply._errorCode != OnlineError::kOk )
            line.appendFormat( "%#: %# (%#)", AdminToolSubsystem::getMethodName( reply._method ), AdminToolSubsystem::getErrorName( reply._errorCode ), reply._errorCode ); // 공통 범주(권한 · 형식 · 장애)는 업무 결과가 없다
        else
            line.appendFormat( "%#: %#", AdminToolSubsystem::getMethodName( reply._method ), getEnumName( reply._reply._result ) );
        return string( line.view() );
    }

    void AdminToolSubsystem::rejectLocally( uint16 method )
    {
        _lastResult    = AdminServiceResult::fail( OnlineError::kInvalidRequest );
        _lastMethod    = method;
        _bLastReplayed = SW_FALSE;
        StringBuilder<constant::buffer::kMax256> statusLine;
        statusLine.appendFormat( "%#: InvalidRequest (the duration must be zero or a positive number that fits)", AdminToolSubsystem::getMethodName( method ) );
        _statusLine = string( statusLine.view() );
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#", _statusLine.c_str() );
    }

    void AdminToolSubsystem::onReply( const AdminClient::Reply& reply )
    {
        if ( _pendingCount > 0 )
            --_pendingCount;
        ++_completedCount;
        _lastResult    = reply._errorCode != OnlineError::kOk ? AdminServiceResult::fail( reply._errorCode ) : AdminServiceResult{ reply._reply._result };
        _lastMethod    = reply._method;
        _bLastReplayed = reply._reply._bReplayed == SW_TRUE;

        _statusLine = makeReplyLine( reply );
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#", _statusLine.c_str() );

        if ( _lastResult != AdminResult::Ok )
            return;
        storeResult( reply );
        // 새로 고침은 결과 칸을 덮지 않는 길로 보낸다. 예전에는 같은 길이라 지급 뒤의 상태 줄 · 결과 · 재전송 표시가 조회의 것이 되어 GM 이 명령의 답을 보지 못했다.
        if ( reply._method == AdminMethod::ResolveReport::kID )
        {
            send( { AdminMethod::ListReports::kID, makeReportsRequest( true ), NetIdempotencyKey{}, ReplyRoute::Refresh } ); // 처리한 신고가 열린 목록에서 빠진다
        }
        else if ( reply._method == AdminMethod::PutLiveEvent::kID || reply._method == AdminMethod::RemoveLiveEvent::kID )
        {
            send( { AdminMethod::ListLiveEvents::kID, AdminRequest{}, NetIdempotencyKey{}, ReplyRoute::Refresh } ); // 서버가 다시 읽은 뒤의 목록이다. 다른 서버는 주기와 버스로 따라온다
        }
        else if ( reply._method == AdminMethod::AdjustAsset::kID || reply._method == AdminMethod::SetSanction::kID )
        {
            // 명령의 대상을 다시 읽는다. 예전에는 보이던 계정을 읽어, 다른 계정에 지급하면 화면이 그 결과를 보이지 않았고 조회 전이면 아무것도 읽지 않았다. 공지 · 점검 뒤에도 쓸데없이 읽었다.
            send( { AdminMethod::LookupAccount::kID, makeLookupRequest( reply._reply._targetAccountID ), NetIdempotencyKey{}, ReplyRoute::Refresh } );
        }
    }

    void AdminToolSubsystem::onRefreshReply( const AdminClient::Reply& reply )
    {
        if ( _pendingCount > 0 )
            --_pendingCount;
        ++_completedCount;
        const string line = makeReplyLine( reply );
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#", line.c_str() );
        if ( reply._errorCode == OnlineError::kOk && reply._reply._result == AdminResult::Ok )
        {
            storeResult( reply );
        }
        else
        {
            // 명령은 끝났고 화면이 낡았다는 뜻이다
            StringBuilder<constant::buffer::kMax512> statusLine;
            statusLine.appendFormat( "%# - refresh failed: %#", _statusLine, line );
            _statusLine = string( statusLine.view() );
        }
    }

    void AdminToolSubsystem::storeResult( const AdminClient::Reply& reply )
    {
        if ( reply._method == AdminMethod::LookupAccount::kID )
        {
            _lookup          = reply._reply;
            _lookupAccountID = reply._reply._identity._accountID; // 실패한 조회는 보이는 계정을 바꾸지 않는다
            _bHasLookup      = SW_TRUE;
        }
        else if ( reply._method == AdminMethod::ListAudit::kID )
        {
            _lookupAudit = reply._reply;
        }
        else if ( reply._method == AdminMethod::ListReports::kID )
        {
            _reports = reply._reply;
        }
        else if ( reply._method == AdminMethod::ListLiveEvents::kID )
        {
            _liveEvents = reply._reply;
        }
    }

    AdminToolSubsystem* AdminToolSubsystem::find()
    {
        return findSubsystem<AdminToolSubsystem>();
    }

    bool AdminToolSubsystem::parseAccountID( string_view text, AccountID& outAccountID )
    {
        uint64 value = 0;
        if ( StringUtil::parseUint64( text, value, kHexBase ) == false || value == kInvalidAccountID )
            return false;
        outAccountID = value;
        return true;
    }

    string AdminToolSubsystem::formatAccountID( AccountID accountID )
    {
        StringBuilder<constant::buffer::kMax32> text;
        text.appendFormat( "%#", Fmt( accountID, Format( kAccountIDHexDigits, Format::Padding::Zero ).hex() ) );
        return string( text.view() );
    }

    string AdminToolSubsystem::formatBalance( const LedgerBalance& balance )
    {
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%#%#", balance._amount, balance.isDebt() ? " (debt)" : "" );
        return string( text.view() );
    }

    string AdminToolSubsystem::formatClock( int64 unixMs )
    {
        // 서버가 준 값이다 - 1970 앞의 시각에도 음수 칸이 나오지 않게 하루 안으로 접는다.
        const int64                             secondOfDay = ( unixMs / constant::time::kMillisecondsPerSecond % constant::time::kSecondsPerDay + constant::time::kSecondsPerDay ) % constant::time::kSecondsPerDay;
        const Format                            twoDigits( 2, Format::Padding::Zero ); // 예전에는 채움 없이 "9:5:7" 이었다
        StringBuilder<constant::buffer::kMax32> text;
        text.appendFormat( "%#:%#:%#", Fmt( static_cast<int32>( secondOfDay / constant::time::kSecondsPerHour ), twoDigits ),
                           Fmt( static_cast<int32>( secondOfDay % constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute ), twoDigits ),
                           Fmt( static_cast<int32>( secondOfDay % constant::time::kSecondsPerMinute ), twoDigits ) );
        return string( text.view() );
    }

    string AdminToolSubsystem::formatSanction( int64 untilMs, int64 nowMs )
    {
        if ( untilMs == kNoEndMs )
            return "none";
        if ( untilMs == ServiceSanctionState::kPermanentMs )
            return "permanent";
        const int64 remainingSeconds = ( untilMs - nowMs ) / constant::time::kMillisecondsPerSecond;
        if ( remainingSeconds <= 0 )
            return "expired";
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%# s left", remainingSeconds );
        return string( text.view() );
    }

    bool AdminToolSubsystem::tryMakeEndMs( int64 nowMs, int64 durationSeconds, int64& outEndMs )
    {
        if ( durationSeconds < 0 )
            return false;
        if ( durationSeconds == 0 )
        {
            outEndMs = kNoEndMs;
            return true;
        }
        const int64 maxSeconds = ( std::numeric_limits<int64>::max() - nowMs ) / constant::time::kMillisecondsPerSecond;
        if ( durationSeconds > maxSeconds )
            return false;
        outEndMs = nowMs + durationSeconds * constant::time::kMillisecondsPerSecond;
        return true;
    }

    const utf8* AdminToolSubsystem::getErrorName( uint16 errorCode )
    {
        switch ( errorCode )
        {
            case OnlineError::kUnauthenticated:
                return "Unauthenticated";
            case OnlineError::kForbidden:
                return "Forbidden";
            case OnlineError::kRateLimited:
                return "RateLimited";
            case OnlineError::kInvalidRequest:
                return "InvalidRequest";
            case OnlineError::kUnavailable:
                return "Unavailable";
            case OnlineError::kVersionMismatch:
                return "VersionMismatch";
            case OnlineError::kUpdateRequired:
                return "UpdateRequired";
            case OnlineError::kNotFound:
                return "NotFound";
            case OnlineError::kConflict:
                return "Conflict";
            case OnlineError::kFeatureDisabled:
                return "FeatureDisabled";
            case OnlineError::kBusy:
                return "Busy";
            case OnlineError::kInternal:
                return "Internal";
            default:
                return "Error";
        }
    }

    const utf8* AdminToolSubsystem::getMethodName( uint16 method )
    {
        if ( method == AdminMethod::LookupAccount::kID )
            return "LookupAccount";
        if ( method == AdminMethod::AdjustAsset::kID )
            return "AdjustAsset";
        if ( method == AdminMethod::SetSanction::kID )
            return "SetSanction";
        if ( method == AdminMethod::ListAudit::kID )
            return "ListAudit";
        if ( method == AdminMethod::ListReports::kID || method == AdminMethod::ResolveReport::kID )
            return "Report";
        if ( AdminMethod::isDirectoryMethod( method ) )
            return "ServerDirectory";
        if ( AdminMethod::isLiveEventMethod( method ) )
            return "LiveEvent";
        return "Command";
    }

    namespace
    {
        struct AdminToolSubsystemInternal
        {
            /** @brief 확장 서브시스템 등록 순서입니다(패널 `AdminToolPanel` 과 같은 자리). */
            static constexpr int32 kSubsystemOrder = 9200;
        };
    } // namespace

    SW_EDITOR_SUBSYSTEM( AdminToolSubsystem, AdminToolSubsystemInternal::kSubsystemOrder );
} // namespace sw::editor
