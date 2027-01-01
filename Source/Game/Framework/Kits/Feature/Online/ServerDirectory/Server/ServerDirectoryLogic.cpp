#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Deadline.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Network/Request/NetRequestClient.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ServerDirectoryLogicInternal
        {
            static constexpr int32 kMaxMaintenanceRow      = 64;                                              ///< 점검 표를 한 번에 읽는 쪽 크기이다
            static constexpr int32 kMaxMaintenanceRowRead  = 1024;                                            ///< 점검 표를 다 읽는 상한이다. 넘으면 이전 상태를 둔다(뒤의 점검을 조용히 버리면 그 범위가 열린다)
            static constexpr int32 kMaxAnnouncementRow     = ServerDirectoryLimit::kMaxAnnouncementCount * 4; ///< 공지 표(지난 공지 포함)의 상한이다. 게시가 이 수에서 새 공지를 거절한다
            static constexpr int32 kMaxAnnouncementRowRead = kMaxAnnouncementRow * 2;                         ///< 공지 표를 다 읽는 상한이다. 다시 읽기 전에 여러 서버가 함께 게시해 넘친 몫까지 읽는다(넘으면 읽기가 계속 실패한다)

            /** @brief 공지의 끝 시각을 읽습니다. 끝이 없는 공지(0)는 false 라 지우지 않는다. */
            [[nodiscard]] static bool readAnnouncementEndMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                ServiceAnnouncement announcement;
                if ( ServerDirectoryLogic::getAnnouncementTable().decode( record, announcement ) == false || announcement._end.count() == 0 )
                    return false;
                outTime = announcement._end;
                return true;
            }

            /** @brief 점검 창의 끝 시각을 읽습니다. 끝이 없는 점검(0)은 false 라 지우지 않는다. */
            [[nodiscard]] static bool readMaintenanceEndMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                MaintenanceSpan window;
                if ( ServerDirectoryLogic::getMaintenanceTable().decode( record, window ) == false || window._end.count() == 0 )
                    return false;
                outTime = window._end;
                return true;
            }

            /** @brief 점검 창 규칙입니다. 운영 쓰기와 저장소에서 읽은 레코드(A 는 상한을 보지 않는다)가 같은 규칙을 지납니다. */
            static bool isValidSpan( const MaintenanceSpan& window )
            {
                const bool bScopeOk  = window._scope == MaintenanceSpan::kScopeAll || ServerRecord::isValidName( window._scope );
                const bool bSizesOk  = static_cast<int32>( window._listAllowedAccount.size() ) <= ServerDirectoryLimit::kMaxAllowedAccountCount &&
                                       static_cast<int32>( window._messageKey.size() ) <= ServerDirectoryLimit::kMaxMessageKeySize;
                const bool bWindowOk = window._end.count() == 0 || window._start < window._end;
                return bScopeOk && bSizesOk && bWindowOk;
            }

            /** @brief 공지 규칙입니다. 운영 쓰기와 저장소에서 읽은 레코드가 같은 규칙을 지납니다. */
            static bool isValidAnnouncement( const ServiceAnnouncement& announcement )
            {
                const bool bTextOk   = announcement._text.empty() == false && static_cast<int32>( announcement._text.size() ) <= ServerDirectoryLimit::kMaxAnnouncementTextSize;
                const bool bWindowOk = announcement._end.count() == 0 || announcement._start < announcement._end;
                return announcement._announcementID != 0 && bTextOk && bWindowOk;
            }

            static void addText( Hasher& inoutHasher, const string_view text ) { inoutHasher.add( text, TextCase::Exact ); }

            /** @brief 공지 정렬 기준입니다. 우선순위 내림차순, 같으면 시작 시각 내림차순, 그래도 같으면 id 오름차순이며 결과가 결정적입니다. */
            struct AnnouncementOrder
            {
                bool operator()( const ServiceAnnouncement& left, const ServiceAnnouncement& right ) const
                {
                    if ( left._priority != right._priority )
                        return left._priority > right._priority;
                    if ( left._start != right._start )
                        return left._start > right._start;
                    return left._announcementID < right._announcementID;
                }
            };
        };
    } // namespace

    /** @brief 점검과 공지 두 테이블을 읽은 값입니다. 둘은 따로 성공한다 — 공지 표가 넘쳐도 점검(막는 규칙 · 기동 대기)은 적용한다. */
    struct ServerDirectoryTables
    {
        vector<MaintenanceSpan>     _listMaintenance{};
        vector<ServiceAnnouncement> _listAnnouncement{};
        bool                        _bAnnouncementRead{ false }; ///< 공지를 읽었다. 아니면 있던 공지를 둔다
    };

    /** @brief 점검과 공지 두 테이블을 읽습니다. 손상된 영속 레코드는 건너뛰지 않는다 — 그 표의 읽기를 실패로 두어 이전 값을 지키고 오류 로그를 남긴다. */
    struct ServerDirectoryStoreJobs
    {
        static ServiceStoreRead<ServerDirectoryTables> readTables( IServiceStoreConnection& connection )
        {
            using Internal = ServerDirectoryLogicInternal;
            ServiceStoreRead<ServerDirectoryTables> read;
            // 점검은 막는 규칙이라 다 읽는다 — 첫 쪽만 읽으면 그 뒤 범위의 점검이 조용히 빠져 열렸다(감사 O-18 의 fail-open)
            read._result = ServiceRecordReader::readAllValid( connection, ServerDirectoryLogic::getMaintenanceTable(), Internal::kMaxMaintenanceRow, Internal::kMaxMaintenanceRowRead,
                                                              &Internal::isValidSpan, read._value._listMaintenance );
            if ( read._result != ServiceStoreResult::Ok )
                return read;
            const ServiceStoreResult announcementRead = ServiceRecordReader::readAllValid( connection, ServerDirectoryLogic::getAnnouncementTable(), ServerDirectoryLimit::kMaxAnnouncementCount,
                                                                                           Internal::kMaxAnnouncementRowRead, &Internal::isValidAnnouncement, read._value._listAnnouncement );
            read._value._bAnnouncementRead            = announcementRead == ServiceStoreResult::Ok;
            return read;
        }
    };

    ServerDirectoryLogic::MaintenanceConnectAdmission::MaintenanceConnectAdmission()
        : _mutex{}
        , _listWindow{}
        , _type{}
        , _now{}
        , _bLoaded{ SW_FALSE }
    {
    }

    void ServerDirectoryLogic::MaintenanceConnectAdmission::replaceSpans( const vector<MaintenanceSpan>& listSpan )
    {
        vector<MaintenanceSpan> listApplicable;
        for ( const MaintenanceSpan& window : listSpan )
        {
            if ( window.isApplicableTo( _type ) )
                listApplicable.push_back( window );
        }
        scoped_lock<mutex> lock{ _mutex };
        _listWindow = std::move( listApplicable );
        _bLoaded    = SW_TRUE;
    }

    NetAuthenticationResult ServerDirectoryLogic::MaintenanceConnectAdmission::evaluateAdmission( AccountID accountID ) const
    {
        const UnixMilliseconds now = _now.load( std::memory_order_relaxed );
        scoped_lock<mutex>     lock{ _mutex };
        if ( _bLoaded == SW_FALSE )
            return NetAuthenticationResult::Rejected;
        const bool bBlocked = ContainerUtil::containsIf( _listWindow, [this, accountID, now]( const MaintenanceSpan& window )
        { return window.isBlocking( _type, accountID, now ); } );
        return bBlocked ? NetAuthenticationResult::Rejected : NetAuthenticationResult::Accepted;
    }

    bool ServerDirectoryLogic::MaintenanceConnectAdmission::isLoaded() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _bLoaded == SW_TRUE;
    }

    ServerDirectoryLogic::ServerDirectoryLogic()
        : _listReader{}
        , _listMaintenance{}
        , _listAnnouncement{}
        , _writeQueue{}
        , _settings{}
        , _dependencies{}
        , _lastVisibleHash{ 0 }
        , _statusRevision{ 0 }
        , _reloadJob{}
        , _store{}
        , _connectAdmission{}
        , _bStatusChanged{ SW_FALSE }
    {
    }

    ServerDirectoryLogic::~ServerDirectoryLogic()
    {
        shutdown();
    }

    void ServerDirectoryLogic::initialize( const Dependencies& dependencies, const Desc& settings )
    {
        SW_ASSERT( dependencies._pStore != nullptr && dependencies._pRouter != nullptr );
        _dependencies = dependencies;
        _settings     = settings;
        _connectAdmission.setServerType( settings._connectType );
        for ( const string& type : settings._listServerType )
        {
            unique_ptr<ServerDirectoryReader>& reader = _listReader.emplace_back( make_unique<ServerDirectoryReader>() );
            reader->initialize( dependencies._pRouter, type, settings._refresh._registryRefreshPeriod, settings._seatReservationTTL );
        }
        _store.linkStore( dependencies._pStore );
        _reloadJob.setPeriod( settings._refresh._reloadPeriod );        // 첫 틱에 한 번 읽는다
        _lastVisibleHash = computeVisibleHash( UnixMilliseconds{ 0 } ); // 빈 상태는 알리지 않는다. 처음 읽은 내용이 있을 때부터 알린다
    }

    void ServerDirectoryLogic::shutdown()
    {
        for ( unique_ptr<ServerDirectoryReader>& reader : _listReader )
        {
            reader->shutdown();
        }
        _listReader.clear();
        _store.linkStore( nullptr ); // 남은 일은 조립이 저장소 드레인으로 거둔다(예전과 같이 여기서 기다리지 않는다)
        _dependencies._pRouter = nullptr;
        _dependencies._pBus    = nullptr;
    }

    void ServerDirectoryLogic::update( UnixMilliseconds now )
    {
        _connectAdmission.setNow( now );
        if ( _store.hasStore() == false || _dependencies._pRouter == nullptr )
            return;
        for ( unique_ptr<ServerDirectoryReader>& reader : _listReader )
        {
            reader->update( now );
        }
        if ( _reloadJob.tryStart( now ) )
            startReload( now );
        markStatusIfChanged( now ); // 기간 경계(공지 시작과 끝, 점검 시작과 끝)는 다시 읽지 않아도 보이는 내용이 바뀐다
    }

    bool ServerDirectoryLogic::loadNow( UnixMilliseconds now, const Deadline& deadline )
    {
        _connectAdmission.setNow( now );
        if ( _store.hasStore() == false || _reloadJob.tryStart( now ) == false )
            return false;
        startReload( now );
        // 앞서 선 키트가 맡긴 일도 함께 거둔다. 완료는 틱과 같은 서비스 스레드(여기)에서 돈다
        return _dependencies._pStore->drain( deadline ) && _connectAdmission.isLoaded();
    }

    void ServerDirectoryLogic::startReload( UnixMilliseconds now )
    {
        _store.submit( []( IServiceStoreConnection& connection )
        { return ServerDirectoryStoreJobs::readTables( connection ); },
                       [this, now]( ServiceStoreRead<ServerDirectoryTables>& read )
        {
            _reloadJob.finish();
            if ( read.isOk() == false )
                return; // 저장소에 문제가 있으므로 이전 값을 두고 다음 주기에 다시 읽는다
            _listMaintenance = std::move( read._value._listMaintenance );
            _connectAdmission.replaceSpans( _listMaintenance );
            if ( read._value._bAnnouncementRead )
            {
                _listAnnouncement = std::move( read._value._listAnnouncement );
                VectorUtil::sort( _listAnnouncement, ServerDirectoryLogicInternal::AnnouncementOrder{} );
            }
            markStatusIfChanged( now );
        } );
    }

    void ServerDirectoryLogic::notifyChanged()
    {
        _reloadJob.request();
    }

    bool ServerDirectoryLogic::takeStatusChange()
    {
        const bool bChanged = _bStatusChanged == SW_TRUE;
        _bStatusChanged     = SW_FALSE;
        return bChanged;
    }

    uint64 ServerDirectoryLogic::computeVisibleHash( UnixMilliseconds now ) const
    {
        using Internal = ServerDirectoryLogicInternal;
        Hasher hasher;
        for ( const MaintenanceSpan& window : _listMaintenance )
        {
            if ( window.isActive( now ) == false )
                continue;
            Internal::addText( hasher, window._scope );
            Internal::addText( hasher, window._messageKey );
            hasher.add( static_cast<uint64>( window._start.count() ) );
            hasher.add( static_cast<uint64>( window._end.count() ) );
        }
        for ( const ServiceAnnouncement& announcement : _listAnnouncement )
        {
            if ( announcement.isActive( now ) == false )
                continue;
            hasher.add( announcement._announcementID );
            Internal::addText( hasher, announcement._text );
            hasher.add( static_cast<uint64>( static_cast<int64>( announcement._priority ) ) );
            hasher.add( static_cast<uint64>( announcement._start.count() ) );
            hasher.add( static_cast<uint64>( announcement._end.count() ) );
            hasher.add( static_cast<uint8>( announcement._bLiteralText ) );
        }
        return hasher.finish();
    }

    void ServerDirectoryLogic::markStatusIfChanged( UnixMilliseconds now )
    {
        const uint64 hash = computeVisibleHash( now );
        if ( hash == _lastVisibleHash )
            return;
        _lastVisibleHash = hash;
        _bStatusChanged  = SW_TRUE; // 바인딩이 takeStatusChange 로 확인해 모든 클라이언트에 알린다
        ++_statusRevision;
    }

    ServerDirectoryStatus ServerDirectoryLogic::makeStatus( UnixMilliseconds now ) const
    {
        ServerDirectoryStatus status;
        for ( const MaintenanceSpan& window : _listMaintenance )
        {
            if ( window.isActive( now ) == false )
                continue;
            if ( static_cast<int32>( status._listMaintenance.size() ) >= ServerDirectoryLimit::kMaxWindowCount )
            {
                SW_LOG_WARNING_ONCE_ID( "ServerDirectory.MaintenanceViewCut", "[ServerDirectory] 걸린 점검이 %#건을 넘어 클라이언트 상태에는 앞의 것만 싣습니다(차단은 모두 적용됩니다)",
                                        ServerDirectoryLimit::kMaxWindowCount );
                break;
            }
            status._listMaintenance.push_back( window.makeView() ); // 보이는 타입에는 허용 목록이 없다
        }
        for ( const ServiceAnnouncement& announcement : _listAnnouncement )
        {
            if ( announcement.isActive( now ) == false )
                continue;
            if ( static_cast<int32>( status._listAnnouncement.size() ) >= ServerDirectoryLimit::kMaxAnnouncementCount )
            {
                SW_LOG_WARNING_ONCE_ID( "ServerDirectory.AnnouncementViewCut", "[ServerDirectory] 게시 중인 공지가 %#건을 넘어 우선순위가 낮은 것은 클라이언트에 싣지 않습니다",
                                        ServerDirectoryLimit::kMaxAnnouncementCount );
                break;
            }
            status._listAnnouncement.push_back( announcement );
        }
        return status;
    }

    bool ServerDirectoryLogic::isBlockedByMaintenance( string_view type, AccountID accountID, UnixMilliseconds now, MaintenanceSpan* pOutSpan ) const
    {
        const MaintenanceSpan* pWindow = VectorUtil::findIf( _listMaintenance, [type, accountID, now]( const MaintenanceSpan& window )
        { return window.isBlocking( type, accountID, now ); } );
        if ( pWindow != nullptr && pOutSpan != nullptr )
            *pOutSpan = *pWindow;
        return pWindow != nullptr;
    }

    ServerDirectoryServiceResult ServerDirectoryLogic::assignServer( AccountID accountID, const ServerAssignmentRequest& request, UnixMilliseconds now, ServerAssignment& outAssignment )
    {
        outAssignment                  = ServerAssignment{};
        ServerDirectoryReader* pReader = findReader( request._type );
        if ( pReader == nullptr || ServerRecord::isValidName( request._region ) == false )
            return ServerDirectoryServiceResult::fail( ServerDirectoryProtocol::kUnknownTypeError );
        if ( request._seatCount < 1 || request._seatCount > _settings._maxAssignSeat )
            return ServerDirectoryServiceResult::fail( OnlineError::kInvalidRequest );
        MaintenanceSpan window;
        if ( isBlockedByMaintenance( request._type, accountID, now, &window ) )
        {
            outAssignment._result         = ServerDirectoryResult::Maintenance;
            outAssignment._maintenanceEnd = window._end;
            outAssignment._messageKey     = window._messageKey;
            return outAssignment._result;
        }
        // 막히지 않았는데 이 종류에 점검이 걸려 있다면 허용 계정이다. 이때는 점검 상태의 서버도 후보가 된다.
        const bool bAllowedDuringMaintenance = ContainerUtil::containsIf( _listMaintenance, [&request, now]( const MaintenanceSpan& active )
        { return active.isActive( now ) && active.isApplicableTo( request._type ); } );

        ServerDirectoryReader::SelectionQuery query;
        query._type                = request._type;
        query._region              = request._region;
        query._buildVersion        = request._buildVersion;
        query._seatCount           = request._seatCount;
        query._stale               = _settings._refresh._stale;
        query._bIncludeMaintenance = bAllowedDuringMaintenance ? SW_TRUE : SW_FALSE;
        ServerStatus picked;
        if ( pReader->pickServer( query, now, picked ) == false )
        {
            outAssignment._result = ServerDirectoryResult::NoServer;
            return outAssignment._result;
        }
        outAssignment._result   = ServerDirectoryResult::Ok;
        outAssignment._serverID = picked._descriptor._serverID;
        outAssignment._address  = picked._descriptor._address;
        outAssignment._port     = picked._descriptor.pickPort( accountID ); // 포트 샤딩 — 계정마다 정해진 샤드의 포트
        return outAssignment._result;
    }

    ServerDirectoryServiceResult ServerDirectoryLogic::listServers( string_view type, UnixMilliseconds now, vector<ServerListEntry>& outListEntry ) const
    {
        const ServerDirectoryReader* pReader = findReader( type );
        if ( pReader == nullptr )
            return ServerDirectoryServiceResult::fail( ServerDirectoryProtocol::kUnknownTypeError );
        for ( const ServerStatus& status : pReader->getSnapshot() )
        {
            const bool bStale = now - status._heartbeat > _settings._refresh._stale;
            if ( bStale || status._state == ServerState::Starting )
                continue;
            if ( static_cast<int32>( outListEntry.size() ) >= ServerDirectoryLimit::kMaxServerListCount )
            {
                SW_LOG_WARNING_ONCE_ID( "ServerDirectory.ServerListCut", "[ServerDirectory] '%#' 서버가 %#대를 넘어 목록에는 앞의 것만 싣습니다", type, ServerDirectoryLimit::kMaxServerListCount );
                break;
            }
            ServerListEntry& entry = outListEntry.emplace_back();
            entry._serverID        = status._descriptor._serverID;
            entry._region          = status._descriptor._region;
            entry._address         = status._descriptor._address;
            entry._port            = status._descriptor._port;
            entry._state           = status._state;
            const int32 capacity   = MathUtil::max( 1, status._descriptor._capacity );
            entry._fillPercent     = static_cast<uint8>( MathUtil::min( constant::ratio::kPercent<int32>,
                                                                        status._load * constant::ratio::kPercent<int32> / capacity ) );
        }
        return ServerDirectoryResult::Ok;
    }

    ServerDirectoryReader* ServerDirectoryLogic::findReader( string_view type ) const
    {
        return VectorUtil::findBy<&ServerDirectoryReader::getType>( _listReader, type );
    }

    void ServerDirectoryLogic::applyMaintenance( const MaintenanceSpan& window, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        using Internal = ServerDirectoryLogicInternal;
        if ( Internal::isValidSpan( window ) == false )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        ServiceAuditedWrite pendingJob;
        pendingJob._change.put( ServerDirectoryLogic::getMaintenanceTable(), window._scope, window );
        if ( pendingJob._change.isWellFormed() == false )
        {
            _writeQueue.rejectInvalid( requestTag ); // 표가 오류 로그를 남겼다
            return;
        }
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "sd/%#", window._scope );
        pendingJob.setOperatorAudit( instigator, "sd.maintenance.set", subject.view(), now, memo );
        submitWrite( std::move( pendingJob ), requestTag );
    }

    void ServerDirectoryLogic::clearMaintenance( string_view scope, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        if ( scope != MaintenanceSpan::kScopeAll && ServerRecord::isValidName( scope ) == false )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        ServiceAuditedWrite pendingJob;
        pendingJob._change.erase( ServerDirectoryLogic::getMaintenanceTable(), scope );
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "sd/%#", scope );
        pendingJob.setOperatorAudit( instigator, "sd.maintenance.clear", subject.view(), now, memo );
        submitWrite( std::move( pendingJob ), requestTag );
    }

    void ServerDirectoryLogic::applyAnnouncement( const ServiceAnnouncement& announcement, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag )
    {
        using Internal = ServerDirectoryLogicInternal;
        if ( Internal::isValidAnnouncement( announcement ) == false )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        // 읽기 상한에 닿은 표에 새 공지를 더하지 않는다. 끝이 없는 공지는 만료가 지우지 않아, 넘치면 공지 읽기가 계속 실패한다(고치기 · 지우기는 받는다)
        const bool bNew = VectorUtil::containsBy<&ServiceAnnouncement::_announcementID>( _listAnnouncement, announcement._announcementID ) == false;
        if ( bNew && static_cast<int32>( _listAnnouncement.size() ) >= Internal::kMaxAnnouncementRow )
        {
            _writeQueue.rejectInvalid( requestTag );
            return;
        }
        const string        announcementKey = ServiceKeyUtil::makeHex64( announcement._announcementID );
        ServiceAuditedWrite pendingJob;
        pendingJob._change.put( ServerDirectoryLogic::getAnnouncementTable(), announcementKey, announcement );
        if ( pendingJob._change.isWellFormed() == false )
        {
            _writeQueue.rejectInvalid( requestTag ); // 표가 오류 로그를 남겼다
            return;
        }
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "sd/notice/%#", announcementKey );
        pendingJob.setOperatorAudit( instigator, "sd.notice.post", subject.view(), now );
        pendingJob._auditEntry._after = announcement._text;
        submitWrite( std::move( pendingJob ), requestTag );
    }

    ServiceTTLRule ServerDirectoryLogic::makeAnnouncementTTLRule( Duration expireAfter )
    {
        // 표가 작아 색인 없이 커서로 훑는다(liveops_push 와 같다). 끝난 공지가 쌓여 읽기 상한을 넘으면 공지 읽기가 실패하므로 끝난 것을 지운다
        ServiceTTLRule rule;
        rule._table       = ServerDirectoryLogic::getAnnouncementTable();
        rule._expireAfter = expireAfter;
        rule._pfnReadTime = &ServerDirectoryLogicInternal::readAnnouncementEndMs;
        return rule;
    }

    ServiceTTLRule ServerDirectoryLogic::makeMaintenanceTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule; // 끝난 점검이 쌓여 읽기 상한(kMaxMaintenanceRowRead)을 넘으면 점검 읽기가 실패하므로 끝난 것을 지운다
        rule._table       = ServerDirectoryLogic::getMaintenanceTable();
        rule._expireAfter = expireAfter;
        rule._pfnReadTime = &ServerDirectoryLogicInternal::readMaintenanceEndMs;
        return rule;
    }

    void ServerDirectoryLogic::removeAnnouncement( uint64 announcementID, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag )
    {
        const string        announcementKey = ServiceKeyUtil::makeHex64( announcementID );
        ServiceAuditedWrite pendingJob;
        pendingJob._change.erase( ServerDirectoryLogic::getAnnouncementTable(), announcementKey );
        StringBuilder<constant::buffer::kMax128> subject;
        subject.appendFormat( "sd/notice/%#", announcementKey );
        pendingJob.setOperatorAudit( instigator, "sd.notice.remove", subject.view(), now );
        submitWrite( std::move( pendingJob ), requestTag );
    }

    void ServerDirectoryLogic::setMaintenance( const ServerDirectoryMaintenanceChange& change, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )
    {
        MaintenanceSpan window;
        window._listAllowedAccount = change._listAllowedAccount;
        window._scope              = change._scope;
        window._messageKey         = change._messageKey;
        window._start              = change._start;
        window._end                = change._end;
        applyMaintenance( window, instigator, memo, now, requestTag );
    }

    void ServerDirectoryLogic::postAnnouncement( const ServerDirectoryAnnouncementChange& change, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag )
    {
        ServiceAnnouncement announcement;
        announcement._text           = change._text;
        announcement._announcementID = change._announcementID;
        announcement._start          = change._start;
        announcement._end            = change._end;
        announcement._priority       = change._priority;
        announcement._bLiteralText   = change._bLiteralText;
        applyAnnouncement( announcement, instigator, now, requestTag );
    }

    void ServerDirectoryLogic::submitWrite( ServiceAuditedWrite&& pendingJob, uint64 requestTag )
    {
        _writeQueue.submit( _store, std::move( pendingJob ), requestTag, [this]
        {
            _reloadJob.request(); // 이 서버는 다음 tick 에 다시 읽고 알린다
            if ( _dependencies._pBus != nullptr )
                (void)ServerDirectoryLogic::kChangedTopic.publish( *_dependencies._pBus, ServerDirectoryChanged{} ); // 실패는 발행이 로그로 남겼다. 다른 서버는 주기로 다시 읽는다
        } );
    }

    const ServiceRecordTable<MaintenanceSpan>& ServerDirectoryLogic::getMaintenanceTable()
    {
        static const ServiceRecordTable<MaintenanceSpan> s_table{ "sd_maintenance" };
        return s_table;
    }

    const ServiceRecordTable<ServiceAnnouncement>& ServerDirectoryLogic::getAnnouncementTable()
    {
        static const ServiceRecordTable<ServiceAnnouncement> s_table{ "sd_notice" };
        return s_table;
    }
} // namespace sw
