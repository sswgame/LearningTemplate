#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminToolSubsystem.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <limits>

namespace sw::editor
{
    /** @brief 보낼 명령 하나입니다. 멱등 키는 넘기지 않는다 — 상태를 바꾸는 명령의 새 키는 제공자(클라이언트 `call` · 메모리 제공자)가 만든다(도구는 다시 보내지 않는다). */
    struct AdminToolSubsystem::AdminSendDesc
    {
        uint16       _method{ 0 };
        AdminRequest _request{};
        ReplyRoute   _route{ ReplyRoute::Result };
    };

    AdminToolSubsystem::AdminToolSubsystem()
        : _fake{ getNow() }
        , _live{}
        , _pActive{ &_fake }
        , _connection{}
        , _lookup{}
        , _lookupAudit{}
        , _reports{}
        , _liveEvents{}
        , _rollback{}
        , _rollbackRequest{}
        , _statusLine{}
        , _completedCount{ 0 }
        , _pendingCount{ 0 }
        , _lookupAccountID{ kInvalidAccountID }
        , _lastResult{ AdminResult::Ok }
        , _lastMethod{ 0 }
        , _bHasLookup{ SW_FALSE }
    {
    }

    AdminToolSubsystem::~AdminToolSubsystem()
    {
        // 연결을 닫으면 날아가던 요청의 답(Cancelled)이 `onReply` 로 온다. 멤버 소멸 순서에 맡기면 `_connection` 보다 뒤에 선언한 결과 칸이 먼저 사라져 사라진 칸에 썼다.
        disconnectServer();
    }

    void AdminToolSubsystem::useFake()
    {
        _pActive = &_fake;
    }

    void AdminToolSubsystem::useServerClient( AdminClient* pClient )
    {
        _live.link( pClient );
        _pActive = &_live;
    }

    expected<void> AdminToolSubsystem::connectServer( string_view address, string_view gameBuild )
    {
        expected<void> opened = _connection.open( address, gameBuild );
        if ( opened.has_value() == false )
        {
            useFake();
            const string reason = StringUtil::toString( opened.error() );
            _statusLine         = SW_LOCKEYFORMAT( "EdPlugin", "AdminConnectFailed", TextArgumentList().addText( "reason", reason ) );
            return opened;
        }
        useServerClient( _connection.findAdminClient() );
        _statusLine = SW_LOCKEY( "EdPlugin", "AdminConnecting" );
        return {};
    }

    expected<void> AdminToolSubsystem::connectWithLogin( string_view address, string_view gameBuild, string_view loginName, string_view password )
    {
        // 빈 칸은 GM 의 입력 실수라 로그인 도우미(오류 로그)까지 보내지 않는다. 오류 글은 호출자 · 로그가 읽는 영어로 두고, 상태 줄만 GM 이 읽는 번역 글로 쓴다
        const bool bHasCredentials = loginName.empty() == false && password.empty() == false;
        if ( bHasCredentials == false || _connection.getLogin().setCredentials( loginName, password ) == false )
        {
            _statusLine = SW_LOCKEYFORMAT( "EdPlugin", "AdminConnectFailed", TextArgumentList().addText( "reason", SW_LOCKEY( "EdPlugin", "AdminLoginNeedsCredentials" ) ) );
            return unexpected( Error{ Error::Type::InvalidArgument, "the account name and the password are required" } );
        }
        return connectServer( address, gameBuild );
    }

    void AdminToolSubsystem::disconnectServer()
    {
        useFake(); // 클라이언트를 가리키는 제공자를 먼저 떼고 닫는다
        _live.link( nullptr );
        _connection.close();
        _statusLine = SW_LOCKEY( "EdPlugin", "AdminBackToMemoryProvider" );
    }

    void AdminToolSubsystem::resetToFreshEditor()
    {
        disconnectServer(); // 날아가던 요청의 답(Cancelled)이 여기서 온다 — 결과 칸은 그 뒤에 비운다
        _fake            = FakeAdminProvider{ getNow() };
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
        _statusLine.clear();
    }

    void AdminToolSubsystem::updateConnection()
    {
        _connection.update( DeterministicRunUtil::getRunClock().nowMilliseconds() );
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
        send( { AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), makeLookupRequest( accountID ) } );
    }

    void AdminToolSubsystem::requestAdjust( AccountID accountID, string_view assetID, int64 amount, bool bRefund, string_view memo )
    {
        AdminRequest request;
        request._accountID = accountID;
        request._assetID   = LedgerAssetID::parseOrEmpty( assetID ); // 규칙 밖 글은 빈 id 로 보내 서버가 거절한다
        request._amount    = amount;
        request._bRefund   = bRefund ? SW_TRUE : SW_FALSE;
        request._memo      = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestSanction( AccountID accountID, ServiceSanctionType type, int64 durationSeconds, string_view reasonCode, string_view memo )
    {
        AdminRequest request;
        request._accountID    = accountID;
        request._sanctionType = type;
        request._reasonCode   = string( reasonCode );
        request._memo         = string( memo );
        // 예전에는 음수 기간이 0(해제)이 되고 큰 기간은 넘쳐 음수 시각이 되었다.
        if ( AdminToolSubsystem::tryMakeEnd( getNow(), durationSeconds, request._until ) == false )
        {
            rejectLocally( AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() );
            return;
        }
        send( { AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestScopedSanction( AccountID accountID, string_view scope, ServiceScopedSanctionType type, int64 durationSeconds, string_view reasonCode, string_view memo )
    {
        AdminRequest request;
        request._accountID     = accountID;
        request._sanctionScope = string( scope );
        request._scopedType    = type;
        request._reasonCode    = string( reasonCode );
        request._memo          = string( memo );
        if ( AdminToolSubsystem::tryMakeEnd( getNow(), durationSeconds, request._until ) == false )
        {
            rejectLocally( AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() );
            return;
        }
        send( { AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestChannelOperator( AccountID accountID, uint32 channelNumber, bool bAssign, string_view memo )
    {
        AdminRequest request;
        request._accountID     = accountID;
        request._channelNumber = channelNumber;
        request._bAssign       = bAssign ? SW_TRUE : SW_FALSE;
        request._memo          = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminSetChannelOperatorMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestAudit( string_view subjectPrefix )
    {
        AdminRequest request;
        request._subject  = string( subjectPrefix );
        request._maxCount = kAuditRequestCount;
        send( { AdminProtocol::Table::getIDOf<AdminListAuditMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestReports( bool bOpen )
    {
        send( { AdminProtocol::Table::getIDOf<AdminListReportsMethod>(), makeReportsRequest( bOpen ) } );
    }

    void AdminToolSubsystem::requestResolveReport( string_view reportKey, ServiceReportStatus status, string_view memo )
    {
        AdminRequest request;
        request._reportKey    = string( reportKey );
        request._reportStatus = status;
        request._memo         = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminResolveReportMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestTakeDownContent( string_view contentKey, string_view memo )
    {
        AdminRequest request;
        request._contentKey = string( contentKey );
        request._memo       = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestSetMaintenance( string_view scope, string_view messageKey, int64 durationSeconds, string_view memo )
    {
        AdminRequest request;
        request._scope      = string( scope );
        request._messageKey = string( messageKey );
        request._start      = getNow();
        request._memo       = string( memo );
        // 예전에는 음수 기간이 0(해제할 때까지)이 되어 끝나지 않는 점검이 걸렸다.
        if ( AdminToolSubsystem::tryMakeEnd( request._start, durationSeconds, request._end ) == false )
        {
            rejectLocally( AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>() );
            return;
        }
        send( { AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestClearMaintenance( string_view scope, string_view memo )
    {
        AdminRequest request;
        request._scope = string( scope );
        request._memo  = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminClearMaintenanceMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestPostAnnouncement( uint64 announcementID, string_view text, int32 priority, int64 durationSeconds, string_view memo )
    {
        AdminRequest request;
        request._announcementID = announcementID;
        request._body           = string( text );
        request._priority       = priority;
        request._bLiteralText   = SW_TRUE;
        request._start          = getNow();
        request._memo           = string( memo );
        if ( AdminToolSubsystem::tryMakeEnd( request._start, durationSeconds, request._end ) == false )
        {
            rejectLocally( AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>() );
            return;
        }
        send( { AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestRemoveAnnouncement( uint64 announcementID, string_view memo )
    {
        AdminRequest request;
        request._announcementID = announcementID;
        request._memo           = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminRemoveAnnouncementMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestLiveEvents()
    {
        send( { AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), AdminRequest{} } );
    }

    void AdminToolSubsystem::requestSetLiveEvent( string_view definitionJSON, string_view memo )
    {
        AdminRequest request;
        request._eventJSON = string( definitionJSON );
        request._memo      = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminSetLiveEventMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestRemoveLiveEvent( string_view eventID, string_view memo )
    {
        AdminRequest request;
        request._eventID = string( eventID );
        request._memo    = string( memo );
        send( { AdminProtocol::Table::getIDOf<AdminRemoveLiveEventMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::requestRollbackPreview( AccountID accountID, string_view assetID, int64 spanSeconds )
    {
        const UnixMilliseconds now            = getNow();
        const int64            maxSpanSeconds = now.count() / constant::time::kMillisecondsPerSecond;
        if ( spanSeconds <= 0 || spanSeconds > maxSpanSeconds )
        {
            rejectLocally( AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>() );
            return;
        }
        _rollbackRequest            = AdminRequest{};
        _rollbackRequest._accountID = accountID;
        _rollbackRequest._assetID   = LedgerAssetID::parseOrEmpty( assetID );
        _rollbackRequest._start     = now - Duration::fromSeconds( spanSeconds );
        _rollbackRequest._end       = now;
        send( { AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), _rollbackRequest } );
    }

    void AdminToolSubsystem::requestRollbackNextPage()
    {
        if ( _rollback._nextCursor.empty() )
            return;
        _rollbackRequest._cursor = _rollback._nextCursor;
        send( { AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), _rollbackRequest } );
    }

    void AdminToolSubsystem::requestRollbackApply( string_view memo )
    {
        if ( _rollback._listRollback.empty() )
            return;
        AdminRequest request   = _rollbackRequest;
        request._memo          = string( memo );
        request._previewDigest = _rollback._previewDigest;
        send( { AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), std::move( request ) } );
    }

    void AdminToolSubsystem::send( const AdminSendDesc& desc )
    {
        ++_pendingCount;
        _fake.setNow( getNow() ); // 메모리 제공자는 시계를 읽지 않는다 — 도구의 뿌리인 세션이 명령마다 넣는다
        AdminClient::ReplyDelegate onReplyDelegate = desc._route == ReplyRoute::Refresh
                                                       ? SW_DELEGATE_METHOD( AdminClient::ReplyDelegate, &AdminToolSubsystem::onRefreshReply, this )
                                                       : SW_DELEGATE_METHOD( AdminClient::ReplyDelegate, &AdminToolSubsystem::onReply, this );
        _pActive->sendCommand( desc._method, desc._request, NetIdempotencyKey{}, std::move( onReplyDelegate ) );
    }

    string AdminToolSubsystem::makeReplyLine( const AdminClient::Reply& reply )
    {
        StringBuilder<constant::buffer::kMax128> line;
        if ( reply._errorCode != OnlineError::kOk )
            line.appendFormat( "%#: %# (%#)", AdminToolSubsystem::getMethodName( reply._method ), OnlineError::getName( reply._errorCode ), reply._errorCode ); // 공통 범주(권한 · 형식 · 장애)는 업무 결과가 없다
        else
            line.appendFormat( "%#: %#", AdminToolSubsystem::getMethodName( reply._method ), EnumNameCache::getEnumName( reply._reply._result ) );
        return line.toString();
    }

    void AdminToolSubsystem::rejectLocally( uint16 method )
    {
        _lastResult = AdminServiceResult::fail( OnlineError::kInvalidRequest );
        _lastMethod = method;
        _statusLine = SW_LOCKEYFORMAT( "EdPlugin", "AdminDurationRejected", TextArgumentList().addText( "method", AdminToolSubsystem::getMethodName( method ) ) );
        // 시나리오가 로그에서 세는 "메서드: 결과" 꼴은 번역하지 않는다
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#: InvalidRequest (duration out of range)", AdminToolSubsystem::getMethodName( method ) );
    }

    void AdminToolSubsystem::onReply( const AdminClient::Reply& reply )
    {
        if ( _pendingCount > 0 )
            --_pendingCount;
        ++_completedCount;
        _lastResult = AdminServiceResult::fromReply( reply._errorCode, reply._reply._result );
        _lastMethod = reply._method;
        // 대상 계정의 잔액 · 제재를 바꾸는 명령
        const bool bGrantOrSanction = reply._method == AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>() || reply._method == AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>();
        const bool bAccountChanged  = bGrantOrSanction || reply._method == AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>();

        _statusLine = makeReplyLine( reply );
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#", _statusLine.c_str() );

        if ( _lastResult != AdminResult::Ok )
            return;
        storeResult( reply );
        // 새로 고침은 결과 칸을 덮지 않는 길로 보낸다. 예전에는 같은 길이라 지급 뒤의 상태 줄 · 결과 · 재전송 표시가 조회의 것이 되어 GM 이 명령의 답을 보지 못했다.
        if ( reply._method == AdminProtocol::Table::getIDOf<AdminResolveReportMethod>() )
        {
            send( { AdminProtocol::Table::getIDOf<AdminListReportsMethod>(), makeReportsRequest( true ), ReplyRoute::Refresh } ); // 처리한 신고가 열린 목록에서 빠진다
        }
        else if ( reply._method == AdminProtocol::Table::getIDOf<AdminSetLiveEventMethod>() || reply._method == AdminProtocol::Table::getIDOf<AdminRemoveLiveEventMethod>() )
        {
            send( { AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), AdminRequest{}, ReplyRoute::Refresh } ); // 서버가 다시 읽은 뒤의 목록이다. 다른 서버는 주기와 버스로 따라온다
        }
        else if ( bAccountChanged )
        {
            // 명령의 대상을 다시 읽는다. 예전에는 보이던 계정을 읽어, 다른 계정에 지급하면 화면이 그 결과를 보이지 않았고 조회 전이면 아무것도 읽지 않았다. 공지 · 점검 뒤에도 쓸데없이 읽었다.
            send( { AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), makeLookupRequest( reply._reply._targetAccountID ), ReplyRoute::Refresh } );
        }
    }

    void AdminToolSubsystem::onRefreshReply( const AdminClient::Reply& reply )
    {
        if ( _pendingCount > 0 )
            --_pendingCount;
        ++_completedCount;
        const string line = makeReplyLine( reply );
        SW_LOG_INFO_ID( "Admin.CommandResult", "Admin command %#", line.c_str() );
        if ( reply.isOk() )
        {
            storeResult( reply );
        }
        else
        {
            // 명령은 끝났고 화면이 낡았다는 뜻이다
            _statusLine = SW_LOCKEYFORMAT( "EdPlugin", "AdminRefreshFailed", TextArgumentList().addText( "status", _statusLine ).addText( "reply", line ) );
        }
    }

    void AdminToolSubsystem::storeResult( const AdminClient::Reply& reply )
    {
        if ( reply._method == AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>() )
        {
            _lookup          = reply._reply;
            _lookupAccountID = reply._reply._identity._accountID; // 실패한 조회는 보이는 계정을 바꾸지 않는다
            _bHasLookup      = SW_TRUE;
        }
        else if ( reply._method == AdminProtocol::Table::getIDOf<AdminListAuditMethod>() )
        {
            _lookupAudit = reply._reply;
        }
        else if ( reply._method == AdminProtocol::Table::getIDOf<AdminListReportsMethod>() )
        {
            _reports = reply._reply;
        }
        else if ( reply._method == AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>() )
        {
            _liveEvents = reply._reply;
        }
        else if ( reply._method == AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>() || reply._method == AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>() )
        {
            _rollback = reply._reply;
        }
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
        return ServiceKeyUtil::makeHex64( accountID ); // 서버 감사 주체(`acct.<16진>`)와 같은 꼴
    }

    string AdminToolSubsystem::formatBalance( const LedgerBalance& balance )
    {
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%#%#", balance._amount, balance.isDebt() ? " (debt)" : "" );
        return text.toString();
    }

    UnixMilliseconds AdminToolSubsystem::getNow()
    {
        return DeterministicRunUtil::nowUnixMilliseconds();
    }

    string AdminToolSubsystem::formatClock( UnixMilliseconds time )
    {
        // 서버가 준 값이다 - 1970 앞의 시각에도 음수 칸이 나오지 않게 하루 안으로 접는다.
        const int64                             secondOfDay = ( time.count() / constant::time::kMillisecondsPerSecond % constant::time::kSecondsPerDay + constant::time::kSecondsPerDay ) % constant::time::kSecondsPerDay;
        StringBuilder<constant::buffer::kMax32> text;
        text.appendFormat( "%02d:%02d:%02d", static_cast<int32>( secondOfDay / constant::time::kSecondsPerHour ),
                           static_cast<int32>( secondOfDay % constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute ),
                           static_cast<int32>( secondOfDay % constant::time::kSecondsPerMinute ) );
        return text.toString();
    }

    string AdminToolSubsystem::formatSanction( UnixMilliseconds until, UnixMilliseconds now )
    {
        if ( until == kNoEnd )
            return "none";
        if ( until == ServiceSanctionState::kPermanent )
            return "permanent";
        const Duration remaining = until - now;
        if ( remaining < Duration::fromSeconds( 1 ) ) // 표시가 온전한 초라 1 초 아래는 "0 s left" 대신 끝난 것으로 본다
            return "expired";
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%# s left", remaining.toMilliseconds() / constant::time::kMillisecondsPerSecond ); // 실수 초는 104 일을 넘는 제재에서 1 초 모자라게 버려질 수 있다
        return text.toString();
    }

    bool AdminToolSubsystem::tryMakeEnd( UnixMilliseconds now, int64 durationSeconds, UnixMilliseconds& outEnd )
    {
        if ( durationSeconds < 0 )
            return false;
        if ( durationSeconds == 0 )
        {
            outEnd = kNoEnd;
            return true;
        }
        const int64 maxSeconds = ( std::numeric_limits<int64>::max() - now.count() ) / constant::time::kMillisecondsPerSecond;
        if ( durationSeconds > maxSeconds )
            return false;
        outEnd = now + Duration::fromSeconds( durationSeconds );
        return true;
    }

    string_view AdminToolSubsystem::getMethodName( uint16 method )
    {
        const string_view name = AdminProtocol::Table::findMethodName( method );
        return name.empty() ? string_view( "Unknown" ) : name; // 표 밖 번호는 제공자가 kInvalidRequest 로 돌려준 것이다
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
