#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServerDirectoryReader.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        struct ServerDirectoryReaderInternal
        {
            static constexpr int64 kFillScale = 1024; ///< 찬 비율의 고정 소수 눈금(정수 비교 — 부동소수 동률 흔들림 없음)
        };
    } // namespace

    ServerDirectoryReader::ServerDirectoryReader()
        : _listSnapshot{}
        , _listBuilding{}
        , _mapServerToReserved{}
        , _type{}
        , _pRouter{ nullptr }
        , _refreshPeriod{} // `initialize` 가 서버 설정 값으로 정한다
        , _seatReservationTTL{}
        , _lastRefreshStart{}
        , _snapshotRevision{ 0 }
        , _startedReadCount{ 0 }
        , _snapshotReadNumber{ 0 }
        , _refreshCount{}
        , _outstandingCount{ 0 }
        , _bRefreshRequested{ SW_TRUE }
    {
    }

    ServerDirectoryReader::~ServerDirectoryReader()
    {
        shutdown();
    }

    void ServerDirectoryReader::initialize( CacheStoreRouter* pRouter, string_view type, Duration refreshPeriod, Duration seatReservationTTL )
    {
        SW_ASSERT( seatReservationTTL > Duration::zero() ); // 서버 설정의 필수 칸이다 — 0 이면 예약이 바로 사라져 서버 사이에서 넘친다
        _seatReservationTTL = seatReservationTTL;
        _pRouter            = pRouter;
        _replyOwner         = pRouter != nullptr ? pRouter->createReplySubscription() : Subscription{};
        _type               = string( type );
        _refreshPeriod      = refreshPeriod;
        _bRefreshRequested  = SW_TRUE;
    }

    void ServerDirectoryReader::shutdown()
    {
        _replyOwner.reset(); // 라우터가 이 객체보다 오래 산다 — 기다리던 답이 사라진 객체를 부르지 않게 지운다
        _pRouter          = nullptr;
        _outstandingCount = 0;
        _listSnapshot.clear();
        _listBuilding.clear();
        _mapServerToReserved.clear();
    }

    void ServerDirectoryReader::update( UnixMilliseconds now )
    {
        if ( _pRouter == nullptr || _outstandingCount > 0 )
            return;
        if ( _bRefreshRequested == SW_FALSE && ServicePeriodicJob::isPeriodDue( now, _lastRefreshStart + _refreshPeriod, _refreshPeriod ) == false )
            return;
        startRefresh( now );
    }

    uint32 ServerDirectoryReader::requestRefresh()
    {
        _bRefreshRequested = SW_TRUE;
        return _startedReadCount + 1; // 읽는 중이든 아니든 다음에 시작할 읽기다
    }

    void ServerDirectoryReader::startRefresh( UnixMilliseconds now )
    {
        _bRefreshRequested = SW_FALSE;
        _lastRefreshStart  = now;
        ++_startedReadCount;
        _listBuilding.clear();
        _mapServerToReserved.clear();
        _outstandingCount = 1;
        _pRouter->submit( CacheRequest::makeScoreRange( ServerRecord::IndexKey{ _type }.view(), 0, kMaxServerCount ), _replyOwner, [this]( const CacheReply& reply )
        { onIndexReply( reply ); } );
    }

    void ServerDirectoryReader::onIndexReply( const CacheReply& reply )
    {
        --_outstandingCount;
        if ( reply._result != ServiceStoreResult::Ok || _pRouter == nullptr )
        {
            // 색인을 못 읽었다(캐시가 아프다) — 옛 스냅숏을 그대로 두고 다음 주기에 다시.
            _listBuilding.clear();
            _refreshCount.add();
            return;
        }
        vector<uint64> listServerID;
        for ( const CacheReply::ScoredMember& member : reply._listMember )
        {
            uint64 serverID = 0;
            if ( ServerRecord::parseMember( member._member, serverID ) == false )
                continue;
            listServerID.push_back( serverID );
        }
        _outstandingCount += static_cast<int32>( listServerID.size() ) * 2; // 먼저 다 세 둔다 — 맡기지 못한 요청은 그 자리에서 끝난다
        for ( const uint64 serverID : listServerID )
        {
            _pRouter->submit( CacheRequest::makeGet( ServerRecord::RecordKey{ serverID }.view() ), _replyOwner, [this, serverID]( const CacheReply& recordReply )
            { onRecordReply( serverID, recordReply ); } );
            _pRouter->submit( CacheRequest::makeGet( ServerRecord::SeatKey{ serverID }.view() ), _replyOwner, [this, serverID]( const CacheReply& seatReply )
            { onSeatReply( serverID, seatReply ); } );
        }
        if ( listServerID.empty() )
            finishRefresh();
    }

    void ServerDirectoryReader::onRecordReply( uint64 serverID, const CacheReply& reply )
    {
        --_outstandingCount;
        const bool bServerRecordExpired = reply._result == ServiceStoreResult::NotFound && serverID != 0 && _pRouter != nullptr;
        if ( reply._result == ServiceStoreResult::Ok )
        {
            ServerStatus status;
            if ( ServerRegistration::decode( reply, status ) && status._descriptor._serverID == serverID )
                _listBuilding.push_back( std::move( status ) );
        }
        else if ( bServerRecordExpired )
        {
            // 기록이 시한으로 사라졌다 — 서버가 죽었다. 색인의 낡은 멤버를 지운다(어느 읽는 쪽이 지워도 같다).
            _pRouter->submit( CacheRequest::makeScoreRemove( ServerRecord::IndexKey{ _type }.view(), ServerRecord::makeMember( serverID ) ) );
        }
        if ( _outstandingCount == 0 )
            finishRefresh();
    }

    void ServerDirectoryReader::onSeatReply( uint64 serverID, const CacheReply& reply )
    {
        --_outstandingCount;
        int64      reserved = 0;
        const bool bRead    = CacheValue::readCounter( reply, reserved );
        if ( bRead && reserved > 0 ) // 확정이 창을 넘겨 음수가 될 수 있다 — 0 으로 본다
            _mapServerToReserved[serverID] = static_cast<int32>( reserved );
        if ( _outstandingCount == 0 )
            finishRefresh();
    }

    void ServerDirectoryReader::finishRefresh()
    {
        for ( ServerStatus& status : _listBuilding )
        {
            const auto reservedIt = _mapServerToReserved.find( status._descriptor._serverID );
            if ( reservedIt != _mapServerToReserved.end() )
                status._load += reservedIt->second; // 다른 배정 서버가 잡아 둔 좌석이다
        }
        _listSnapshot.swap( _listBuilding ); // 색인을 읽었으면 빈 목록도 맞다(서버가 모두 죽었다)
        _listBuilding.clear();
        _mapServerToReserved.clear();
        ++_snapshotRevision;
        _snapshotReadNumber = _startedReadCount;
        _refreshCount.add();
    }

    bool ServerDirectoryReader::pickServer( const SelectionQuery& query, UnixMilliseconds now, ServerStatus& outStatus )
    {
        int32 index = constant::invalid_index::kInt32;
        if ( SelectionQuery::pickServer( _listSnapshot, query, now, index ) == false )
            return false;
        ServerStatus& picked = _listSnapshot[static_cast<size_t>( index )];
        picked._load += query._seatCount;
        if ( _pRouter != nullptr && query._seatCount > 0 ) // 다른 배정 서버가 다음 읽기에서 본다
            _pRouter->submit( CacheRequest::makeIncrement( ServerRecord::SeatKey{ picked._descriptor._serverID }.view(), query._seatCount, _seatReservationTTL ) );
        outStatus = picked;
        return true;
    }

    bool ServerDirectoryReader::SelectionQuery::isCandidate( const ServerStatus& status, const SelectionQuery& query, UnixMilliseconds now )
    {
        const ServerDescriptor& descriptor  = status._descriptor;
        const bool              bMaintained = query._bIncludeMaintenance == SW_TRUE && status._state == ServerState::Maintenance;
        const bool              bOpen       = status._state == ServerState::Open || bMaintained;
        if ( bOpen == false || descriptor._type != query._type )
            return false;
        if ( query._buildVersion != 0 && descriptor._buildVersion != query._buildVersion )
            return false;
        if ( now - status._heartbeat > query._stale )
            return false;
        return descriptor._capacity > 0 && status._load + query._seatCount <= descriptor._capacity;
    }

    bool ServerDirectoryReader::SelectionQuery::pickServer( const vector<ServerStatus>& listStatus, const SelectionQuery& query, UnixMilliseconds now, int32& outIndex )
    {
        int32 bestIndex       = constant::invalid_index::kInt32;
        bool  bBestSameRegion = false;
        int64 bestFill        = 0;
        for ( int32 index = 0; index < static_cast<int32>( listStatus.size() ); ++index )
        {
            const ServerStatus& status = listStatus[static_cast<size_t>( index )];
            if ( isCandidate( status, query, now ) == false )
                continue;
            const bool bSameRegion = status._descriptor._region == query._region;
            if ( bSameRegion == false && query._bAllowOtherRegion == SW_FALSE )
                continue;
            const int64 fill    = static_cast<int64>( status._load ) * ServerDirectoryReaderInternal::kFillScale / status._descriptor._capacity;
            bool        bBetter = bestIndex < 0;
            if ( bBetter == false && bSameRegion != bBestSameRegion )
                bBetter = bSameRegion;
            else if ( bBetter == false && fill != bestFill )
                bBetter = fill < bestFill;
            else if ( bBetter == false )
                bBetter = status._descriptor._serverID < listStatus[static_cast<size_t>( bestIndex )]._descriptor._serverID;
            if ( bBetter )
            {
                bestIndex       = index;
                bBestSameRegion = bSameRegion;
                bestFill        = fill;
            }
        }
        outIndex = bestIndex;
        return bestIndex >= 0;
    }
} // namespace sw
