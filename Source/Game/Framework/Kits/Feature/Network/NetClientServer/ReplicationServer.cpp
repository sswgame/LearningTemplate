#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationIntentCodec.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetSendBudget.h"

#include <algorithm>

namespace sw
{
    // 늦은 참가는 그 연결의 기준선을 비우는 것이다(`onPeerEnteredWorld`). 앞 월드의 메시지는 라우터가 세대 바이트로 버린다. 다섯 복제 서버가 같은 규칙을 쓴다(`NetLiveItemList` 머리말).
    static_assert( NetClientServerMessage::Table::kWorldScoped, "late join rides world enter/leave and the router drops old-world messages by the world generation byte - the table must be world scoped" );

    ReplicationServer::ReplicationServer()
        : _clientTable{}
        , _world{}
        , _listPendingNetObject{}
        , _settings{}
        , _pHost{ nullptr }
        , _pPolicy{ nullptr }
        , _defaultPolicy{}
        , _parallel{}
        , _snapshotScratch{}
        , _listAwakeIndex{}
        , _listAllIndex{}
        , _listWokenScratch{}
        , _listConnectionScratch{}
        , _listClientScratch{}
        , _pendingNetObjectCount{ 0 }
        , _lastRevision{ 0 }
        , _oversizedNetObjectCount{ 0 }
        , _pRangeConnection{ nullptr }
        , _ppRangeClient{ nullptr }
    {
    }

    void IReplicationPolicy::collectRelevantNetObjects( int32 connectionID, const vector<NetObjectState>& listWorldNetObject, const vector<uint32>& listCandidate,
                                                        vector<NetRelevantObject>& outList ) const
    {
        outList.clear();
        for ( const uint32 worldIndex : listCandidate )
        {
            float32 priority{ 0.0f };
            if ( evaluateNetObject( connectionID, listWorldNetObject[worldIndex], priority ) )
                outList.push_back( NetRelevantObject{ worldIndex, priority } );
        }
    }

    bool ReplicationServer::initialize( INetPeers* pHost, const ReplicationServerDesc& settings, IReplicationPolicy* pPolicy )
    {
        // 실패하면 호스트 없는 서버로 남기고 지난 설정을 그대로 둔다. 값을 범위 안으로 맞춰 돌지 않는다.
        _pHost = nullptr;
        if ( ConfigRangeUtil::validateRanges( settings, "ReplicationServer" ) == false )
            return false;
        _pHost    = pHost;
        _settings = settings;
        _pPolicy  = pPolicy != nullptr ? pPolicy : &_defaultPolicy;
        _clientTable.clear();
        _world = NetSnapshot{};
        _listPendingNetObject.clear();
        _pendingNetObjectCount = 0;
        _lastRevision          = 0;
        return true;
    }

    ReplicationServer::ClientState& ReplicationServer::getOrCreateClient( int32 connectionID )
    {
        ClientState* const pClient = _clientTable.getOrCreate( connectionID, [this]( ClientState& client )
        {
            client._listSent.initialize( _settings._historySize ); // 범위(2 이상 · 1 이상)는 `initialize` 가 봤다
            client._input.initialize( _settings._inputBufferSize, NetClientServerMessage::kInputFormat, NetInputWindowMode::FollowNewest );
        } );
        SW_ASSERT( pClient != nullptr ); // 연결 번호는 엔드포인트 슬롯이라 음수가 오지 않는다
        return *pClient;
    }

    void ReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _clientTable.reset( connectionID ); // 처음부터 — 그 연결의 앞 월드에서 확인한 기준선을 잇지 않는다
    }

    void ReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        _clientTable.reset( connectionID );
    }

    void ReplicationServer::beginTick( uint32 tick )
    {
        _world._tick           = tick;
        _pendingNetObjectCount = 0; // 항목은 지우지 않는다. `setNetObject` 가 덮어쓰고 `endTick` 이 남는 항목을 자르므로 버퍼 용량을 재사용한다
    }

    void ReplicationServer::setNetObject( uint32 netObjectID, NetObjectTypeID typeID, const vector<uint8>& buffer )
    {
        if ( static_cast<int32>( buffer.size() ) > NetSnapshot::kMaxNetObjectBytes )
        {
            // 월드에는 넣는다. 빼면 클라이언트에서 복제 객체가 사라지기 때문이다. 델타가 싣지 않으므로 클라이언트는 마지막으로 받은 상태를 유지한다.
            if ( _oversizedNetObjectCount == 0 )
            {
                SW_LOG_ERROR_ID( "ReplicationServer.ReplicationServerNetObjectStateBytes", "ReplicationServer: entity %# has %# state bytes, more than the snapshot limit %# - it is not replicated (a state schema defect: shrink or quantize the state; further ones are only counted)",
                                 netObjectID, static_cast<int32>( buffer.size() ), NetSnapshot::kMaxNetObjectBytes );
            }
            ++_oversizedNetObjectCount;
        }
        if ( _pendingNetObjectCount == _listPendingNetObject.size() )
            _listPendingNetObject.emplace_back( NetObjectState{ {}, netObjectID, typeID } );
        NetObjectState& netObject = _listPendingNetObject[_pendingNetObjectCount++];
        netObject._netObjectID    = netObjectID;
        netObject._typeID         = typeID;
        netObject._buffer         = buffer; // 복사 대입으로 항목의 용량을 재사용한다
    }

    void ReplicationServer::endTick()
    {
        // 남는 꼬리만 자른다. `resize` 는 기본 생성을 요구하는데 `NetObjectState` 는 타입 번호 없이 만들 수 없다.
        _listPendingNetObject.erase( _listPendingNetObject.begin() + static_cast<ptrdiff_t>( _pendingNetObjectCount ), _listPendingNetObject.end() );
        VectorUtil::sort( _listPendingNetObject, Ascending<&NetObjectState::_netObjectID>{} );
        // 같은 id 를 두 번 넣은 틱은 게임의 결함이다. 둘 다 두면 스냅샷 델타가 한 id 에 두 상태를 싣고, 클라이언트는 어느 쪽인지 모른 채 받는다(정렬이 안정하지 않아 틱마다 바뀐다).
        const size_t uniqueCount = static_cast<size_t>( std::unique( _listPendingNetObject.begin(), _listPendingNetObject.end(), []( const NetObjectState& lhs, const NetObjectState& rhs )
        { return lhs._netObjectID == rhs._netObjectID; } ) -
                                                        _listPendingNetObject.begin() );
        if ( uniqueCount != _listPendingNetObject.size() )
        {
            SW_LOG_ERROR_ID( "ReplicationServer.DuplicateNetObject", "ReplicationServer: tick %# set %# replicated object(s) more than once - only one state per id is replicated", _world._tick,
                             _listPendingNetObject.size() - uniqueCount );
            _listPendingNetObject.erase( _listPendingNetObject.begin() + static_cast<ptrdiff_t>( uniqueCount ), _listPendingNetObject.end() );
        }
        // 지난 월드와 둘 다 id 순이라 나란히 걷는다. 종류 · 바이트가 같으면 판을 물려받고, 다르거나 새 복제 객체면 새 판을 받는다.
        vector<NetObjectState>& listOld  = _world._listNetObject; // 다 걸은 뒤 다음 틱의 빈 자리가 된다 — 조각 판 목록을 이어받는다
        size_t                  oldIndex = 0;
        for ( NetObjectState& netObject : _listPendingNetObject )
        {
            while ( oldIndex < listOld.size() && listOld[oldIndex]._netObjectID < netObject._netObjectID )
            {
                ++oldIndex;
            }
            NetObjectState* const pOld       = oldIndex < listOld.size() && listOld[oldIndex]._netObjectID == netObject._netObjectID ? &listOld[oldIndex] : nullptr;
            const bool            bUnchanged = pOld != nullptr && pOld->_typeID == netObject._typeID && pOld->_buffer == netObject._buffer;
            netObject._revision              = bUnchanged ? pOld->_revision : ++_lastRevision;
            netObject._wakeTick              = bUnchanged ? pOld->_wakeTick : _world._tick; // 판이 오르면 깨어난다 — 깨우는 호출이 따로 없다
            // 지난 틱 목록은 다음 틱의 빈 자리라 기록의 저장 공간을 옮겨 온다 — 틱마다 할당하지 않는다.
            if ( bUnchanged )
                std::swap( netObject._history, pOld->_history );
            else if ( pOld != nullptr && pOld->_typeID == netObject._typeID )
                netObject._history.advance( pOld->_history, pOld->_buffer, netObject._buffer, netObject._revision );
            else
                netObject._history.reset( netObject._buffer.size(), netObject._revision );
        }
        _world._listNetObject.swap( _listPendingNetObject );
    }

    void ReplicationServer::setTaskManager( TaskSubsystem* pTaskManager, uint32 serialThreshold )
    {
        _parallel.setTaskManager( pTaskManager, serialThreshold );
    }

    void ReplicationServer::sendSnapshots()
    {
        if ( _pHost == nullptr )
            return;
        // 클라이언트 상태는 나눠 실행하기 전에 모두 확보한다. `getOrCreateClient` 는 목록을 키울 수 있기 때문이다. 나눠 실행하는 동안에는 아무도 목록을 건드리지 않는다.
        _pHost->collectInWorld( _listConnectionScratch ); // 씬을 읽는 중이거나 다른 씬에 있는 연결에는 보내지 않는다
        _listClientScratch.resize( _listConnectionScratch.size() );
        bool bNeedsAllIndex = false; // 첫 스냅샷을 받는 연결이 있으면 휴면 복제 객체까지 후보로 둔다
        for ( const int32 connectionID : _listConnectionScratch )
        {
            bNeedsAllIndex = getOrCreateClient( connectionID )._bFullyEvaluated == SW_FALSE || bNeedsAllIndex;
        }
        for ( size_t index = 0; index < _listConnectionScratch.size(); ++index )
        {
            const int32  connectionID = _listConnectionScratch[index];
            ClientState& client       = _clientTable.getSlots()[static_cast<size_t>( connectionID )]; // 바로 위에서 켰다
            // 이번 틱의 예산은 설정값과 그 연결의 지금 송신 속도(`NetSendThrottle` 이 조절한다)에서 나온 할당량 중 작은 값이다. 호스트 락은 나눠 돌기 전에 여기서만 잡는다.
            NetConnectionStats stats;
            const int32        bytesPerSecond = _pHost->tryGetConnectionStats( connectionID, stats ) ? static_cast<int32>( stats._sendBytesPerSecond ) : 0;
            client._snapshotBudgetBytes       = NetSendBudget::computeTickBudget( _settings._snapshotBudgetBytes, bytesPerSecond, _settings._netTickInterval );
            _listClientScratch[index]         = &client;
        }
        _pPolicy->prepareSnapshots( _world._listNetObject ); // 연결이 함께 쓰는 정책 표 — 나눠 돌기 전에 게임 스레드에서 한 번
        prepareCandidates( bNeedsAllIndex );
        _snapshotScratch.prepare( _parallel );
        _pRangeConnection = _listConnectionScratch.data();
        _ppRangeClient    = _listClientScratch.data();
        _parallel.run( static_cast<uint32>( _listConnectionScratch.size() ),
                       SW_DELEGATE_METHOD( ParallelBlockDelegate, &ReplicationServer::sendSnapshotRange, this ) );
    }

    void ReplicationServer::sendSnapshotRange( uint32 start, uint32 end )
    {
        SnapshotScratch& scratch = _snapshotScratch.getCurrent( _parallel );
        for ( uint32 index = start; index < end; ++index )
        {
            sendSnapshot( _pRangeConnection[index], *_ppRangeClient[index], scratch );
        }
    }

    void ReplicationServer::sendSnapshot( int32 connectionID, ClientState& client, SnapshotScratch& scratch )
    {
        const NetSnapshot& world = _world; // 여러 워커가 함께 읽는다 — const 로 잡아 쓰기 접근(경합 검사가 쓰기로 센다)을 막는다
        // 기준은 클라이언트가 확인한 틱에 우리가 보낸 기록이다. 너무 오래돼 덮어써졌으면 기준 없이 보낸다.
        const NetSentSnapshot* pBaseline = nullptr;
        if ( client._bHasAck )
        {
            const NetSentSnapshot* pCandidate = client._listSent.find( client._ackedTick );
            const bool             bRecent    = world._tick - client._ackedTick < static_cast<uint32>( client._listSent.getCapacity() );
            if ( pCandidate != nullptr && bRecent )
                pBaseline = pCandidate;
        }

        // 정책에는 후보(깨어 있는 복제 객체, 첫 스냅샷이면 전부)만 묻는다. 차례는 월드 차례(id 순)다.
        vector<NetRelevantObject>& listEvaluated = scratch._listRelevant;
        const vector<uint32>&      listCandidate = client._bFullyEvaluated == SW_TRUE ? _listAwakeIndex : _listAllIndex;
        _pPolicy->collectRelevantNetObjects( connectionID, world._listNetObject, listCandidate, listEvaluated );
        // 지난 스냅샷에서 관련 있던 휴면 복제 객체는 묻지 않고 그 판단(우선도)을 이어 간다. 둘 다 id 순이라 월드 쪽 자리는 앞으로만 간다.
        vector<NetRelevantObject>& listMerged = scratch._listMerged;
        listMerged.clear();
        size_t evaluatedCursor = 0;
        auto   worldIt         = world._listNetObject.begin();
        for ( const RelevantRecord& record : client._listLastRelevant )
        {
            worldIt = std::lower_bound( worldIt, world._listNetObject.end(), record._netObjectID, Ascending<&NetObjectState::_netObjectID>{} );
            if ( worldIt == world._listNetObject.end() )
                break;
            if ( worldIt->_netObjectID != record._netObjectID || isNetObjectDormant( *worldIt ) == false )
                continue; // 사라졌거나, 깨어 있어 후보로 다시 물었다
            const uint32 worldIndex = static_cast<uint32>( worldIt - world._listNetObject.begin() );
            while ( evaluatedCursor < listEvaluated.size() && listEvaluated[evaluatedCursor]._worldIndex < worldIndex )
            {
                listMerged.push_back( listEvaluated[evaluatedCursor++] );
            }
            listMerged.push_back( NetRelevantObject{ worldIndex, record._priority } );
        }
        while ( evaluatedCursor < listEvaluated.size() )
        {
            listMerged.push_back( listEvaluated[evaluatedCursor++] );
        }
        client._bFullyEvaluated = SW_TRUE;

        // 받는 쪽이 이미 지금 판을 가진 휴면 복제 객체는 기준에서 그대로 둔다 — 받는 쪽이 가질 목록(사라짐 판정)에는 들지만 우선도 · 델타 후보에서는 빠진다.
        NetPrioritizer& prioritizer = client._prioritizer;
        prioritizer.beginAccumulate();
        vector<uint32>& listRelevantIndex = scratch._listRelevantIndex;
        listRelevantIndex.clear();
        client._listLastRelevant.clear();
        for ( const NetRelevantObject& relevant : listMerged )
        {
            const NetObjectState& netObject = world._listNetObject[relevant._worldIndex];
            listRelevantIndex.push_back( relevant._worldIndex );
            client._listLastRelevant.push_back( RelevantRecord{ netObject._netObjectID, relevant._priority } );
            const NetSentSnapshot::ObjectRecord* pHave           = pBaseline != nullptr ? pBaseline->findNetObject( netObject._netObjectID ) : nullptr;
            const bool                           bAlreadyCurrent = pHave != nullptr && pHave->_revision == netObject._revision && isNetObjectDormant( netObject );
            if ( bAlreadyCurrent == false )
                prioritizer.accumulate( netObject._netObjectID, relevant._priority, 1.0f ); // 스냅샷 하나에 한 번 누적한다
        }
        prioritizer.removeUntouched(); // 더는 관련 없거나 받는 쪽에 자리 잡은 휴면 복제 객체는 잊는다. 다시 후보가 되면 0부터 쌓는다
        resolveUnconfirmedSends( client, listRelevantIndex );
        // 관련 복제 객체는 id 순이므로 이분 탐색으로 찾는다.
        const auto findRelevant = [&world, &listRelevantIndex]( uint32 netObjectID )
        {
            return std::lower_bound( listRelevantIndex.begin(), listRelevantIndex.end(), netObjectID, [&world]( uint32 worldIndex, uint32 searchedID )
            { return world._listNetObject[worldIndex]._netObjectID < searchedID; } );
        };
        // 큰 상태 묶음에서 다 쓴 것을 잊는다: 확인된 스냅샷으로 옮겨 간 것과 사라졌거나 관련 없어진 것이다. 남겨 두면 기준을 잃은 연결이나 같은 id 로 다시 생긴 복제 객체가 옛 상태로 되돌아간다.
        VectorUtil::removeIf( client._largeState._listNetObject, [&]( const NetSentSnapshot::ObjectRecord& record )
        {
            const auto                           relevantIt = findRelevant( record._netObjectID );
            const bool                           bRelevant  = relevantIt != listRelevantIndex.end() && world._listNetObject[*relevantIt]._netObjectID == record._netObjectID;
            const NetSentSnapshot::ObjectRecord* pHave      = pBaseline != nullptr ? pBaseline->findNetObject( record._netObjectID ) : nullptr;
            return bRelevant == false || ( pHave != nullptr && pHave->_revision >= record._revision );
        } );
        // 쌓인 우선도가 큰 것부터 처리한다.
        vector<uint32>& listOrderNetObject = scratch._listOrderNetObject;
        prioritizer.collectOrder( listOrderNetObject );
        vector<int32>& listOrder = scratch._listOrder;
        listOrder.resize( listOrderNetObject.size() );
        for ( size_t index = 0; index < listOrderNetObject.size(); ++index )
        {
            listOrder[index] = static_cast<int32>( findRelevant( listOrderNetObject[index] ) - listRelevantIndex.begin() );
        }

        // 입력(빈틈없이 받은 다음 틱)은 전송 전에 게임 스레드가 넣었다 — 여러 워커가 읽기만 한다.
        const NetSnapshot::DeltaSource source{ world._listNetObject,
                                               listRelevantIndex,
                                               listOrder,
                                               client._ownerState,
                                               world._tick,
                                               client._input.getFirstMissingTick(),
                                               client._largeState._bAcked ? &client._largeState : nullptr };
        NetSnapshotBody&               body = scratch._snapshotBody;
        // 보낸 기록은 그 틱의 슬롯에 바로 쓴다. 같은 틱을 두 번 보내서 기준 슬롯과 겹치면 사본을 거친다. 슬롯의 이전 버퍼는 남는다.
        NetSentSnapshot& slot = client._listSent.claim( world._tick );
        if ( &slot == pBaseline )
        {
            NetSentSnapshot written;
            NetSnapshot::writeDelta( source, pBaseline, client._snapshotBudgetBytes, body, written, scratch._listCurrent );
            slot = std::move( written );
        }
        else
        {
            NetSnapshot::writeDelta( source, pBaseline, client._snapshotBudgetBytes, body, slot, scratch._listCurrent );
        }
        // 받는 쪽이 이미 지금 상태인 복제 객체는 확정으로 보고 우선도를 0으로 되돌린다. 이번에 실은 복제 객체도 확인을 기다리는 전송으로 두고 0으로 되돌린다.
        // 못 실은 복제 객체는 우선도가 쌓인 채로 남아 다음 스냅샷에서 앞선다.
        for ( size_t index = 0; index < listRelevantIndex.size(); ++index )
        {
            const uint32 netObjectID = world._listNetObject[listRelevantIndex[index]]._netObjectID;
            if ( scratch._listCurrent[index] == NetSnapshot::kNetObjectAlreadyCurrent )
                prioritizer.markSent( netObjectID );
            else if ( scratch._listCurrent[index] == NetSnapshot::kNetObjectWritten )
                prioritizer.markSentUnconfirmed( netObjectID, world._tick );
        }
        if ( scratch._messageWriter.writeMessage<NetClientServerMessage::Table, NetClientServerSnapshotMessage>( body ) )
            (void)scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ) ); // 여러 스레드가 동시에 호출해도 NetEndpoint 가 보호한다
        sendLargeState( connectionID, client, scratch );
    }

    void ReplicationServer::sendLargeState( int32 connectionID, ClientState& client, SnapshotScratch& scratch )
    {
        const NetSnapshot& world      = _world; // 여러 워커가 함께 읽는다
        NetSentLargeState& largeState = client._largeState;
        const bool         bAwaitsAck = largeState._sequence != 0 && largeState._bAcked == false;
        if ( bAwaitsAck || scratch._snapshotBody._largeStateSequence != 0 )
            return;
        NetLargeStateBody& body = scratch._largeStateBody;
        body._sequence          = largeState._sequence + 1u;
        body._listNetObject.clear();
        // 묶음 하나는 상태 상한만큼이다. 첫 항목은 예산을 넘어도 신뢰 메시지의 상한까지 들므로 상한까지 찬 상태도 반드시 간다.
        NetBodyBudget budget{ NetSnapshot::kMaxNetObjectBytes, NetConnection::kMaxReliableMessageSize };
        budget.reserve( body );
        for ( const int32 orderIndex : scratch._listOrder )
        {
            const size_t relevantIndex = static_cast<size_t>( orderIndex );
            const bool   bHasRoom      = body._listNetObject.size() < static_cast<size_t>( NetSnapshotBody::kMaxListedObjects );
            if ( bHasRoom == false || scratch._listCurrent[relevantIndex] != NetSnapshot::kNetObjectNeedsLargeState )
                continue;
            const NetObjectState& netObject = world._listNetObject[scratch._listRelevantIndex[relevantIndex]];
            NetSnapshotObjectBody full{ netObject._netObjectID, netObject._typeID.getValue(), netObject._buffer };
            if ( budget.tryReserve( full ) )
                body._listNetObject.push_back( std::move( full ) );
        }
        if ( body._listNetObject.empty() )
            return;
        VectorUtil::sort( body._listNetObject, Ascending<&NetSnapshotObjectBody::_netObjectID>{} );
        const bool bSent = scratch._messageWriter.writeMessage<NetClientServerMessage::Table, NetClientServerLargeStateMessage>( body ) &&
                           scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) != 0;
        if ( bSent == false )
            return; // 신뢰 창이 찼다 — 기록하지 않았으므로 다음 틱이 그때의 상태로 다시 보낸다
        largeState._sequence = body._sequence;
        largeState._bAcked   = false;
        largeState._listNetObject.clear();
        for ( const NetSnapshotObjectBody& sent : body._listNetObject )
        {
            const NetObjectState* const pNetObject = world.findNetObject( sent._netObjectID );
            SW_ASSERT( pNetObject != nullptr ); // 바로 위에서 월드 목록에서 담았다
            largeState._listNetObject.push_back( NetSentSnapshot::ObjectRecord{ pNetObject->_revision, sent._netObjectID } );
        }
    }

    void ReplicationServer::resolveUnconfirmedSends( ClientState& client, const vector<uint32>& listRelevantIndex ) const
    {
        // 여러 워커가 클라이언트마다 따로 부른다. 이 클라이언트의 상태만 쓰고 월드는 읽기만 한다.
        NetPrioritizer&        prioritizer = client._prioritizer;
        const NetSentSnapshot* pAcked      = client._bHasAck == SW_TRUE ? client._listSent.find( client._ackedTick ) : nullptr;
        const uint32           capacity    = static_cast<uint32>( client._listSent.getCapacity() );
        for ( const uint32 worldIndex : listRelevantIndex )
        {
            const uint32 netObjectID = _world._listNetObject[worldIndex]._netObjectID;
            uint32       sentTick    = 0;
            if ( prioritizer.tryGetUnconfirmedSendTick( netObjectID, sentTick ) == false )
                continue;
            const bool bAckedPast = client._bHasAck == SW_TRUE && client._ackedTick >= sentTick;
            const bool bExpired   = _world._tick - sentTick >= capacity; // 보낸 기록이 링 버퍼에서 밀려났으므로 더 기다리지 않는다
            if ( bAckedPast == false && bExpired == false )
                continue; // 아직 전송 중이다
            // 확인된 기록이 그때 보낸 판을 들고 있으면 닿은 것이다 — 바이트가 아니라 판으로 비교한다.
            const NetSentSnapshot*               pSent      = bExpired ? nullptr : client._listSent.find( sentTick );
            const NetSentSnapshot::ObjectRecord* pSentState = pSent != nullptr ? pSent->findNetObject( netObjectID ) : nullptr;
            const NetSentSnapshot::ObjectRecord* pHave      = pAcked != nullptr ? pAcked->findNetObject( netObjectID ) : nullptr;
            const bool                           bDelivered = pSentState != nullptr && pHave != nullptr && pHave->_revision == pSentState->_revision;
            prioritizer.resolveSend( netObjectID, bDelivered );
        }
    }

    NetHandleResult ReplicationServer::receive( NetMessageKey<NetClientServerSnapshotAckMessage>, const NetMessageContext& context, const NetSnapshotAckBody& body )
    {
        ClientState& client    = getOrCreateClient( context._connectionID );
        const uint32 tick      = body._tick;
        const bool   bNewerAck = client._bHasAck == SW_FALSE || tick > client._ackedTick;
        if ( bNewerAck && tick <= _world._tick )
        {
            client._ackedTick = tick;
            client._bHasAck   = SW_TRUE;
        }
        // 확인을 기다리는 묶음은 하나뿐이라 순번이 같은 것만 받는다 — 보내지 않은 순번을 확인했다고 말해도 아무 일이 없다.
        if ( body._largeStateSequence == client._largeState._sequence )
            client._largeState._bAcked = true;
        return NetHandleResult::Handled;
    }

    NetHandleResult ReplicationServer::receive( NetMessageKey<NetClientServerInputMessage>, const NetMessageContext& context, const NetInputBody& body )
    {
        ClientState& client = getOrCreateClient( context._connectionID );
        uint32       tick   = body._firstTick;
        for ( const NetInputItemBody& input : body._listInput )
        {
            // 이미 꺼낸 틱과 이미 가진 틱(다시 보낸 것)은 버퍼가 버린다. 보던 틱은 입력 안에 있다 — 꺼낼 때(`popIntent`) 그 입력의 값으로 정한다.
            (void)client._input.store( tick++, input._bytes.data(), static_cast<int32>( input._bytes.size() ) );
        }
        return NetHandleResult::Handled;
    }

    optional<uint32> ReplicationServer::findOldestInputTick( int32 connectionID ) const
    {
        const ClientState* const pClient = _clientTable.find( connectionID );
        return pClient != nullptr ? pClient->_input.findOldestTick() : nullopt;
    }

    bool ReplicationServer::takeInput( ClientState& client, uint32 tick, bool& outbExact )
    {
        outbExact = false;
        // 그 틱의 입력이 있으면 그것을 쓴다. 없으면 지난번에 꺼낸 틱 뒤로 늦게 도착한 입력 중 가장 새로운 것을 쓴다. 반복할 값을 새 값으로 바꾸는 것이다.
        const NetInputEntry* pEntry = client._input.findLatestAtOrBefore( tick, client._input.getWindowFirst() );
        if ( pEntry != nullptr )
        {
            client._lastInput = pEntry->_bytes;
            client._bHasInput = SW_TRUE;
            outbExact         = pEntry->_tick == tick;
        }
        // 아직 받은 입력이 없으면 쓴 틱도 없다 — 여기서 창을 밀면 호출자가 같은 틱을 다시 물을 때 첫 입력을 영영 꺼내지 못한다.
        if ( client._bHasInput == SW_FALSE )
            return false;
        // 이 틱까지는 다 썼다. 더 받지 않고, 확인 틱이 넘어가므로 클라이언트도 다시 싣지 않는다.
        client._input.setWindow( tick + 1u, NetInputReceiveBuffer::kNoWindowEnd );
        return true;
    }

    bool ReplicationServer::popIntent( int32 connectionID, uint32 tick, ControlIntent& outIntent, bool& outbExact, vector<MeleeHitClaim>& outListClaim, uint32* pOutPawnNetObjectID )
    {
        // 연결마다 틱마다 부른다 — 입력 바이트를 복사하지 않고 연결의 마지막 입력을 그 자리에서 읽고, 주장은 부른 쪽 목록에 바로 채워 그 용량을 다시 쓴다.
        outListClaim.clear();
        outbExact                  = false;
        ClientState* const pClient = _clientTable.find( connectionID );
        if ( pClient == nullptr || takeInput( *pClient, tick, outbExact ) == false )
            return false;
        ClientState&                             client     = *pClient;
        const int32                              inputBytes = static_cast<int32>( client._lastInput.size() );
        BitReader                                reader( client._lastInput.data(), inputBytes );
        ControlIntent                            received;
        uint32                                   claimCount      = 0;
        uint32                                   pawnNetObjectID = 0;
        const ReplicationIntentCodec::ReadResult readResult      = ReplicationIntentCodec::read( reader, received, outListClaim, claimCount, pawnNetObjectID );
        if ( readResult != ReplicationIntentCodec::ReadResult::Ok )
        {
            const bool bFirstMalformed = client._malformedIntentCount == 0;
            if ( bFirstMalformed && readResult == ReplicationIntentCodec::ReadResult::BadIntent )
            {
                SW_LOG_WARNING_ID( "ReplicationServer.ReplicationServerConnectionSentMalformed", "ReplicationServer: connection %# sent a malformed control intent for tick %# (%# byte(s))", connectionID, tick,
                                   inputBytes );
            }
            if ( bFirstMalformed && readResult == ReplicationIntentCodec::ReadResult::BadClaims )
                SW_LOG_WARNING_ID( "ReplicationServer.ReplicationServerConnectionSentMalformedClaims", "ReplicationServer: connection %# sent malformed melee claims for tick %# (%# claim(s))", connectionID, tick, claimCount );
            rejectMalformedIntent( connectionID, client );
            return false;
        }
        // 되풀이한 입력이면 한 번 누름 · 한 번 맞음이 두 번 되지 않게 발동 칸과 주장을 지운다.
        if ( outbExact == false )
        {
            received._listTrigger.clear();
            outListClaim.clear();
        }
        // 서버 클램프: 보던 시각은 서버의 지금 틱보다 앞일 수 없고, `_maxViewLagTicks` 보다 오래 되감지 않으며, 이 연결이 앞서 본 시각보다 뒤로 가지 않는다(랙 보정 남용을 막는다 — Valve `sv_maxunlag`).
        // 기준은 꺼내는 입력 틱이 아니라 서버 틱이다 — 두 시계는 다르다. 입력 틱으로 자르면 늦게 붙은 클라이언트의 보던 시각이 틱 0 근처로 잘린다.
        const float64 presentTick = static_cast<float64>( _world._tick );
        const float64 rewindLimit = MathUtil::max( 0.0, presentTick - static_cast<float64>( _settings._maxViewLagTicks ) );
        received.clampViewTicks( MathUtil::min( presentTick, MathUtil::max( rewindLimit, client._viewTick ) ), presentTick );
        client._viewTick = received._viewTick.getServerTick( presentTick );
        outIntent        = std::move( received );
        if ( pOutPawnNetObjectID != nullptr )
            *pOutPawnNetObjectID = pawnNetObjectID;
        return true;
    }

    void ReplicationServer::rejectMalformedIntent( int32 connectionID, ClientState& client )
    {
        // 깨진 바이트를 되풀이 입력으로 남기지 않는다. 남기면 새 입력이 올 때까지 틱마다 같은 바이트를 다시 읽고 경고한다.
        client._lastInput.clear();
        client._bHasInput = SW_FALSE;
        ++client._malformedIntentCount;
        if ( client._malformedIntentCount < kMaxMalformedIntentCount || _pHost == nullptr )
            return;
        // 클라이언트의 `sendIntent` 는 깨진 의도를 만들지 않는다. 거듭 오면 결함이거나 조작이라 연결을 끊는다(원격 호출의 검증 실패와 같은 처분).
        SW_LOG_WARNING_ID( "ReplicationServer.MalformedIntentDisconnect", "ReplicationServer: connection %# sent %# malformed control intents - disconnecting the connection", connectionID,
                           client._malformedIntentCount );
        _pHost->disconnect( connectionID, NetLinger::none() );
    }

    void ReplicationServer::accumulateInputBudget( float32 elapsedSeconds )
    {
        if ( elapsedSeconds <= 0.0f )
            return;
        const float32 gained  = elapsedSeconds / _settings._netTickInterval.toSecondsFloat32() * ( 1.0f + _settings._inputRateTolerance );
        const float32 ceiling = static_cast<float32>( _settings._maxInputCatchUpTicks );
        for ( ClientState& client : _clientTable.getSlots() )
        {
            if ( client._bActive == SW_TRUE )
                client._inputBudget = MathUtil::min( ceiling, client._inputBudget + gained );
        }
    }

    optional<uint32> ReplicationServer::popNextIntent( int32 connectionID, ControlIntent& outIntent, uint32& outPawnNetObjectID, vector<MeleeHitClaim>& outListClaim )
    {
        optional<uint32> oldestTick = findOldestInputTick( connectionID );
        if ( oldestTick.has_value() == false )
            return nullopt;
        ClientState& client = *_clientTable.find( connectionID ); // 입력 틱이 있으면 켜진 칸이다
        if ( client._inputBudget < 1.0f )
            return nullopt;
        client._inputBudget -= 1.0f;
        bool bExact = false;
        if ( popIntent( connectionID, *oldestTick, outIntent, bExact, outListClaim, &outPawnNetObjectID ) == false )
            return nullopt; // 깨진 입력 — 그 틱은 지나갔다(`takeInput` 이 창을 밀었다)
        return oldestTick;
    }

    bool ReplicationServer::setOwnerState( int32 connectionID, uint32 inputTick, const vector<uint8>& buffer )
    {
        if ( static_cast<int32>( buffer.size() ) > NetSnapshot::kMaxInlineStateBytes )
        {
            SW_LOG_ERROR_ID( "ReplicationServer.ReplicationServerOwnerStateConnection", "ReplicationServer: owner state of connection %# has %# bytes, more than the snapshot limit %# - not set", connectionID,
                             static_cast<int32>( buffer.size() ), NetSnapshot::kMaxInlineStateBytes );
            return false;
        }
        ClientState* const pClient = _clientTable.find( connectionID );
        if ( pClient == nullptr )
            return false; // 입력을 꺼낸 적 없는(또는 월드를 떠나 비운) 연결이다. 입력 없이 만든 상태는 예측이 맞출 틱이 없다
        NetOwnerState& ownerState = pClient->_ownerState;
        ownerState._buffer        = buffer;
        ownerState._inputTick     = inputTick;
        ownerState._bPresent      = true;
        return true;
    }

    bool ReplicationServer::isNetObjectDormant( const NetObjectState& netObject ) const
    {
        const uint32 tick = _world._tick;
        return tick >= netObject._wakeTick && tick - netObject._wakeTick >= static_cast<uint32>( _settings._dormancyTicks );
    }

    void ReplicationServer::prepareCandidates( bool bNeedsAllIndex )
    {
        // 정책이 관련 여부가 바뀌었다고 알린 복제 객체를 깨운다(관찰자가 다가가 휴면 가구가 보이게 되는 등). 월드는 id 순이다.
        vector<NetObjectState>& listWorld = _world._listNetObject;
        _listWokenScratch.clear();
        _pPolicy->collectWokenNetObjects( _listWokenScratch );
        for ( const uint32 netObjectID : _listWokenScratch )
        {
            NetObjectState* const pNetObject = VectorUtil::findSortedBy<&NetObjectState::_netObjectID>( listWorld, netObjectID );
            if ( pNetObject != nullptr )
                pNetObject->_wakeTick = _world._tick;
        }
        // 연결마다 묻는 후보는 깨어 있는 복제 객체다 — 연결당 평가가 월드 크기가 아니라 깨어 있는 수에 비례한다.
        _listAwakeIndex.clear();
        _listAllIndex.clear();
        for ( size_t worldIndex = 0; worldIndex < listWorld.size(); ++worldIndex )
        {
            if ( isNetObjectDormant( listWorld[worldIndex] ) == false )
                _listAwakeIndex.push_back( static_cast<uint32>( worldIndex ) );
            if ( bNeedsAllIndex )
                _listAllIndex.push_back( static_cast<uint32>( worldIndex ) );
        }
    }
} // namespace sw
