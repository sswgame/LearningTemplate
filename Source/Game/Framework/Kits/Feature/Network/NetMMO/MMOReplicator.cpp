#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetSendBudget.h"
#include "Foundation/Network/NetConnectionState.h"

#include <algorithm>
#include <limits>

namespace sw
{
    // 늦은 참가는 그 관찰자가 본 것을 비우는 것이다(`onPeerEnteredWorld`). 앞 월드의 메시지는 라우터가 세대 바이트로 버린다(`NetLiveItemList` 머리말).
    static_assert( NetMMOMessage::Table::kWorldScoped, "late join rides world enter/leave and the router drops old-world messages by the world generation byte - the table must be world scoped" );

    namespace
    {
        struct MMOReplicatorInternal
        {
            /** @brief 복제 객체를 갱신 항목으로 옮깁니다. @p outEntry 의 상태 버퍼 용량을 다시 쓴다. */
            static void fillUpdate( const MMONetObject& netObject, MMONetObjectUpdateEntry& outEntry )
            {
                outEntry._placement = makePlacement( netObject );
                outEntry._listState = netObject._listState;
            }

            static MMONetObjectPositionEntry makePlacement( const MMONetObject& netObject ) { return MMONetObjectPositionEntry{ netObject._netObjectID, netObject._position._value }; }

            /** @brief 보이지 않게 됨을 아직 못 보낸 복제 객체면 true 입니다(@p listLeave 의 @p pendingLeaveIndex 뒤). 신뢰 창이 찼기 때문이며, 이미 사라진 복제 객체일 수 있다. */
            static bool isLeavePending( const vector<uint32>& listLeave, size_t pendingLeaveIndex, uint32 netObjectID )
            {
                return std::binary_search( listLeave.begin() + static_cast<ptrdiff_t>( pendingLeaveIndex ), listLeave.end(), netObjectID );
            }

            static MMONetObjectEnterEntry makeEnter( const MMONetObject& netObject )
            {
                MMONetObjectEnterEntry entry;
                fillUpdate( netObject, entry._update );
                entry._typeID   = netObject._typeID.getValue();
                entry._staticID = netObject._staticID;
                return entry;
            }

            /**
             * @brief 새로 보임 항목을 복제 객체로 바꿉니다. 타입 번호가 @p acceptedTypes 에 없으면 nullopt 입니다.
             * @details 타입 번호를 정수에서 `NetObjectTypeID` 로 바꾸는 자리는 여기 하나다. 모르는 번호는 오류 로그를 남긴다(서버 · 클라이언트의 표가 어긋난 빌드거나 조작이다).
             */
            [[nodiscard]] static optional<MMONetObject> toNetObject( const MMONetObjectEnterEntry& entry, const NetObjectTypeSet& acceptedTypes )
            {
                const optional<NetObjectTypeID> typeID = acceptedTypes.tryFromWire( entry._typeID );
                if ( typeID.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "MMOClientView.UnknownNetObjectType", "MMOClientView: net object %# has type %# that this client does not accept - the enter message is dropped as malformed",
                                     entry._update._placement._netObjectID, entry._typeID );
                    return nullopt;
                }
                optional<MMONetObject> netObject{ std::in_place, *typeID };
                netObject->_netObjectID = entry._update._placement._netObjectID;
                netObject->_position    = AbsolutePosition{ entry._update._placement._position };
                netObject->_staticID    = entry._staticID;
                netObject->_listState   = entry._update._listState;
                return netObject;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // MMOReplicator
    // ------------------------------------------------------------------------------
    MMOReplicator::MMOReplicator()
        : _mapNetObject{}
        , _uniqueAlwaysRelevant{}
        , _observerTable{}
        , _interest{}
        , _settings{}
        , _defaultPolicy{}
        , _pHost{ nullptr }
        , _pPolicy{ nullptr }
        , _sentUpdateCount{ 0 }
        , _oversizedNetObjectCount{ 0 }
        , _outOfRangeNetObjectCount{ 0 }
        , _lastRevision{ 0 }
        , _historyScratch{}
        , _rangeScratch{}
        , _parallel{}
        , _observerScratch{}
        , _tickDeltaTime{ 0.0f }
        , _cellLoadingRadius{ 0.0f }
        , _tick{ 0 }
        , _pRangeObserver{ nullptr }
    {
    }

    bool MMOReplicator::initialize( INetPeers* pHost, const MMOReplicatorDesc& settings, const StreamingCellGrid& cellGrid, const IInterestPolicy* pPolicy )
    {
        // 실패하면 호스트 없는 복제기로 남기고 지난 설정을 그대로 둔다. 값을 범위 안으로 맞춰 돌지 않는다.
        _pHost = nullptr;
        if ( ConfigRangeUtil::validateRanges( settings, "MMOReplicator" ) == false )
            return false;
        // 기본값 격자(셀 크기 0)는 `StreamingCellGrid::tryCreate` 를 지나지 않은 것이다 — 칸 크기를 대신 정하지 않는다.
        if ( ( cellGrid.getCellSize() > 0.0f ) == false )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.MMOReplicatorRefusedStartWorld", "MMOReplicator: refused to start - world cell grid was not created (cell size %#)", cellGrid.getCellSize() );
            return false;
        }
        if ( settings._leaveRadius > cellGrid.getLoadingRadius() )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.MMOReplicatorRefusedStartLeave", "MMOReplicator: refused to start - leave radius %# is larger than the world loading radius %# (visible entities could sit in unloaded cells)",
                             settings._leaveRadius, cellGrid.getLoadingRadius() );
            return false;
        }
        // 반경 관계(나가는 >= 들어오는)는 관심 영역 격자 한 곳이 거절한다 — 클라이언트-서버 키트의 관심 영역도 같은 규칙이다. 칸은 월드 격자의 셀 크기다.
        const expected<void> interest = _interest.initialize( cellGrid.getCellSize(), settings._enterRadius, settings._leaveRadius );
        if ( interest.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.MMOReplicatorRefusedStartEnter", "MMOReplicator: refused to start - %# (enter %#, leave %#)", interest.error(), settings._enterRadius, settings._leaveRadius );
            return false;
        }
        _pHost             = pHost;
        _settings          = settings;
        _cellLoadingRadius = cellGrid.getLoadingRadius();
        _pPolicy           = pPolicy != nullptr ? pPolicy : &_defaultPolicy;
        _mapNetObject.clear();
        _uniqueAlwaysRelevant.clear(); // 복제 객체 표와 함께 비운다 — 남은 id 를 다음 틱의 sendEnters 가 없는 복제 객체로 찾는다(getNetObject)
        _observerTable.clear();
        _sentUpdateCount = 0;
        _tick            = 0;
        return true;
    }

    void MMOReplicator::setNetObject( const MMONetObject& netObject )
    {
        if ( NetStateDelta::isOverStateLimit( netObject._listState.size() ) )
        {
            if ( _oversizedNetObjectCount == 0 )
            {
                SW_LOG_ERROR_ID( "MMOReplicator.MMOReplicatorNetObjectStateBytes", "MMOReplicator: entity %# has %# state bytes, more than the limit %# - ignored (a state schema defect: shrink or quantize the state; further ones are only counted)", netObject._netObjectID,
                                 static_cast<int32>( netObject._listState.size() ), NetStateDelta::getMaxStateBytes() );
            }
            ++_oversizedNetObjectCount;
            return;
        }
        // 항목은 보낼 때 다시 쓴다 — 여기서 거르면 보내는 쪽(여러 스레드)이 범위 밖 값을 만나지 않는다. 범위가 좁은 칸은 자리뿐이다(상태의 크기는 위에서 봤다).
        _rangeScratch.clear();
        if ( LayoutSerializer::write( MMOReplicatorInternal::makePlacement( netObject ), _rangeScratch ) == false )
        {
            if ( _outOfRangeNetObjectCount == 0 )
            {
                SW_LOG_ERROR_ID( "MMOReplicator.NetObjectHeaderOutOfRange", "MMOReplicator: entity %# at (%#, %#, %#) is outside the replicated header range - ignored (further ones are only counted)", netObject._netObjectID,
                                 netObject._position._value._x, netObject._position._value._y, netObject._position._value._z );
            }
            ++_outOfRangeNetObjectCount;
            return;
        }
        // 상태가 지난 값과 다를 때만 새 판을 준다. 관찰자마다 바이트를 견주지 않고 판으로 "바뀜" 을 안다.
        const auto netObjectIter = _mapNetObject.find( netObject._netObjectID );
        if ( netObjectIter == _mapNetObject.end() )
        {
            ServerNetObject& added = _mapNetObject.try_emplace( netObject._netObjectID, ServerNetObject{ netObject } ).first->second;
            added._revision        = ++_lastRevision;
            added._history.reset( netObject._listState.size(), added._revision );
        }
        else
        {
            ServerNetObject& known = netObjectIter->second;
            if ( known._netObject._listState != netObject._listState )
            {
                known._revision = ++_lastRevision;
                _historyScratch.advance( known._history, known._netObject._listState, netObject._listState, known._revision );
                std::swap( known._history, _historyScratch );
            }
            known._netObject = netObject;
        }
        _interest.setPoint( netObject._netObjectID, netObject._position._value );
        if ( netObject._bAlwaysRelevant )
            _uniqueAlwaysRelevant.insert( netObject._netObjectID );
        else
            _uniqueAlwaysRelevant.erase( netObject._netObjectID );
    }

    void MMOReplicator::removeNetObject( uint32 netObjectID )
    {
        _mapNetObject.erase( netObjectID );
        _interest.removePoint( netObjectID );
        _uniqueAlwaysRelevant.erase( netObjectID );
    }

    void MMOReplicator::setObserver( int32 connectionID, uint32 netObjectID )
    {
        Observer* const pObserver = _observerTable.getOrCreate( connectionID, [this]( Observer& observer )
        {
            observer._updateResult.initialize( static_cast<int32>( NetMMOMessage::kMaxUnconfirmedTicks ) );
            observer._streamingRadius = _cellLoadingRadius;
        } );
        if ( pObserver != nullptr )
            pObserver->_netObjectID = netObjectID;
    }

    bool MMOReplicator::setObserverStreaming( int32 connectionID, float32 loadingRadius, Priority priority )
    {
        Observer* const pObserver = _observerTable.find( connectionID );
        if ( pObserver == nullptr )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.ObserverStreamingUnknown", "MMOReplicator: refused streaming source for connection %# - no observer", connectionID );
            return false;
        }
        // 나가는 반경보다 작으면 보이는 복제 객체가 서버에 오르지 않은 셀에 있을 수 있다 — `initialize` 의 격자 규칙을 관찰자마다 지킨다.
        // 상한을 넘으면 서버가 올리는 셀이 끝없이 커진다 — 상한이 없으면(0) 바꾸지 못한다(기본값으로 메우지 않는다).
        if ( ( loadingRadius <= _settings._maxStreamingRadius ) == false )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.ObserverStreamingTooLarge", "MMOReplicator: refused streaming radius %# for connection %# - above the configured maximum %# (_maxStreamingRadius, 0 = not configured)",
                             loadingRadius, connectionID, _settings._maxStreamingRadius );
            return false;
        }
        if ( MathUtil::isFinite( loadingRadius ) == false || loadingRadius < _settings._leaveRadius )
        {
            SW_LOG_ERROR_ID( "MMOReplicator.ObserverStreamingRadius", "MMOReplicator: refused streaming radius %# for connection %# - it must be finite and at least the leave radius %#",
                             loadingRadius, connectionID, _settings._leaveRadius );
            return false;
        }
        pObserver->_streamingRadius   = loadingRadius;
        pObserver->_streamingPriority = priority;
        return true;
    }

    void MMOReplicator::removeObserver( int32 connectionID )
    {
        _observerTable.reset( connectionID );
    }

    NetHandleResult MMOReplicator::handleNetMessage( const NetMessageContext& /*context*/, BitReader& /*body*/ )
    {
        return NetHandleResult::NotMine;
    }

    void MMOReplicator::onDeliveryNotification( const NetDeliveryNotification& notification )
    {
        // 메시지 펌프(게임 스레드)에서 불린다. 같은 스레드에서 차례로 실행되므로 `update` 의 병렬 본문과 겹치지 않는다.
        Observer* const pObserver = _observerTable.find( notification._connectionID );
        if ( pObserver == nullptr )
            return;
        // 테이블 크기 이상 오래된 틱은 적지 않는다. 적으면 링 버퍼에서 새 틱의 슬롯을 덮어쓰게 된다(그 갱신은 `resolveInFlightUpdates` 가 이미 잃은 것으로 정리했다).
        const uint32 tick     = notification._tag;
        const bool   bTooOld  = _tick - tick >= NetMMOMessage::kMaxUnconfirmedTicks;
        const bool   bFromNow = tick > _tick; // 이 복제기가 단 값이 아니다(재초기화 전의 통지)
        if ( bTooOld || bFromNow )
            return;
        pObserver->_updateResult.claim( tick ) = notification._result == NetDeliveryResult::Delivered ? SW_TRUE : SW_FALSE;
    }

    void MMOReplicator::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        removeObserver( connectionID );
    }

    void MMOReplicator::onPeerEnteredWorld( int32 connectionID )
    {
        clearVisible( connectionID );
    }

    void MMOReplicator::onPeerLeftWorld( int32 connectionID )
    {
        clearVisible( connectionID );
    }

    void MMOReplicator::clearVisible( int32 connectionID )
    {
        Observer* const pObserver = _observerTable.find( connectionID );
        if ( pObserver == nullptr )
            return;
        pObserver->_mapVisible.clear();
        pObserver->_prioritizer           = NetPrioritizer{};
        pObserver->_largeStatePrioritizer = NetPrioritizer{};
        pObserver->_updateResult.reset();
    }

    int32 MMOReplicator::getVisibleCount( int32 connectionID ) const
    {
        const Observer* const pObserver = _observerTable.find( connectionID );
        return pObserver != nullptr ? static_cast<int32>( pObserver->_mapVisible.size() ) : 0;
    }

    void MMOReplicator::collectStreamingSources( vector<StreamingSource>& outListSource ) const
    {
        outListSource.clear();
        for ( const Observer& observer : _observerTable.getSlots() )
        {
            if ( observer._bActive == SW_FALSE )
                continue;
            const auto netObjectIter = _mapNetObject.find( observer._netObjectID );
            if ( netObjectIter != _mapNetObject.end() )
                outListSource.push_back( StreamingSource{ netObjectIter->second._netObject._position._value, observer._streamingRadius, observer._streamingPriority } );
        }
    }

    void MMOReplicator::feedStreamingSources( SceneStreamingSubsystem& streaming )
    {
        collectStreamingSources( _listScratchSource );
        // 반경은 격자 로딩 반경이거나 `setObserverStreaming` 이 검사한 값이라 거절될 수 없다.
        [[maybe_unused]] const bool bAccepted = streaming.setExternalSources( span<const StreamingSource>( _listScratchSource.data(), _listScratchSource.size() ) );
        SW_ASSERT( bAccepted );
    }

    void MMOReplicator::setTaskManager( TaskSubsystem* pTaskManager, uint32 serialThreshold )
    {
        _parallel.setTaskManager( pTaskManager, serialThreshold );
    }

    void MMOReplicator::update( float32 deltaTime )
    {
        if ( _pHost == nullptr )
            return;
        _tickDeltaTime = deltaTime;
        // 관찰자마다 이번 틱의 예산 — 설정값과 그 연결의 지금 송신 속도(`NetSendThrottle` 이 조절한다)에서 나온 할당량 중 작은 값. 호스트 락은 나눠 돌기 전에 여기서만 잡는다.
        vector<Observer>& listObserver = _observerTable.getSlots();
        for ( size_t index = 0; index < listObserver.size(); ++index )
        {
            Observer& observer = listObserver[index];
            if ( observer._bActive == SW_FALSE )
                continue;
            NetConnectionStats stats;
            const int32        bytesPerSecond = _pHost->tryGetConnectionStats( static_cast<int32>( index ), stats ) ? static_cast<int32>( stats._sendBytesPerSecond ) : 0;
            observer._updateBudgetBytes       = NetSendBudget::computeTickBudget( _settings._updateBudgetBytes, bytesPerSecond, Duration::fromSeconds( static_cast<float64>( deltaTime ) ) );
        }
        ++_tick;
        _observerScratch.prepare( _parallel );
        _pRangeObserver = listObserver.data();
        _parallel.run( static_cast<uint32>( listObserver.size() ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &MMOReplicator::updateObserverRange, this ) );
        for ( ObserverScratch& scratch : _observerScratch.getSlots() )
        {
            _sentUpdateCount += scratch._sentUpdateCount;
            scratch._sentUpdateCount = 0;
        }
    }

    void MMOReplicator::updateObserverRange( uint32 start, uint32 end )
    {
        ObserverScratch& scratch = _observerScratch.getCurrent( _parallel );
        for ( uint32 index = start; index < end; ++index )
        {
            Observer& observer = _pRangeObserver[index];
            if ( observer._bActive )
                updateObserver( static_cast<int32>( index ), observer, _tickDeltaTime, scratch );
        }
    }

    const MMOReplicator::ServerNetObject& MMOReplicator::getNetObject( uint32 netObjectID ) const
    {
        // 병렬 본문에서 부른다. `operator[]` 는 없으면 항목을 넣으므로(쓰기) 쓰지 않는다. 보이지 않게 된 단계가 사라진 복제 객체를 이미 뺐으므로 보이는 복제 객체는 항상 존재한다.
        const auto netObjectIter = _mapNetObject.find( netObjectID );
        SW_ASSERT( netObjectIter != _mapNetObject.end() );
        return netObjectIter->second;
    }

    void MMOReplicator::updateObserver( int32 connectionID, Observer& observer, float32 deltaTime, ObserverScratch& scratch )
    {
        // 관찰자의 위치는 복제 객체 테이블에서 읽는다. 격자와 테이블은 setNetObject 와 removeNetObject 가 함께 갱신한다.
        const auto observerIter = _mapNetObject.find( observer._netObjectID );
        if ( observerIter == _mapNetObject.end() )
            return;
        const float3 center = observerIter->second._netObject._position._value;

        // 1) 보이지 않게 됨: 사라졌거나 나가는 반경 밖으로 간 복제 객체이다. 항상 보이는 복제 객체는 제외한다.
        vector<uint32>& listLeave = scratch._listLeave;
        listLeave.clear();
        for ( const auto& visible : observer._mapVisible )
        {
            const auto netObjectIter = _mapNetObject.find( visible.first );
            if ( netObjectIter == _mapNetObject.end() )
            {
                listLeave.push_back( visible.first );
                continue;
            }
            const MMONetObject& netObject = netObjectIter->second._netObject;
            const bool          bAlways   = netObject._bAlwaysRelevant && _pPolicy->isAlwaysRelevant( connectionID, netObject );
            if ( bAlways == false && _interest.isOutsideLeaveRadius( center, netObject._position._value ) )
                listLeave.push_back( visible.first );
        }
        VectorUtil::sort( listLeave );
        const size_t pendingLeaveIndex = sendLeaves( connectionID, observer, scratch );

        // 2) 새로 보임 · 3) 갱신 · 4) 큰 상태
        sendEnters( connectionID, observer, center, scratch );
        sendUpdates( connectionID, observer, center, pendingLeaveIndex, deltaTime, scratch );
        sendLargeStates( connectionID, observer, center, pendingLeaveIndex, deltaTime, scratch );
    }

    void MMOReplicator::sendEnters( int32 connectionID, Observer& observer, const float3& center, ObserverScratch& scratch )
    {
        // 2) 새로 보임: 들어오는 반경 안의 복제 객체와 항상 보임 후보 가운데 정책이 고른 것이다. 가까운 것부터 처리하고 틱마다 상한을 둔다.
        vector<SlotHandle>& listNear = scratch._listNear;
        _interest.queryEntering( center, listNear );
        // 후보 집합만 묻는다 — 관찰자 × 월드 전체 복제 객체가 아니라 관찰자 × 후보 수이다(언리얼 Replication Graph 의 AlwaysRelevant 노드가 미리 만든 목록을 주는 것과 같다).
        for ( const uint32 netObjectID : _uniqueAlwaysRelevant )
        {
            if ( _pPolicy->isAlwaysRelevant( connectionID, getNetObject( netObjectID )._netObject ) )
                listNear.push_back( NetInterestGrid::makeKey( netObjectID ) );
        }
        // 거리는 한 번만 계산하고 (거리, id) 로 정렬한다. 비교마다 해시를 찾지 않으려는 것이다. 이미 보이는 복제 객체는 뺀다.
        vector<ObserverScratch::EnterCandidate>& listRank = scratch._listRank;
        listRank.clear();
        for ( const SlotHandle nearKey : listNear )
        {
            const uint32 netObjectID = NetInterestGrid::getNetObjectID( nearKey );
            if ( ContainerUtil::contains( observer._mapVisible, netObjectID ) )
                continue;
            const auto netObjectIter = _mapNetObject.find( netObjectID );
            if ( netObjectIter != _mapNetObject.end() )
                listRank.push_back( { float3::getHorizontalDistance( center, netObjectIter->second._netObject._position._value ), netObjectID, &netObjectIter->second } );
        }
        // 반경 안의 복제 객체와 항상 보이는 복제 객체가 겹친 항목을 제거한다(같은 id 는 같은 거리이므로 이웃이다)
        VectorUtil::sortUnique( listRank, []( const ObserverScratch::EnterCandidate& left, const ObserverScratch::EnterCandidate& right )
        { return left._distance != right._distance ? left._distance < right._distance : left._netObjectID < right._netObjectID; } );
        // 신뢰 메시지 하나에 묶어 보낸다. 복제 객체마다 신뢰 창 슬롯과 헤더를 쓰지 않으려는 것이며, Core 가 64 KB까지 조각으로 나눠 전송한다. 전송이 받아들여져야 보이는 목록에 넣는다.
        vector<const ServerNetObject*>& listEnter = scratch._listEnter;
        listEnter.clear();
        {
            MMOEnterBody body;
            body._tick = _tick;
            NetBodyBudget budget{ NetConnection::kMaxReliableMessageSize, NetConnection::kMaxReliableMessageSize };
            budget.reserve( body );
            for ( const ObserverScratch::EnterCandidate& ranked : listRank )
            {
                if ( static_cast<int32>( listEnter.size() ) >= _settings._maxEnterPerTick )
                    break; // 가까운 것부터 처리했으므로 나머지는 다음 틱에 보낸다
                MMONetObjectEnterEntry entry = MMOReplicatorInternal::makeEnter( ranked._pNetObject->_netObject );
                if ( budget.tryReserve( entry ) == false )
                    break; // 64 KB에 도달했으므로 나머지는 다음 틱에 보낸다(값 범위는 `setNetObject` 가 받을 때 봤다)
                body._listNetObject.push_back( std::move( entry ) );
                listEnter.push_back( ranked._pNetObject );
            }
            const bool bWritten = listEnter.empty() == false && scratch._messageWriter.writeMessage<NetMMOMessage::Table, NetMMOEnterMessage>( body );
            if ( bWritten && scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull().barrier() ) )
            {
                for ( const ServerNetObject* const pNetObject : listEnter )
                {
                    VisibleEntry& entry     = observer._mapVisible[pNetObject->_netObject._netObjectID];
                    entry._sentRevision     = pNetObject->_revision; // 신뢰 전송이므로 확인된 것으로 둔다
                    entry._baselineRevision = pNetObject->_revision;
                    entry._bInFlight        = SW_FALSE;
                }
            }
            // 전송이 거절됐으면(신뢰 창이 찼다) 아무것도 보이는 목록에 넣지 않고, 다음 틱에 다시 고른다.
        }
    }

    void MMOReplicator::sendUpdates( int32 connectionID, Observer& observer, const float3& center, size_t pendingLeaveIndex, float32 deltaTime,
                                     ObserverScratch& scratch )
    {
        const vector<uint32>& listLeave = scratch._listLeave;
        // 3) 갱신: 우선도를 쌓고 예산 안에서 큰 것부터 보낸다. 보이지 않게 됨을 아직 못 보낸 복제 객체는 건너뛴다. 신뢰 창이 찼기 때문이며, 사라진 복제 객체일 수 있다.
        resolveInFlightUpdates( observer );
        NetPrioritizer& prioritizer = observer._prioritizer;
        for ( const auto& visible : observer._mapVisible )
        {
            if ( MMOReplicatorInternal::isLeavePending( listLeave, pendingLeaveIndex, visible.first ) )
                continue;
            const ServerNetObject& netObject = getNetObject( visible.first );
            const float32          distance  = float3::getHorizontalDistance( center, netObject._netObject._position._value );
            const VisibleEntry&    entry     = visible.second;
            // 전송 중인 갱신의 판도 본다. 확인을 기다리는 동안 같은 상태를 "바뀜" 으로 가속하지 않으려는 것이다. 잃으면 확인된 판(오래된 것)과 비교하게 된다.
            // 큰 상태는 갱신이 싣지 않으므로 그 바뀜은 자리의 차례를 당기지 않는다(`sendLargeStates` 가 따로 쌓는다).
            const uint64 reference = entry._bInFlight == SW_TRUE ? MathUtil::max( entry._inFlightRevision, entry._sentRevision ) : entry._sentRevision;
            const bool   bChanged  = netObject.isLargeState() == false && netObject._revision != reference;
            prioritizer.accumulate( visible.first, _pPolicy->computePriority( connectionID, netObject._netObject, distance ) * ( bChanged ? _settings._changedBoost : 1.0f ), deltaTime );
        }
        vector<uint32>& listOrder = scratch._listOrder;
        prioritizer.collectOrder( listOrder );
        MMOUpdateBody body;
        body._tick = _tick;
        NetBodyBudget budget{ observer._updateBudgetBytes };
        budget.reserve( body );
        vector<const ServerNetObject*>& listSent = scratch._listSent;
        listSent.clear();
        for ( const uint32 netObjectID : listOrder )
        {
            if ( MMOReplicatorInternal::isLeavePending( listLeave, pendingLeaveIndex, netObjectID ) )
                continue;
            const ServerNetObject& netObject = getNetObject( netObjectID );
            if ( netObject.isLargeState() )
            {
                const MMONetObjectPositionEntry placement = MMOReplicatorInternal::makePlacement( netObject._netObject );
                if ( budget.tryReserve( placement ) == false )
                    continue;
                body._listPosition.push_back( placement );
            }
            else
            {
                MMOReplicatorInternal::fillUpdate( netObject._netObject, scratch._updateEntry );
                if ( budget.tryReserve( scratch._updateEntry ) == false )
                    continue;
                body._listNetObject.push_back( scratch._updateEntry );
            }
            listSent.push_back( &netObject );
        }
        if ( listSent.empty() || scratch._messageWriter.writeMessage<NetMMOMessage::Table, NetMMOUpdateMessage>( body ) == false )
            return;
        // 갱신이 새로 보임(신뢰)을 앞지르면 받는 쪽은 버리는데 패킷은 확인돼 전달로 친다. 갱신마다 골라 달면 붙잡힌 것보다 새 갱신이 먼저 지나가 옛 것이 버려지므로 모두 단다.
        // 기준은 마지막 등장 메시지(`barrier`)라 다른 신뢰 메시지를 잃어도 늦지 않는다.
        // shortcut: 등장 메시지를 잃으면 이미 보이는 객체의 갱신도 재전송까지 늦는다, 그 지연이 문제가 되면 객체별 순서 표시를 둔다
        if ( scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::notified( _tick ).afterReliable() ) == 0 )
            return; // 연결이 없다 — 보낸 것으로 적지 않으므로 우선도가 남는다
        for ( const ServerNetObject* const pNetObject : listSent )
        {
            // 확인될 때까지 보낸 판을 따로 든다. 잃으면 확인된 판(`_sentRevision`)이 오래된 것이므로 "바뀜" 가중치가 다시 적용된다.
            const uint32 netObjectID = pNetObject->_netObject._netObjectID;
            prioritizer.markSentUnconfirmed( netObjectID, _tick );
            VisibleEntry& entry     = observer._mapVisible[netObjectID];
            entry._inFlightRevision = pNetObject->isLargeState() ? 0 : pNetObject->_revision;
            entry._inFlightTick     = _tick;
            entry._bInFlight        = SW_TRUE;
            if ( pNetObject->isLargeState() == false && entry._baselineRevision != pNetObject->_revision )
                entry._baselineRevision = 0;
        }
        scratch._sentUpdateCount += listSent.size();
    }

    void MMOReplicator::sendLargeStates( int32 connectionID, Observer& observer, const float3& center, size_t pendingLeaveIndex, float32 deltaTime, ObserverScratch& scratch )
    {
        // 차례를 기다리는 동안에도 우선도는 쌓는다. 보낸 것 · 작아진 것은 이번에 쌓이지 않아 잊힌다.
        NetPrioritizer& prioritizer = observer._largeStatePrioritizer;
        prioritizer.beginAccumulate();
        for ( const auto& visible : observer._mapVisible )
        {
            if ( MMOReplicatorInternal::isLeavePending( scratch._listLeave, pendingLeaveIndex, visible.first ) )
                continue;
            const ServerNetObject& netObject = getNetObject( visible.first );
            if ( netObject.isLargeState() == false || visible.second._baselineRevision == netObject._revision )
                continue;
            const float32 distance = float3::getHorizontalDistance( center, netObject._netObject._position._value );
            prioritizer.accumulate( visible.first, _pPolicy->computePriority( connectionID, netObject._netObject, distance ), deltaTime );
        }
        prioritizer.removeUntouched();
        observer._largeStateDebtBytes = MathUtil::max( observer._largeStateDebtBytes - observer._updateBudgetBytes, 0 );
        if ( observer._largeStateDebtBytes > 0 )
            return;
        vector<uint32>& listOrder = scratch._listOrder;
        prioritizer.collectOrder( listOrder );
        MMOLargeStateBody body;
        body._tick = _tick;
        NetBodyBudget budget{ observer._updateBudgetBytes, NetConnection::kMaxReliableMessageSize };
        budget.reserve( body );
        vector<const ServerNetObject*>& listSent = scratch._listSent;
        listSent.clear();
        for ( const uint32 netObjectID : listOrder )
        {
            const ServerNetObject&  netObject        = getNetObject( netObjectID );
            const uint64            baselineRevision = observer._mapVisible[netObjectID]._baselineRevision;
            MMOLargeStateDeltaEntry changed;
            changed._netObjectID = netObjectID;
            if ( baselineRevision != 0 && netObject._history.tryFillDelta( netObject._netObject._listState, baselineRevision, changed._delta ) )
            {
                if ( budget.tryReserve( changed ) == false )
                    break; // 나머지는 다음 차례다. 작은 것으로 빈자리를 메우려고 남은 상태를 모두 재 보지 않는다
                body._listDelta.push_back( std::move( changed ) );
            }
            else
            {
                MMOLargeStateEntry full{ netObjectID, netObject._netObject._listState };
                if ( budget.tryReserve( full ) == false )
                    break;
                body._listFull.push_back( std::move( full ) );
            }
            listSent.push_back( &netObject );
        }
        if ( listSent.empty() || scratch._messageWriter.writeMessage<NetMMOMessage::Table, NetMMOLargeStateMessage>( body ) == false )
            return;
        if ( scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) == 0 )
            return; // 신뢰 창이 찼다
        observer._largeStateDebtBytes = scratch._messageWriter.getByteCount();
        for ( const ServerNetObject* const pNetObject : listSent )
        {
            const uint32 netObjectID = pNetObject->_netObject._netObjectID;
            prioritizer.markSent( netObjectID ); // 틱마다 바뀌는 상태도 차례를 처음부터 다시 쌓는다
            VisibleEntry& entry     = observer._mapVisible[netObjectID];
            entry._sentRevision     = pNetObject->_revision; // 신뢰 전송이므로 확인된 것으로 둔다
            entry._baselineRevision = pNetObject->_revision;
        }
        scratch._sentUpdateCount += listSent.size();
    }

    void MMOReplicator::resolveInFlightUpdates( Observer& observer ) const
    {
        // 복제 객체마다 독립적으로 판정하므로 맵 순회 순서와 상관없이 결과(우선도와 상태)가 같다.
        for ( auto& visible : observer._mapVisible )
        {
            VisibleEntry& entry = visible.second;
            if ( entry._bInFlight == SW_FALSE )
                continue;
            const uint8* pResult  = observer._updateResult.find( entry._inFlightTick );
            const bool   bExpired = _tick - entry._inFlightTick >= NetMMOMessage::kMaxUnconfirmedTicks;
            if ( pResult == nullptr && bExpired == false )
                continue; // 아직 판정이 없다(패킷이 오가는 중이다)
            const bool bDelivered = pResult != nullptr && *pResult == SW_TRUE;
            if ( bDelivered )
                entry._sentRevision = MathUtil::max( entry._sentRevision, entry._inFlightRevision ); // 그 사이 신뢰로 보낸 더 새 판을 되돌리지 않는다
            entry._bInFlight = SW_FALSE;
            observer._prioritizer.resolveSend( visible.first, bDelivered );
        }
    }

    size_t MMOReplicator::sendLeaves( int32 connectionID, Observer& observer, ObserverScratch& scratch )
    {
        // 조각나지 않는 크기(1 KB)로 쪼갠다. 하나로 묶어도 신뢰 창에서 차지하는 슬롯 수는 같고, 나눠 두면 창이 찼을 때도 앞쪽 메시지는 나가기 때문이다.
        // 보낸 복제 객체만 보이는 목록에서 뺀다. 그래야 클라이언트에 사라지지 않는 복제 객체가 남지 않는다.
        const vector<uint32>& listLeave = scratch._listLeave;
        size_t                sentCount = 0;
        while ( sentCount < listLeave.size() )
        {
            MMOLeaveBody  body;
            NetBodyBudget budget{ NetConnection::kMaxSingleMessageSize };
            budget.reserve( body );
            for ( size_t index = sentCount; index < listLeave.size() && budget.tryReserveUint( listLeave[index] ); ++index )
            {
                body._listNetObjectID.push_back( listLeave[index] );
            }
            const bool bWritten = scratch._messageWriter.writeMessage<NetMMOMessage::Table, NetMMOLeaveMessage>( body );
            if ( bWritten == false || scratch._messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) == 0 )
                break; // 신뢰 창이 찼다. 남은 복제 객체는 보이는 채로 두고 다음 틱에 보낸다
            for ( const uint32 netObjectID : body._listNetObjectID )
            {
                observer._mapVisible.erase( netObjectID );
                observer._prioritizer.remove( netObjectID );
            }
            sentCount += body._listNetObjectID.size();
        }
        return sentCount;
    }

    // ------------------------------------------------------------------------------
    // MMOClientView
    // ------------------------------------------------------------------------------
    MMOSceneClientWorld::MMOSceneClientWorld( const Scene& scene )
        : _scene{ scene }
    {
    }

    bool MMOSceneClientWorld::isPositionStreamed( const AbsolutePosition& position ) const
    {
        const SceneStreamingSubsystem::Grid& streaming = _scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid();
        return streaming.isStreaming() == false || streaming.isCellStreamingCompleted( streaming.getCellGrid().computeCell( position._value ) );
    }

    uint64 MMOSceneClientWorld::findStaticObject( uint64 staticID ) const
    {
        // 셀 오브젝트는 문서의 파일 id 를 이미 들고 있다 — 씬의 파일 id 표에서 바로 찾는다. 클라이언트가 제 스폰에 새 파일 id 를 주지 않게 표를 모으지 않는다.
        const uint64 objectID = _scene.findObjectIDByFileID( staticID );
        if ( objectID == 0 )
            return 0;
        // 지워지는 중인 오브젝트는 없는 것이다.
        const GameObject* pObject = _scene.getObjectManager()->findGameObjectByID( objectID );
        return pObject != nullptr && pObject->isPendingDestroy() == false ? objectID : 0;
    }

    void MMOClientView::onWorldOpened( uint32 /*generation*/ )
    {
        _mapNetObject.clear();
        _mapBoundObject.clear();
        _heldCount = 0;
    }

    bool MMOClientView::setWorld( const INetClientWorld& world, const MMOClientViewDesc& settings )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "MMOClientView" ) == false )
            return false;
        _settings = settings;
        _pWorld   = &world;
        return true;
    }

    void MMOClientView::detachWorld()
    {
        _pWorld = nullptr;
        // 기다릴 셀이 없다 — 동적 복제 객체는 월드 없는 보기처럼 곧바로 보인다. 정적 복제 객체는 묶을 곳이 생기거나 사라짐이 올 때까지 보류한다.
        collectHeldIDs();
        for ( const uint32 netObjectID : _listScratchHeld )
        {
            ClientNetObject& entry = _mapNetObject.find( netObjectID )->second;
            if ( entry._netObject._staticID == 0 )
                makeVisible( netObjectID, entry, 0 );
        }
    }

    void MMOClientView::update( float32 deltaSeconds )
    {
        if ( _pWorld == nullptr || _heldCount == 0 )
            return;
        collectHeldIDs();
        for ( const uint32 netObjectID : _listScratchHeld )
        {
            const auto       netObjectIter = _mapNetObject.find( netObjectID );
            ClientNetObject& entry         = netObjectIter->second;
            const float32    previousHeld  = entry._heldSeconds;
            entry._heldSeconds += deltaSeconds;
            uint64 staticObjectID = 0;
            if ( tryResolve( netObjectID, entry._netObject, staticObjectID ) )
            {
                makeVisible( netObjectID, entry, staticObjectID );
                continue;
            }
            const float32 holdTimeoutSeconds = _settings._cellHoldTimeout.toSecondsFloat32(); // 누적기(`_heldSeconds`)와 같은 float 로 견준다
            const bool    bCrossedTimeout    = previousHeld < holdTimeoutSeconds && entry._heldSeconds >= holdTimeoutSeconds;
            if ( bCrossedTimeout == false )
                continue;
            if ( entry._netObject._staticID != 0 && _pWorld->findStaticObject( entry._netObject._staticID ) != 0 )
            {
                // 서로 다른 복제 객체가 한 셀 오브젝트를 가리킨다 — 서버 데이터 결함이다. 두 번째 묶기는 받지 않고 앞 복제 객체가 풀릴 때까지 보류한다(한 오브젝트에 두 주인 없음).
                SW_LOG_ERROR_ID( "MMOClientView.StaticObjectAlreadyBound", "MMOClientView: entity %# (static id %#) refused - its cell object is already bound to another entity", netObjectID,
                                 entry._netObject._staticID );
                continue;
            }
            if ( entry._netObject._staticID != 0 )
            {
                // 묶을 셀 오브젝트가 없다 — 스폰하면 셀이 오를 때 둘이 된다(언리얼도 풀지 못한 정적 NetGUID 는 스폰하지 않는다). 사라짐이 올 때까지 보류한다.
                SW_LOG_WARNING_ID( "MMOClientView.StaticNetObjectUnresolved", "MMOClientView: entity %# (static id %#) has no loaded cell object after %# s - still held", netObjectID,
                                   entry._netObject._staticID, holdTimeoutSeconds );
                continue;
            }
            // 셀이 끝내 오르지 않는다 — 서버의 나가는 반경이 이 클라이언트의 로딩 반경보다 큰 설정 결함일 수 있다. 영원히 숨기지 않고 보인다.
            SW_LOG_WARNING_ID( "MMOClientView.CellHoldTimedOut", "MMOClientView: entity %# waited %# s for its cell at (%#, %#) - shown without it", netObjectID,
                               holdTimeoutSeconds, entry._netObject._position._value._x, entry._netObject._position._value._z );
            makeVisible( netObjectID, entry, 0 );
        }
    }

    void MMOClientView::collectHeldIDs()
    {
        // 놓는 순서가 해시 순서에 달리지 않게 복제 객체 id 순으로 훑는다.
        _listScratchHeld.clear();
        for ( const auto& netObject : _mapNetObject )
        {
            if ( netObject.second._state == ClientNetObjectState::Held )
                _listScratchHeld.push_back( netObject.first );
        }
        VectorUtil::sort( _listScratchHeld );
    }

    bool MMOClientView::tryResolve( uint32 netObjectID, const MMONetObject& netObject, uint64& outStaticObjectID ) const
    {
        outStaticObjectID = 0;
        if ( _pWorld == nullptr )
            return netObject._staticID == 0; // 월드 없는 보기: 동적은 곧바로, 정적은 묶을 곳이 없다
        if ( netObject._staticID == 0 )
            return _pWorld->isPositionStreamed( netObject._position );
        const uint64 staticObjectID = _pWorld->findStaticObject( netObject._staticID );
        if ( staticObjectID == 0 )
            return false;
        const auto boundIter = _mapBoundObject.find( staticObjectID );
        if ( boundIter != _mapBoundObject.end() && boundIter->second != netObjectID )
            return false; // 다른 복제 객체가 이미 묶었다 — 두 번째 묶기는 받지 않는다
        outStaticObjectID = staticObjectID;
        return true;
    }

    void MMOClientView::makeVisible( uint32 netObjectID, ClientNetObject& entry, uint64 staticObjectID )
    {
        if ( staticObjectID != 0 )
            _mapBoundObject[staticObjectID] = netObjectID; // `tryResolve` 가 다른 주인이 없음을 봤다
        entry._state          = ClientNetObjectState::Visible;
        entry._staticObjectID = staticObjectID;
        _heldCount -= 1;
        _eventBuffer.push( MMOClientEvent{ netObjectID, staticObjectID != 0 ? MMOClientEvent::Type::Bound : MMOClientEvent::Type::Entered, staticObjectID } );
    }

    NetHandleResult MMOClientView::receive( NetMessageKey<NetMMOEnterMessage>, const NetMessageContext& /*context*/, const MMOEnterBody& body )
    {
        const uint32         tick = body._tick;
        vector<MMONetObject> listEntered; // 타입 번호가 모두 맞을 때만 적용한다 — 버리는 메시지의 앞부분이 보이는 목록에 들지 않게
        listEntered.reserve( body._listNetObject.size() );
        for ( const MMONetObjectEnterEntry& received : body._listNetObject )
        {
            // 상한은 신뢰 메시지(새로 보임 · 큰 상태)에서만 본다 — 비신뢰 갱신은 메시지 하나 안이라 늘 상한 안이다(`NetSendThrottleSettings::kMinObjectStateLimit`).
            if ( NetStateDelta::isOverStateLimit( received._update._listState.size() ) )
                return NetHandleResult::Malformed;
            optional<MMONetObject> netObject = MMOReplicatorInternal::toNetObject( received, _acceptedTypes );
            if ( netObject.has_value() == false )
                return NetHandleResult::Malformed;
            listEntered.push_back( std::move( *netObject ) );
        }
        for ( MMONetObject& netObject : listEntered )
        {
            const uint32 netObjectID   = netObject._netObjectID;
            const auto   netObjectIter = _mapNetObject.find( netObjectID );
            if ( netObjectIter != _mapNetObject.end() )
            {
                // 이미 아는 복제 객체의 새로 보임(순서가 뒤바뀐 재전송 등)은 상태만 새로 한다 — 한 id 는 보류 · 보임 중 하나이고 Entered · Bound 는 한 번이다.
                applyUpdate( tick, MMOReplicatorInternal::makePlacement( netObject ), &netObject._listState );
                continue;
            }
            if ( _pWorld == nullptr && netObject._staticID != 0 )
            {
                SW_LOG_ERROR_ID( "MMOClientView.StaticNetObjectWithoutWorld", "MMOClientView: entity %# is placed in a cell (static id %#) but no client world is set - held until a world or its leave",
                                 netObjectID, netObject._staticID );
            }
            ClientNetObject& entry = _mapNetObject.try_emplace( netObjectID, ClientNetObject{ std::move( netObject ) } ).first->second;
            entry._positionTick    = tick;
            entry._stateTick       = tick;
            entry._state           = ClientNetObjectState::Held;
            _heldCount += 1;
            uint64 staticObjectID = 0;
            if ( tryResolve( netObjectID, entry._netObject, staticObjectID ) )
                makeVisible( netObjectID, entry, staticObjectID ); // 셀이 이미 올라 있으면 기다리지 않는다. 아니면 `update` 가 놓는다
        }
        return NetHandleResult::Handled;
    }

    NetHandleResult MMOClientView::receive( NetMessageKey<NetMMOLeaveMessage>, const NetMessageContext& /*context*/, const MMOLeaveBody& body )
    {
        for ( const uint32 netObjectID : body._listNetObjectID )
        {
            const auto netObjectIter = _mapNetObject.find( netObjectID );
            if ( netObjectIter == _mapNetObject.end() )
                continue;
            const ClientNetObject& entry = netObjectIter->second;
            if ( entry._state == ClientNetObjectState::Held )
            {
                _heldCount -= 1; // 아직 놓지 않았다 — 알릴 것이 없다
            }
            else
            {
                const uint64 staticObjectID = entry._staticObjectID;
                if ( staticObjectID != 0 )
                    _mapBoundObject.erase( staticObjectID );
                _eventBuffer.push( MMOClientEvent{ netObjectID, staticObjectID != 0 ? MMOClientEvent::Type::Unbound : MMOClientEvent::Type::Left, staticObjectID } );
            }
            _mapNetObject.erase( netObjectIter );
        }
        return NetHandleResult::Handled;
    }

    NetHandleResult MMOClientView::receive( NetMessageKey<NetMMOUpdateMessage>, const NetMessageContext& /*context*/, const MMOUpdateBody& body )
    {
        for ( const MMONetObjectUpdateEntry& update : body._listNetObject )
        {
            applyUpdate( body._tick, update._placement, &update._listState );
        }
        for ( const MMONetObjectPositionEntry& placement : body._listPosition )
        {
            applyUpdate( body._tick, placement, nullptr );
        }
        return NetHandleResult::Handled;
    }

    NetHandleResult MMOClientView::receive( NetMessageKey<NetMMOLargeStateMessage>, const NetMessageContext& /*context*/, const MMOLargeStateBody& body )
    {
        const uint32 tick             = body._tick;
        const auto   findEntryForTick = [this, tick]( uint32 netObjectID ) -> ClientNetObject*
        {
            const auto netObjectIter = _mapNetObject.find( netObjectID );
            if ( netObjectIter == _mapNetObject.end() )
                return nullptr; // 이미 보이지 않게 된 복제 객체다
            if ( tick >= netObjectIter->second._stateTick )
                return &netObjectIter->second;
            _staleUpdateCount.add(); // 상태가 작아져 비신뢰로 온 더 새 갱신이 앞질렀다. 서버는 그 뒤의 큰 상태를 통째로 보낸다
            return nullptr;
        };
        // 조각이 모두 맞을 때만 적용한다 — 버리는 메시지의 앞부분이 보이는 상태에 들지 않게.
        vector<pair<ClientNetObject*, vector<uint8>>> listPatched;
        listPatched.reserve( body._listDelta.size() );
        for ( const MMOLargeStateDeltaEntry& changed : body._listDelta )
        {
            ClientNetObject* const pEntry = findEntryForTick( changed._netObjectID );
            if ( pEntry == nullptr )
                continue;
            vector<uint8> state = pEntry->_netObject._listState;
            if ( changed._delta.tryApply( state ) == false )
                return NetHandleResult::Malformed;
            listPatched.emplace_back( pEntry, std::move( state ) );
        }
        for ( const MMOLargeStateEntry& full : body._listFull )
        {
            if ( NetStateDelta::isOverStateLimit( full._listState.size() ) )
                return NetHandleResult::Malformed;
            ClientNetObject* const pEntry = findEntryForTick( full._netObjectID );
            if ( pEntry != nullptr )
                listPatched.emplace_back( pEntry, full._listState );
        }
        for ( pair<ClientNetObject*, vector<uint8>>& patched : listPatched )
        {
            ClientNetObject& entry      = *patched.first;
            entry._stateTick            = tick;
            entry._netObject._listState = std::move( patched.second );
            notifyUpdated( entry );
        }
        return NetHandleResult::Handled;
    }

    void MMOClientView::applyUpdate( uint32 tick, const MMONetObjectPositionEntry& placement, const vector<uint8>* pState )
    {
        const auto netObjectIter = _mapNetObject.find( placement._netObjectID );
        if ( netObjectIter == _mapNetObject.end() )
            return;
        ClientNetObject& entry          = netObjectIter->second;
        const bool       bNewerPosition = tick >= entry._positionTick;
        const bool       bNewerState    = pState != nullptr && tick >= entry._stateTick;
        if ( bNewerPosition )
        {
            entry._positionTick        = tick;
            entry._netObject._position = AbsolutePosition{ placement._position };
        }
        if ( bNewerState )
        {
            entry._stateTick            = tick;
            entry._netObject._listState = *pState; // 복사 대입은 항목의 용량을 재사용한다
        }
        if ( bNewerPosition || bNewerState )
            notifyUpdated( entry );
        else
            _staleUpdateCount.add();
    }

    void MMOClientView::notifyUpdated( const ClientNetObject& entry )
    {
        if ( entry._state == ClientNetObjectState::Visible )
            _eventBuffer.push( MMOClientEvent{ entry._netObject._netObjectID, MMOClientEvent::Type::Updated, entry._staticObjectID } );
    }

    void MMOClientView::pollEvents( vector<MMOClientEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    const MMONetObject* MMOClientView::findNetObject( uint32 netObjectID ) const
    {
        const auto netObjectIter = _mapNetObject.find( netObjectID );
        return netObjectIter != _mapNetObject.end() && netObjectIter->second._state == ClientNetObjectState::Visible ? &netObjectIter->second._netObject : nullptr;
    }
} // namespace sw
