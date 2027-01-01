#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationIntentCodec.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include <algorithm>

namespace sw
{
    ReplicationClient::ReplicationClient( const NetObjectTypeSet& acceptedTypes )
        : _listSnapshot{}
        , _decodeScratch{}
        , _inputWindow{}
        , _settings{}
        , _pHost{ nullptr }
        , _pWorldClock{ nullptr }
        , _renderClock{}
        , _stride{ 1 }
        , _messageWriter{}
        , _intentWriter{}
        , _acceptedTypes{ acceptedTypes }
        , _bracket{}
        , _largeState{}
    {
    }

    bool ReplicationClient::initialize( INetPeers* pHost, NetClock& worldClock, const ReplicationClientDesc& settings )
    {
        // 실패하면 호스트 없는 클라이언트로 남기고 지난 설정을 그대로 둔다. 값을 범위 안으로 맞춰 돌지 않는다.
        _pHost = nullptr;
        if ( ConfigRangeUtil::validateRanges( settings, "ReplicationClient" ) == false )
            return false;
        const float32          tickIntervalSeconds = settings._netTickInterval.toSecondsFloat32();
        const optional<uint32> stride              = NetClock::computeStride( settings._netTickInterval );
        if ( stride.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReplicationClient.ReplicationClientTickInterval", "ReplicationClient: refused to start - tick interval %# s is not a multiple of the server tick (%# s)", tickIntervalSeconds, NetClock::kTickStep );
            return false;
        }
        _pHost       = pHost;
        _settings    = settings;
        _pWorldClock = &worldClock;
        _stride      = *stride;
        NetRenderClock::Desc clockSettings;
        clockSettings._stride             = _stride;
        clockSettings._interpolationDelay = settings._interpolationDelay;
        clockSettings._sampleInterval     = settings._netTickInterval; // 스냅샷은 그 틱마다 온다
        _renderClock.initialize( clockSettings );

        _listSnapshot.initialize( settings._historySize ); // 범위(4 이상)는 위에서 봤다
        _inputWindow.initialize( NetClientServerMessage::kMaxInputCount, NetClientServerMessage::kInputFormat );
        resetHistory();
        return true;
    }

    void ReplicationClient::resetHistory()
    {
        _listSnapshot.reset();             // 스냅샷 버퍼는 그대로 남아 다음 연결이 재사용한다
        _inputWindow.reset();              // 새 서버이므로 이전 확인은 이 연결의 것이 아니다
        _largeState = NetLargeStateBody{}; // 순번은 월드마다 처음부터 오른다
        _renderClock.reset();              // 새 서버의 틱은 이전 서버보다 작을 수 있으므로 첫 스냅샷에서 다시 맞춘다(월드의 시계는 라우터가 되돌린다)
        _bracket = computeBracket();
    }

    void ReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        resetHistory();
    }

    const NetSnapshot* ReplicationClient::getLatest() const
    {
        return _listSnapshot.hasNewest() ? _listSnapshot.find( _listSnapshot.getNewest() ) : nullptr;
    }

    const NetOwnerState* ReplicationClient::findOwnerState() const
    {
        const NetSnapshot* pLatest = getLatest();
        return pLatest != nullptr && pLatest->_ownerState._bPresent ? &pLatest->_ownerState : nullptr;
    }

    NetHandleResult ReplicationClient::receive( NetMessageKey<NetClientServerSnapshotMessage>, const NetMessageContext& /*context*/, const NetSnapshotBody& body )
    {
        // 클라이언트가 받는 쪽이므로 상대는 서버 하나뿐이다
        const uint32 tick = body._tick;
        if ( _listSnapshot.hasNewest() && tick <= _listSnapshot.getNewest() )
            return NetHandleResult::Handled; // 늦게 도착한 오래된 스냅샷이다
        // 기준 없는 본문이 다 싣지 못한 것이면(확인이 끊겨 서버가 기준을 잃었고 예산이 모자랐다) 가장 새 스냅샷을 넘겨 그 복제 객체를 이어 둔다(`NetSnapshot::readDelta`).
        const NetSnapshot* pBaseline = nullptr;
        if ( body._bHasBaseline )
            pBaseline = _listSnapshot.find( body._baselineTick );
        else if ( body._bComplete == false )
            pBaseline = getLatest();
        const NetSnapshot::ReadResult readResult = NetSnapshot::readDelta( body, pBaseline, _acceptedTypes, _decodeScratch, &_largeState );
        if ( readResult == NetSnapshot::ReadResult::Malformed )
            return NetHandleResult::Malformed; // 기준과 맞지 않는 조각 · 모르는 타입 번호
        if ( readResult == NetSnapshot::ReadResult::BaselineMissing )
            return NetHandleResult::Handled;                               // 기준을 이미 잃은 델타다. 형식은 맞으므로 손상된 메시지로 세지 않는다
        _inputWindow.acknowledge( _decodeScratch._firstMissingInputTick ); // 서버가 빈틈없이 받은 다음 틱이다. 그 이전 입력은 다시 싣지 않는다
        std::swap( _listSnapshot.claim( tick ), _decodeScratch );          // 가장 새 틱도 이 스냅샷이 된다. 밀려난 이전 스냅샷의 버퍼는 다음 복원에 재사용한다
        _pWorldClock->observe( tick * _stride );
        _renderClock.observeSample( tick );
        _bracket = computeBracket(); // 링 버퍼 슬롯이 바뀌었다 — 찾아 둔 구간의 포인터가 밀려난 스냅샷을 가리킬 수 있다
        NetSnapshotAckBody ack;
        ack._tick               = tick;
        ack._largeStateSequence = _largeState._sequence;
        if ( _pHost != nullptr && _messageWriter.writeMessage<NetClientServerMessage::Table, NetClientServerSnapshotAckMessage>( ack ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::connection( 0 ) ); // 서술자의 채널(순서 있는 비신뢰 — 옛 확인은 새 확인이 덮는다)
        return NetHandleResult::Handled;
    }

    NetHandleResult ReplicationClient::receive( NetMessageKey<NetClientServerLargeStateMessage>, const NetMessageContext& /*context*/, const NetLargeStateBody& body )
    {
        // 스냅샷이 id 로 이분 탐색하므로 차례를 믿지 않고 본다. 같은 id 가 둘인 묶음도 여기서 걸린다.
        const bool bUnordered = std::adjacent_find( body._listNetObject.begin(), body._listNetObject.end(), []( const NetSnapshotObjectBody& lhs, const NetSnapshotObjectBody& rhs )
        { return lhs._netObjectID >= rhs._netObjectID; } ) != body._listNetObject.end();
        // 스냅샷에 바로 실린 상태는 메시지 하나 안이라 늘 상한 안이다(`NetSendThrottleSettings::kMinObjectStateLimit`) — 통째 상태의 상한은 여기서만 본다.
        const bool bTooLarge = ContainerUtil::containsIf( body._listNetObject, []( const NetSnapshotObjectBody& netObject )
        { return NetStateDelta::isOverStateLimit( netObject._state.size() ); } );
        const bool bBroken   = bUnordered || bTooLarge;
        if ( body._sequence == 0 || bBroken )
            return NetHandleResult::Malformed;
        _largeState = body;
        return NetHandleResult::Handled;
    }

    void ReplicationClient::onPollFinished()
    {
        if ( _pWorldClock != nullptr )
            _renderClock.follow( *_pWorldClock );
        _bracket = computeBracket(); // 화면 시각은 여기서만 움직인다(프레임 안에서는 그대로다)
    }

    void ReplicationClient::findBracket( const NetSnapshot*& pOutFrom, const NetSnapshot*& pOutTo, NetSampleRatio& outRatio ) const
    {
        // 읽기만 한다 — 구간은 입력(스냅샷 · 화면 시각)이 바뀌는 게임 스레드 자리에서 미리 찾아 둔다. 복제 객체를 읽는 쪽이 여럿이어도(병렬 틱) 쓰지 않는다.
        pOutFrom = _bracket._pFrom;
        pOutTo   = _bracket._pTo;
        outRatio = _bracket._ratio;
    }

    ReplicationClient::Bracket ReplicationClient::computeBracket() const
    {
        Bracket             bracket;
        const NetSnapshot*& pOutFrom = bracket._pFrom;
        const NetSnapshot*& pOutTo   = bracket._pTo;
        if ( _listSnapshot.hasNewest() == false )
            return bracket;
        const float64 renderTick = getRenderTick();
        // 렌더 틱 이하의 가장 새 스냅샷과, 렌더 틱보다 큰 가장 오래된 스냅샷을 찾는다. 링 버퍼가 보관하는 틱 범위 안에서만 찾는다.
        const uint32 oldestTick = _listSnapshot.computeOldest();
        for ( uint32 tick = _listSnapshot.getNewest() + 1u; tick-- > oldestTick; )
        {
            const NetSnapshot* pSnapshot = _listSnapshot.find( tick );
            if ( pSnapshot == nullptr )
                continue;
            if ( static_cast<float64>( tick ) <= renderTick )
            {
                pOutFrom = pSnapshot;
                break;
            }
            pOutTo = pSnapshot;
        }
        if ( pOutFrom == nullptr )
        {
            pOutFrom = pOutTo; // 렌더 시각이 가진 스냅샷보다 앞서 있으므로 가장 오래된 것을 쓴다
            return bracket;
        }
        if ( pOutTo == nullptr )
        {
            pOutTo = pOutFrom; // 새 스냅샷이 늦으므로 마지막 것에서 멈춘다. 외삽하지 않는다
            return bracket;
        }
        bracket._ratio = NetSampleRatio::make( pOutFrom->_tick, pOutTo->_tick, renderTick );
        return bracket;
    }

    bool ReplicationClient::tryGetSample( uint32 netObjectID, NetObjectTypeID typeID, const NetObjectState*& pOutFrom, const NetObjectState*& pOutTo, NetSampleRatio& outRatio ) const
    {
        const NetSnapshot* pFrom = nullptr;
        const NetSnapshot* pTo   = nullptr;
        findBracket( pFrom, pTo, outRatio );
        pOutFrom = pFrom != nullptr ? pFrom->findNetObject( netObjectID ) : nullptr;
        pOutTo   = pTo != nullptr ? pTo->findNetObject( netObjectID ) : nullptr;
        // 같은 번호를 다른 종류가 다시 쓰면 앞의 것이 사라지고 새것이 생긴 것이다.
        if ( pOutFrom != nullptr && pOutFrom->_typeID != typeID )
            pOutFrom = nullptr;
        if ( pOutTo != nullptr && pOutTo->_typeID != typeID )
            pOutTo = nullptr;
        if ( outRatio.isPresent( pOutFrom != nullptr, pOutTo != nullptr ) == false )
            return false;
        if ( pOutFrom != nullptr && pOutTo != nullptr )
            return true;
        // 사라지는 중이거나 막 생겼다 — 있는 쪽 하나 그대로다.
        pOutFrom = pOutFrom != nullptr ? pOutFrom : pOutTo;
        pOutTo   = pOutFrom;
        outRatio = NetSampleRatio::makeHeld();
        return true;
    }

    void ReplicationClient::collectVisibleNetObjects( vector<uint32>& outListNetObject ) const
    {
        outListNetObject.clear();
        const NetSnapshot* pFrom = nullptr;
        const NetSnapshot* pTo   = nullptr;
        NetSampleRatio     ratio = NetSampleRatio::makeHeld();
        findBracket( pFrom, pTo, ratio );
        if ( pFrom == nullptr )
            return;
        for ( const NetObjectState& netObject : pFrom->_listNetObject )
        {
            outListNetObject.push_back( netObject._netObjectID );
        }
    }

    bool ReplicationClient::sendInput( uint32 tick, span<const uint8> listInput )
    {
        if ( static_cast<int32>( listInput.size() ) > NetClientServerMessage::kMaxInputBytes )
        {
            SW_LOG_WARNING_ID( "ReplicationClient.ReplicationClientInputTickBytes", "ReplicationClient: input for tick %# has %# bytes, more than the limit %# - not sent", tick, static_cast<int32>( listInput.size() ),
                               NetClientServerMessage::kMaxInputBytes );
            return false;
        }
        // 틱이 건너뛰면 그 틱부터 다시 쌓고, 틱이 줄면(새 게임 판) 확인까지 비우고 다시 쌓는다. 같은 틱이면 처음 값이 남고 지금 창만 다시 보낸다.
        (void)_inputWindow.tryAppend( tick, listInput.data(), static_cast<int32>( listInput.size() ) );
        if ( _pHost == nullptr )
            return true;
        if ( _messageWriter.writeMessage<NetClientServerMessage::Table, NetClientServerInputMessage>( NetInputBody::make( _inputWindow ) ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::connection( 0 ) );
        return true;
    }

    bool ReplicationClient::sendIntent( uint32 tick, const ControlIntent& intent, vector_reference<const MeleeHitClaim> listClaim, uint32 pawnNetObjectID )
    {
        if ( static_cast<int32>( listClaim.size() ) > NetClientServerMessage::kMaxClaimsPerIntent )
        {
            SW_LOG_ERROR_ID( "ReplicationClient.ReplicationClientTooManyClaims", "ReplicationClient: %# melee claims for tick %#, more than the limit %# - not sent", static_cast<int32>( listClaim.size() ), tick,
                             NetClientServerMessage::kMaxClaimsPerIntent );
            return false;
        }
        _intentWriter.clear();
        if ( ReplicationIntentCodec::write( _intentWriter, intent, listClaim, pawnNetObjectID ) == false )
        {
            SW_LOG_ERROR_ID( "ReplicationClient.ReplicationClientControlIntentTick", "ReplicationClient: control intent for tick %# could not be written - not sent", tick );
            return false;
        }
        // 쓴 바이트를 그대로 넘긴다 — 틱마다 사본 벡터를 만들지 않는다(입력 창이 제 저장소로 베낀다).
        return sendInput( tick, span<const uint8>{ _intentWriter.getBytes().data(), static_cast<size_t>( _intentWriter.getByteCount() ) } );
    }
} // namespace sw
