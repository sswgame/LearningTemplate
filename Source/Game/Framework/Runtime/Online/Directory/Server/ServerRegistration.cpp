#include "pch.h"

#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    bool ServerRegistration::tryMakeValue( const ServerStatus& status, CacheValue& outValue )
    {
        return CacheRecordTable<ServerStatus>{}.tryMakeValue( status, outValue );
    }

    bool ServerRegistration::decode( const CacheReply& reply, ServerStatus& outStatus )
    {
        ServerStatus status;
        const bool   bReadable = CacheRecordTable<ServerStatus>{}.decode( reply, status ) && status._state != ServerState::Count;
        if ( bReadable == false || ServerDescriptor::isValidPortRange( status._descriptor._port, status._descriptor._portCount ) == false )
            return false;
        outStatus = std::move( status );
        return true;
    }

    ServerRegistration::ServerRegistration()
        : _status{}
        , _pRouter{ nullptr }
        , _replyOwner{}
        , _lastWrittenMs{ 0 }
        , _bDirty{ SW_TRUE }
    {
    }

    bool ServerRegistration::initialize( CacheStoreRouter* pRouter, const ServerDescriptor& descriptor )
    {
        const bool bNamesOk   = ServerRecord::isValidName( descriptor._type ) && ServerRecord::isValidName( descriptor._region );
        const bool bAddressOk = descriptor._address.size() <= static_cast<size_t>( ServerRecord::kMaxAddressSize );
        // 읽는 쪽(`decode`)과 같은 규칙이다. 밖이면 모든 읽는 쪽이 기록을 거절해 서버가 목록에서 조용히 빠진다.
        const bool bPortsOk           = ServerDescriptor::isValidPortRange( descriptor._port, descriptor._portCount );
        const bool bInvalidDescriptor = pRouter == nullptr || descriptor._serverID == 0 || bNamesOk == false || bAddressOk == false || bPortsOk == false;
        if ( bInvalidDescriptor )
        {
            SW_LOG_ERROR_ID( "ServerRegistration.InvalidDescriptor", "ServerRegistration: invalid descriptor (type '%#', region '%#', id %#, ports %# x %#)", descriptor._type.c_str(),
                             descriptor._region.c_str(), descriptor._serverID, descriptor._port, descriptor._portCount );
            return false;
        }
        _pRouter            = pRouter;
        _replyOwner         = pRouter->createReplySubscription();
        _status._descriptor = descriptor;
        _status._state      = ServerState::Starting;
        _status._load       = 0;
        _bDirty             = SW_TRUE;
        return true;
    }

    void ServerRegistration::shutdown()
    {
        if ( _pRouter == nullptr )
            return;
        const ServerDescriptor& descriptor = _status._descriptor;
        _pRouter->submit( CacheRequest::makeErase( ServerRecord::RecordKey{ descriptor._serverID }.view() ) );
        _pRouter->submit( CacheRequest::makeScoreRemove( ServerRecord::IndexKey{ descriptor._type }.view(), ServerRecord::makeMember( descriptor._serverID ) ) );
        _replyOwner.reset(); // 라우터가 이 객체보다 오래 살 수 있다 — 기다리던 확정 답이 사라진 객체를 부르지 않게 지운다
        _pRouter = nullptr;
    }

    void ServerRegistration::update( UnixMilliseconds now )
    {
        if ( _pRouter == nullptr )
            return;
        if ( _bDirty == SW_FALSE && now < _lastWrittenMs + kHeartbeatPeriod )
            return;
        writeRecord( now );
    }

    void ServerRegistration::setState( ServerState state )
    {
        if ( _status._state == state )
            return;
        _status._state = state;
        _bDirty        = SW_TRUE;
    }

    void ServerRegistration::confirmSeats( int32 seatCount )
    {
        if ( _pRouter == nullptr || seatCount <= 0 )
            return;
        _pRouter->submit( CacheRequest::makeDecrementClamped( ServerRecord::SeatKey{ _status._descriptor._serverID }.view(), seatCount ), _replyOwner,
                          [this, seatCount]( const CacheReply& reply )
        {
            if ( reply._result == ServiceStoreResult::Conflict ) // 그 사이 다른 배정 서버가 셈을 바꿨다 — 바뀐 셈에서 다시 뺀다
                confirmSeats( seatCount );
        } );
    }

    void ServerRegistration::setLoad( int32 load )
    {
        if ( _status._load == load )
            return;
        _status._load = load;
        _bDirty       = SW_TRUE; // 바뀌는 대로 쓴다 — 쓰기 빈도가 문제면(부하 봇 숫자) 하트비트에만 싣는다
    }

    void ServerRegistration::setCapacity( int32 capacity )
    {
        if ( _status._descriptor._capacity == capacity )
            return;
        _status._descriptor._capacity = capacity;
        _bDirty                       = SW_TRUE;
    }

    void ServerRegistration::writeRecord( UnixMilliseconds now )
    {
        _status._heartbeat                 = now;
        const ServerDescriptor& descriptor = _status._descriptor;
        CacheValue              value;
        if ( tryMakeValue( _status, value ) )
            _pRouter->submit( CacheRequest::makeSet( ServerRecord::RecordKey{ descriptor._serverID }.view(), std::move( value ), kRecordTTL ) );
        _pRouter->submit( CacheRequest::makeScoreSet( ServerRecord::IndexKey{ descriptor._type }.view(), ServerRecord::makeMember( descriptor._serverID ),
                                                      now.toSeconds() ) );
        _lastWrittenMs = now;
        _bDirty        = SW_FALSE;
    }
} // namespace sw
