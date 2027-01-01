#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Housing/NetHousingMessage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Network/Session/NetStateDelta.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct NetHousingMessageInternal
        {
            static constexpr int32 kChunkHeaderBytes = 64; ///< 조각 메시지의 머리(종류 · 해시 · 주인 · 잔액 · 크기 · 자리 · 길이)의 넉넉한 상한
            /** @brief 다시 맞추기 요청에 첫 조각이 오지 않을 때 다시 보내기까지의 클라이언트 갱신 수입니다(60 Hz 로 2 초). 서버는 틱 요청 상한을 넘은 요청을 답 없이 버린다. */
            static constexpr int32 kSnapshotRetryUpdateCount = 120;
            /** @brief 클라이언트가 아직 없는 부지의 일(상태 · 델타)을 들고 있는 상한입니다. 넘으면 모두 버리고 부지 해시만 남겨, 부지가 생길 때 상태를 다시 받는다(해시 목록은 서버가 보낸 부지 수만큼 자란다). */
            static constexpr size_t kMaxHeldOps = 64;
            static_assert( NetHousingMessage::kSnapshotChunkBytes + kChunkHeaderBytes <= NetConnection::kMaxReliableMessageSize, "a snapshot chunk must fit one reliable message" );

            static uint64 computeIDHash( const hashed_string& id ) { return static_cast<uint64>( id.getHash() ); }

            static uint64 computePlotHash( const HousingNetPlotRef& plot ) { return computeIDHash( plot._pLayout->getSettings()._plotID ); }
            static uint64 computePartHash( const HousingPartDef& part ) { return computeIDHash( part._id ); }

            /** @brief 부지 목록에서 id 해시가 같은 부지의 자리입니다. */
            static optional<size_t> findPlotIndex( const vector<HousingNetPlotRef>& listPlot, uint64 plotHash ) { return VectorUtil::findIndexBy<&computePlotHash>( listPlot, plotHash ); }

            /** @brief 카탈로그에서 id 해시가 같은 부품입니다. 받은 글을 인턴하지 않으려고 해시로 찾는다. */
            static const HousingPartDef* findPart( const HousingPartCatalog& catalog, uint64 partHash ) { return VectorUtil::findBy<&computePartHash>( catalog.getParts(), partHash ); }

            static HousingTransformNetState makeNetState( const HousingTransform& transform ) { return HousingTransformNetState{ transform._position, transform._level, transform._yaw }; }
            static HousingTransform         makeTransform( const HousingTransformNetState& state ) { return HousingTransform{ state._position, state._level, state._yaw }; }

            static HousingPlotOwner computeOwner( uint64 owner, uint64 recipient )
            {
                if ( owner == HousingOwnerID::kNone )
                    return HousingPlotOwner::None;
                return owner == recipient ? HousingPlotOwner::Self : HousingPlotOwner::Other;
            }

            static HousingDeltaPlacement makeDeltaPlacement( const HousingPlacement& placement )
            {
                return HousingDeltaPlacement{ placement._placementID, computeIDHash( placement._partID ), placement._partVersion, placement._bSwitchedOn, makeNetState( placement._transform ) };
            }

            static int64 readFunds( const HousingNetPlotRef& plot ) { return plot._pWallet->getBalance( plot._pLayout->getCatalog()->getRoot()._currency ); }

            static bool isSamePlacement( const HousingPlacement& lhs, const HousingPlacement& rhs )
            {
                return lhs._partID == rhs._partID && lhs._partVersion == rhs._partVersion && lhs._transform == rhs._transform && lhs._bSwitchedOn == rhs._bSwitchedOn;
            }

            // 편집 종류별 일. 닿을 자리(`collect*`)는 거리를 볼 자리를 모으고, 적용(`apply*`)은 부지 배치를 고친다.
            static HousingPlaceResult collectNothing( const HousingEditBody&, HousingEditRequest&, HousingLayout&, vector<HousingTransform>& ) { return HousingPlaceResult::Ok; }
            static HousingPlaceResult collectPlaceTarget( const HousingEditBody& edit, HousingEditRequest& inoutRequest, HousingLayout& layout, vector<HousingTransform>& outListTransform )
            {
                const HousingPartDef* pPart = findPart( *layout.getCatalog(), edit._partHash );
                if ( pPart == nullptr )
                    return HousingPlaceResult::UnknownPart;
                inoutRequest._candidate._partID        = pPart->_id;
                const HousingPlacementValidation check = layout.evaluate( inoutRequest._candidate );
                if ( check._result != HousingPlaceResult::Ok )
                    return check._result;
                outListTransform.push_back( check._transform ); // 스냅한 자리
                return HousingPlaceResult::Ok;
            }
            static HousingPlaceResult collectPlacement( const HousingEditBody& edit, HousingEditRequest&, HousingLayout& layout, vector<HousingTransform>& outListTransform )
            {
                const HousingPlacement* pPlacement = layout.findPlacement( edit._placementID );
                if ( pPlacement == nullptr )
                    return HousingPlaceResult::UnknownPlacement;
                outListTransform.push_back( pPlacement->_transform );
                return HousingPlaceResult::Ok;
            }
            static HousingPlaceResult collectMoveTargets( const HousingEditBody& edit, HousingEditRequest& inoutRequest, HousingLayout& layout, vector<HousingTransform>& outListTransform )
            {
                const HousingPlaceResult result = collectPlacement( edit, inoutRequest, layout, outListTransform );
                if ( result == HousingPlaceResult::Ok )
                    outListTransform.push_back( inoutRequest._candidate._transform );
                return result;
            }
            static HousingPlaceResult collectUndoTargets( const HousingEditBody&, HousingEditRequest&, HousingLayout& layout, vector<HousingTransform>& outListTransform )
            {
                layout.collectHistoryTargets( false, outListTransform );
                return HousingPlaceResult::Ok;
            }
            static HousingPlaceResult collectRedoTargets( const HousingEditBody&, HousingEditRequest&, HousingLayout& layout, vector<HousingTransform>& outListTransform )
            {
                layout.collectHistoryTargets( true, outListTransform );
                return HousingPlaceResult::Ok;
            }

            static HousingPlaceResult applyNothing( const HousingEditRequest&, HousingLayout&, uint32& ) { return HousingPlaceResult::UnknownPlacement; }
            static HousingPlaceResult applyPlace( const HousingEditRequest& request, HousingLayout& layout, uint32& outPlacementID ) { return layout.place( request._candidate, outPlacementID ); }
            static HousingPlaceResult applyRemove( const HousingEditRequest& request, HousingLayout& layout, uint32& ) { return layout.remove( request._placementID ); }
            static HousingPlaceResult applyMove( const HousingEditRequest& request, HousingLayout& layout, uint32& )
            {
                return layout.move( request._placementID, request._candidate._transform, request._candidate._mode );
            }
            static HousingPlaceResult applyUndo( const HousingEditRequest&, HousingLayout& layout, uint32& ) { return layout.undo(); }
            static HousingPlaceResult applyRedo( const HousingEditRequest&, HousingLayout& layout, uint32& ) { return layout.redo(); }
            static HousingPlaceResult applyExpand( const HousingEditRequest&, HousingLayout& layout, uint32& ) { return layout.expand(); }
            static HousingPlaceResult applyOpenVisit( const HousingEditRequest&, HousingLayout& layout, uint32& )
            {
                layout.setOpenToVisitors( true );
                return HousingPlaceResult::Ok;
            }
            static HousingPlaceResult applyCloseVisit( const HousingEditRequest&, HousingLayout& layout, uint32& )
            {
                layout.setOpenToVisitors( false );
                return HousingPlaceResult::Ok;
            }
        };

        /** @brief 편집 종류 하나의 줄입니다. */
        struct HousingEditOpInfo
        {
            HousingPlaceResult ( *_pCollectReach )( const HousingEditBody&, HousingEditRequest&, HousingLayout&, vector<HousingTransform>& );
            HousingPlaceResult ( *_pApply )( const HousingEditRequest&, HousingLayout&, uint32& );
        };

        using Internal = NetHousingMessageInternal;
        // `Claim` · `Visit` 은 주인이 아닌 연결의 일이라 `evaluateEdit` 이 표를 보기 전에 끝낸다.
        constexpr auto kArrHousingEditOp = EnumArray<HousingEditOp, HousingEditOpInfo>::makeKeyed( {
            {     HousingEditOp::Claim,    { &Internal::collectNothing, &Internal::applyNothing }},
            {     HousingEditOp::Place,  { &Internal::collectPlaceTarget, &Internal::applyPlace }},
            {    HousingEditOp::Remove,   { &Internal::collectPlacement, &Internal::applyRemove }},
            {      HousingEditOp::Move,   { &Internal::collectMoveTargets, &Internal::applyMove }},
            {      HousingEditOp::Undo,   { &Internal::collectUndoTargets, &Internal::applyUndo }},
            {      HousingEditOp::Redo,   { &Internal::collectRedoTargets, &Internal::applyRedo }},
            {    HousingEditOp::Expand,     { &Internal::collectNothing, &Internal::applyExpand }},
            { HousingEditOp::OpenVisit,  { &Internal::collectNothing, &Internal::applyOpenVisit }},
            {HousingEditOp::CloseVisit, { &Internal::collectNothing, &Internal::applyCloseVisit }},
            {     HousingEditOp::Visit,    { &Internal::collectNothing, &Internal::applyNothing }},
        } );
    } // namespace

    HousingReplicationServer::HousingReplicationServer()
        : _listPlot{}
        , _listPending{}
        , _listSnapshotRequest{}
        , _listTransfer{}
        , _listLoad{}
        , _listJoined{}
        , _listClosed{}
        , _listConnected{}
        , _listReachTarget{}
        , _config{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
    {
    }

    bool HousingReplicationServer::initialize( INetPeers* pHost, const Desc& config )
    {
        if ( pHost == nullptr || config._maxRequestsPerTick <= 0 )
        {
            SW_LOG_ERROR_ID( "HousingReplication.ServerConfigInvalid", "Housing server: a host and a positive request limit per tick are required (got %#) - the server does not start",
                             config._maxRequestsPerTick );
            return false;
        }
        _pHost  = pHost;
        _config = config;
        _listPlot.clear();
        _listPending.clear();
        _listSnapshotRequest.clear();
        _listTransfer.clear();
        _listLoad.clear();
        _listJoined.clear();
        _listClosed.clear();
        _stats = HousingReplicationStats{};
        return true;
    }

    HousingReplicationServer::PlotEntry& HousingReplicationServer::getOrCreateEntry( uint64 plotHash )
    {
        if ( PlotEntry* pEntry = VectorUtil::findIf( _listPlot, [plotHash]( const PlotEntry& entry )
        { return entry._plotHash == plotHash; } ) )
            return *pEntry;
        PlotEntry entry;
        entry._plotHash = plotHash;
        _listPlot.push_back( std::move( entry ) );
        return _listPlot.back();
    }

    uint64 HousingReplicationServer::findCallerOwner( int32 connectionID ) const
    {
        return HousingOwnerID::makeForConnection( _pHost->getConnectionPrincipal( connectionID ), connectionID );
    }

    bool HousingReplicationServer::acceptRequest( int32 connectionID )
    {
        ConnectionLoad* pLoad = VectorUtil::findIf( _listLoad, [connectionID]( const ConnectionLoad& load )
        { return load._connectionID == connectionID; } );
        if ( pLoad == nullptr )
        {
            _listLoad.push_back( ConnectionLoad{ connectionID, 0 } );
            pLoad = &_listLoad.back();
        }
        if ( pLoad->_queuedCount >= _config._maxRequestsPerTick )
            return false; // 끊지 않는다 — 지연 뒤 몰아 온 정상 요청일 수 있다
        ++pLoad->_queuedCount;
        return true;
    }

    NetHandleResult HousingReplicationServer::receive( NetMessageKey<NetHousingEditMessage>, const NetMessageContext& context, const HousingEditBody& body )
    {
        ++_stats._editCount;
        if ( acceptRequest( context._connectionID ) == false )
        {
            reply( context._connectionID, body._requestID, body._plotHash, HousingPlaceResult::RateLimited, 0 );
            return NetHandleResult::Handled;
        }
        _listPending.push_back( PendingEdit{ body, context._connectionID } );
        return NetHandleResult::Handled;
    }

    NetHandleResult HousingReplicationServer::receive( NetMessageKey<NetHousingSnapshotRequestMessage>, const NetMessageContext& context, const HousingSnapshotRequestBody& body )
    {
        const uint64 plotHash = body._plotHash;
        const bool   bQueued  = ContainerUtil::containsIf( _listSnapshotRequest, [&context, plotHash]( const SnapshotRequestEntry& entry )
        { return entry._connectionID == context._connectionID && entry._plotHash == plotHash; } );
        // 그 부지의 상태를 이미 보내는 중이면 그것이 답이다 — 받으면 전송을 처음부터 다시 해 끝나지 않을 수 있다
        const bool bAnswered = bQueued || hasTransfer( plotHash, context._connectionID );
        if ( bAnswered == false && acceptRequest( context._connectionID ) )
            _listSnapshotRequest.push_back( SnapshotRequestEntry{ plotHash, context._connectionID } );
        return NetHandleResult::Handled; // 넘친 다시 맞추기 요청은 답 없이 버린다 — 첫 조각이 오지 않으면 클라이언트가 `kSnapshotRetryUpdateCount` 갱신 뒤 다시 보낸다
    }

    void HousingReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        VectorUtil::addUnique( _listJoined, connectionID );
    }

    void HousingReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        (void)VectorUtil::removeValue( _listJoined, connectionID );
        (void)VectorUtil::removeIf( _listPending, [connectionID]( const PendingEdit& edit )
        { return edit._connectionID == connectionID; } );
        (void)VectorUtil::removeIf( _listSnapshotRequest, [connectionID]( const SnapshotRequestEntry& entry )
        { return entry._connectionID == connectionID; } );
        (void)VectorUtil::removeIf( _listTransfer, [connectionID]( const Transfer& transfer )
        { return transfer._connectionID == connectionID; } );
        // 계정 주인은 남는다(다시 붙으면 같은 주인). 세션 주인은 다음 update 에서 푼다 — 부지 포인터는 update 동안만 빌린다.
        _listClosed.push_back( connectionID );
    }

    void HousingReplicationServer::releaseClosedOwners( const vector<HousingNetPlotRef>& listPlot )
    {
        for ( const int32 connectionID : _listClosed )
        {
            const uint64 sessionOwner = HousingOwnerID::makeForConnection( HousingOwnerID::kNone, connectionID ); // 계정 없는 연결의 주체
            for ( const HousingNetPlotRef& plot : listPlot )
            {
                if ( *plot._pOwner != sessionOwner )
                    continue;
                *plot._pOwner = HousingOwnerID::kNone;
                plot._pLayout->clearHistory();
                plot._pLayout->setOpenToVisitors( false ); // 주인 없는 부지는 방문을 받지 않는다
            }
        }
        _listClosed.clear();
    }

    void HousingReplicationServer::update( const vector<HousingNetPlotRef>& listPlot )
    {
        using Internal = NetHousingMessageInternal;
        if ( _pHost == nullptr )
            return;
        releaseClosedOwners( listPlot );
        // 판정은 받은 순서대로 — 같은 칸을 두 연결이 다투면 먼저 온 쪽이 이긴다.
        vector<PendingEdit> listPending = std::move( _listPending );
        _listPending.clear();
        _listLoad.clear();
        for ( const PendingEdit& edit : listPending )
        {
            uint32                   placementID = 0;
            const HousingPlaceResult result      = evaluateEdit( edit, listPlot, placementID );
            if ( result == HousingPlaceResult::Ok )
                ++_stats._appliedCount;
            reply( edit._connectionID, edit._body._requestID, edit._body._plotHash, result, placementID );
        }
        _pHost->collectInWorld( _listConnected );
        vector<int32> listFresh;
        for ( const HousingNetPlotRef& plot : listPlot )
        {
            const uint64 plotHash = Internal::computeIDHash( plot._pLayout->getSettings()._plotID );
            // 처음 받는 연결 — 늦게 들어왔거나 다시 맞추기를 요청했다.
            listFresh = _listJoined;
            for ( const SnapshotRequestEntry& request : _listSnapshotRequest )
            {
                if ( request._plotHash == plotHash )
                    VectorUtil::addUnique( listFresh, request._connectionID );
            }
            sendPlotChanges( getOrCreateEntry( plotHash ), plot, listFresh );
        }
        _listJoined.clear();
        _listSnapshotRequest.clear();
        sendTransfers();
    }

    void HousingReplicationServer::sendPlotChanges( PlotEntry& entry, const HousingNetPlotRef& plot, const vector<int32>& listFresh )
    {
        using Internal                                = NetHousingMessageInternal;
        const HousingLayout&            layout        = *plot._pLayout;
        const vector<HousingPlacement>& listPlacement = layout.getPlacements();
        const int64                     funds         = Internal::readFunds( plot );
        const uint64                    owner         = *plot._pOwner;
        const bool                      bChanged      = entry._bSent == SW_FALSE || entry._sentRevision != layout.getRevision() || entry._sentFunds != funds || entry._sentOwner != owner;
        if ( bChanged == false && listFresh.empty() )
            return;
        // 배치가 그대로인 갱신(잔액 · 주인만 바뀜, 새 연결)은 배치 목록을 견주지도 베끼지도 않는다.
        const bool bPlacementsChanged = entry._bSent == SW_FALSE || entry._sentRevision != layout.getRevision();
        // 상태 바이트는 조각 전송이 하나라도 있을 때만 만든다(큰 부지를 편집마다 통째로 쓰지 않는다).
        // 이번 갱신의 연결들은 한 벌을 나눠 든다 — 연결마다 베끼면 함께 들어온 연결 수 × 부지 상태만큼 잡는다.
        shared_ptr<const vector<uint8>> pBytes;
        const auto                      readBytes = [&layout, &pBytes]() -> const shared_ptr<const vector<uint8>>&
        {
            if ( pBytes == nullptr )
            {
                vector<uint8> bytes;
                (void)StateIO::writeBytes( layout, bytes ); // 쓰기 실패는 빈 바이트로 남는다 — 레이아웃은 버전을 늘 싣는 값이라 `startTransfer` 가 빈 바이트를 실패로 거절한다
                pBytes = sw::make_shared<const vector<uint8>>( std::move( bytes ) );
            }
            return pBytes;
        };
        const bool bSendWhole = entry._bSent == SW_TRUE && entry._sentStateRevision != layout.getStateRevision();
        // 처음 받는 연결과 상태를 아직 받지 않은 부지는 조각 전송이다.
        for ( const int32 connectionID : _listConnected )
        {
            const bool bFresh = entry._bSent == SW_FALSE || VectorUtil::contains( listFresh, connectionID );
            if ( bFresh )
                startTransfer( plot, entry._plotHash, connectionID, readBytes() );
        }
        if ( bChanged && entry._bSent == SW_TRUE )
        {
            // 델타: 마지막으로 보낸 배치와 지금 배치를 id 순서로 견준다(둘 다 오름차순).
            HousingPlotDeltaBody body;
            body._plotHash                            = entry._plotHash;
            body._funds                               = funds;
            body._nextPlacementID                     = layout.getNextPlacementID();
            size_t                          sentIndex = 0;
            size_t                          nowIndex  = 0;
            const vector<HousingPlacement>& listSent  = entry._listSentPlacement;
            const size_t                    sentCount = bPlacementsChanged ? listSent.size() : 0; // 배치가 그대로면 견줄 것이 없다
            const size_t                    nowCount  = bPlacementsChanged ? listPlacement.size() : 0;
            while ( sentIndex < sentCount || nowIndex < nowCount )
            {
                const bool bSentOnly = nowIndex == listPlacement.size() ||
                                       ( sentIndex < listSent.size() && listSent[sentIndex]._placementID < listPlacement[nowIndex]._placementID );
                if ( bSentOnly )
                {
                    body._listRemovedID.push_back( listSent[sentIndex++]._placementID );
                    continue;
                }
                const bool bNowOnly = sentIndex == listSent.size() || listPlacement[nowIndex]._placementID < listSent[sentIndex]._placementID;
                if ( bNowOnly || Internal::isSamePlacement( listSent[sentIndex], listPlacement[nowIndex] ) == false )
                    body._listUpsert.push_back( Internal::makeDeltaPlacement( listPlacement[nowIndex] ) );
                if ( bNowOnly == false )
                    ++sentIndex;
                ++nowIndex;
            }
            // 바뀐 것이 본문의 개수 상한보다 많으면 써 보지 않고 조각 전송이다
            constexpr size_t kMaxEntries = static_cast<size_t>( NetHousingMessage::kMaxDeltaEntries );
            const bool       bTooMany    = body._listRemovedID.size() > kMaxEntries || body._listUpsert.size() > kMaxEntries;
            const bool       bAllWhole   = bSendWhole || bTooMany;
            for ( const int32 connectionID : _listConnected )
            {
                if ( VectorUtil::contains( listFresh, connectionID ) )
                    continue;
                if ( bAllWhole || hasTransfer( entry._plotHash, connectionID ) )
                {
                    startTransfer( plot, entry._plotHash, connectionID, readBytes() ); // 델타에 없는 것이 바뀌었거나 보내던 상태가 낡았다 — 새 상태로 처음부터
                    continue;
                }
                body._owner = Internal::computeOwner( owner, findCallerOwner( connectionID ) );
                if ( _writer.writeMessage<NetHousingMessage::Table, NetHousingPlotDeltaMessage>( body ) == false )
                {
                    // 서버 레이아웃이 받아 준 배치가 와이어 범위 밖이다 — 레이아웃과 와이어 선언의 어긋남(결함)이다. 상태 바이트(범위 없는 레이아웃 저장 꼴)로 보낸다.
                    SW_LOG_ERROR_ID( "HousingReplication.PlacementOutsideWireRange", "HousingReplication: a placement of plot %# is outside the wire transform range - sent as a full state", entry._plotHash );
                    startTransfer( plot, entry._plotHash, connectionID, readBytes() );
                    continue;
                }
                if ( _writer.getByteCount() > NetHousingMessage::kMaxDeltaBytes )
                {
                    startTransfer( plot, entry._plotHash, connectionID, readBytes() ); // 바뀐 것이 많다 — 조각 전송이 창을 나눠 쓴다
                    continue;
                }
                if ( _writer.send( *_pHost, NetSendTarget::connection( connectionID ) ) )
                    ++_stats._deltaSentCount;
                else
                    ++_stats._sendFailedCount;
            }
        }
        entry._bSent             = SW_TRUE;
        entry._sentRevision      = layout.getRevision();
        entry._sentStateRevision = layout.getStateRevision();
        entry._sentFunds         = funds;
        entry._sentOwner         = owner;
        if ( bPlacementsChanged )
            entry._listSentPlacement = listPlacement;
    }

    bool HousingReplicationServer::hasTransfer( uint64 plotHash, int32 connectionID ) const
    {
        return ContainerUtil::containsIf( _listTransfer, [plotHash, connectionID]( const Transfer& transfer )
        { return transfer._plotHash == plotHash && transfer._connectionID == connectionID; } );
    }

    void HousingReplicationServer::startTransfer( const HousingNetPlotRef& plot, uint64 plotHash, int32 connectionID, const shared_ptr<const vector<uint8>>& pBytes )
    {
        using Internal             = NetHousingMessageInternal;
        const vector<uint8>& bytes = *pBytes;
        if ( bytes.empty() )
        {
            SW_LOG_ERROR_ID( "HousingReplication.PlotStateWriteFailed", "Housing server: the state of plot '%#' could not be written - it is not sent", plot._pLayout->getSettings()._plotID.c_str() );
            ++_stats._sendFailedCount;
            return;
        }
        const int32 maxStateBytes = NetStateDelta::getMaxSplitStateBytes();
        if ( bytes.size() > static_cast<size_t>( maxStateBytes ) )
        {
            SW_LOG_ERROR_ID( "HousingReplication.PlotStateTooLarge", "Housing server: the state of plot '%#' is %# bytes, over the limit %# - it is not sent",
                             plot._pLayout->getSettings()._plotID.c_str(), bytes.size(), maxStateBytes );
            ++_stats._sendFailedCount;
            return;
        }
        (void)VectorUtil::removeIf( _listTransfer, [plotHash, connectionID]( const Transfer& transfer )
        { return transfer._plotHash == plotHash && transfer._connectionID == connectionID; } );
        Transfer transfer;
        transfer._pBytes       = pBytes;
        transfer._plotHash     = plotHash;
        transfer._funds        = Internal::readFunds( plot );
        transfer._connectionID = connectionID;
        transfer._owner        = Internal::computeOwner( *plot._pOwner, findCallerOwner( connectionID ) );
        _listTransfer.push_back( std::move( transfer ) );
    }

    void HousingReplicationServer::sendTransfers()
    {
        HousingPlotSnapshotBody body; // 조각마다 새로 만들지 않고 _chunk 용량을 이어 쓴다
        for ( Transfer& transfer : _listTransfer )
        {
            const vector<uint8>& bytes     = *transfer._pBytes;
            const int32          totalSize = static_cast<int32>( bytes.size() );
            do
            {
                const int32 chunkSize = MathUtil::min( NetHousingMessage::kSnapshotChunkBytes, totalSize - transfer._offset );
                body._plotHash        = transfer._plotHash;
                body._owner           = transfer._owner;
                body._funds           = transfer._funds;
                body._totalSize       = totalSize;
                body._offset          = transfer._offset;
                body._chunk.assign( bytes.begin() + transfer._offset, bytes.begin() + transfer._offset + chunkSize );
                if ( _writer.writeMessage<NetHousingMessage::Table, NetHousingPlotSnapshotMessage>( body ) == false )
                    break; // 상태가 비었거나 주인 값이 틀렸다 — 오류 로그가 남았다
                // 창이 차면 닫지 않고 다음 틱에 잇는다(조각 여럿을 한 틱에 밀어 넣으면 신뢰 창을 넘는다).
                if ( _writer.send( *_pHost, NetSendTarget::connection( transfer._connectionID ), NetSendMode::failOnFull() ) == 0 )
                    break;
                ++_stats._snapshotChunkCount;
                transfer._offset += chunkSize;
            } while ( transfer._offset < totalSize );
        }
        (void)VectorUtil::removeIf( _listTransfer, []( const Transfer& transfer )
        { return transfer._offset >= static_cast<int32>( transfer._pBytes->size() ); } );
    }

    HousingPlaceResult HousingReplicationServer::evaluateEdit( const PendingEdit& pending, const vector<HousingNetPlotRef>& listPlot, uint32& outPlacementID )
    {
        using Internal                   = NetHousingMessageInternal;
        const HousingEditBody& edit      = pending._body;
        const optional<size_t> plotIndex = Internal::findPlotIndex( listPlot, edit._plotHash );
        if ( plotIndex.has_value() == false )
            return HousingPlaceResult::UnknownPlot;
        const HousingNetPlotRef& plot        = listPlot[*plotIndex];
        HousingLayout&           layout      = *plot._pLayout;
        PlotEntry&               entry       = getOrCreateEntry( edit._plotHash );
        const uint64             callerOwner = findCallerOwner( pending._connectionID );
        if ( edit._op == HousingEditOp::Claim )
        {
            if ( *plot._pOwner == callerOwner )
                return HousingPlaceResult::Ok;
            const bool bOwnsAnother = ContainerUtil::containsIf( listPlot, [callerOwner]( const HousingNetPlotRef& other )
            { return *other._pOwner == callerOwner; } );
            if ( *plot._pOwner != HousingOwnerID::kNone || bOwnsAnother )
                return HousingPlaceResult::NotOwner; // 남의 부지이거나 이 주체가 이미 다른 부지를 가졌다
            const HousingPlaceResult bought = layout.buyPlot();
            if ( bought != HousingPlaceResult::Ok )
                return bought;
            *plot._pOwner = callerOwner;
            layout.clearHistory();
            return HousingPlaceResult::Ok;
        }
        if ( edit._op == HousingEditOp::Visit )
            return *plot._pOwner == callerOwner ? HousingPlaceResult::Ok : layout.visit( callerOwner ); // 제 부지는 세지 않는다
        if ( *plot._pOwner != callerOwner )
            return HousingPlaceResult::NotOwner;
        // 편집이 건드릴 자리를 모아 거리를 본다 — 스냅한 자리(놓기), 대상의 지금 자리와 닿을 자리(치우기 · 옮기기), 이력 칸의 자리(되돌리기 · 다시 하기).
        _listReachTarget.clear();
        vector<HousingTransform> listTransform;
        HousingEditRequest       request;
        request._op                        = edit._op;
        request._candidate._transform      = Internal::makeTransform( edit._transform );
        request._candidate._mode           = edit._mode;
        request._placementID               = edit._placementID;
        const HousingPlaceResult collected = kArrHousingEditOp[edit._op]._pCollectReach( edit, request, layout, listTransform );
        if ( collected != HousingPlaceResult::Ok )
            return collected;
        for ( const HousingTransform& transform : listTransform )
        {
            _listReachTarget.push_back( layout.computeLocalPosition( transform ) );
        }
        if ( isWithinReach( entry, plot, pending._connectionID, _listReachTarget ) == false )
            return HousingPlaceResult::OutOfReach;
        return request.applyTo( layout, outPlacementID );
    }

    HousingPlaceResult HousingEditRequest::applyTo( HousingLayout& layout, uint32& outPlacementID ) const
    {
        return kArrHousingEditOp[_op]._pApply( *this, layout, outPlacementID );
    }

    bool HousingReplicationServer::isWithinReach( PlotEntry& entry, const HousingNetPlotRef& plot, int32 connectionID, const vector<float3>& listLocal ) const
    {
        const float32 maxReach = plot._pLayout->getSettings()._maxReach;
        if ( maxReach <= 0.0f || listLocal.empty() )
            return true;
        if ( _config._callerLocator.isBound() == false )
        {
            if ( entry._bReachErrorLogged == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "HousingReplication.NoCallerLocator", "Housing server: plot '%#' limits reach to %# m but the game gave no caller locator - every edit is refused",
                                 plot._pLayout->getSettings()._plotID.c_str(), maxReach );
            }
            entry._bReachErrorLogged = SW_TRUE;
            return false;
        }
        AbsolutePosition caller{};
        if ( _config._callerLocator( connectionID, caller ) == false )
            return false; // 서버가 이 연결의 자리를 모른다 — 클라이언트 값으로 대신하지 않는다
        for ( const float3& local : listLocal )
        {
            const float3 target = ( plot._origin + local )._value;
            if ( float3::getHorizontalDistanceSquared( caller._value, target ) > maxReach * maxReach )
                return false;
        }
        return true;
    }

    void HousingReplicationServer::reply( int32 connectionID, uint32 requestID, uint64 plotHash, HousingPlaceResult result, uint32 placementID )
    {
        if ( result != HousingPlaceResult::Ok )
            ++_stats._rejectedCount;
        HousingReplyBody body;
        body._requestID   = requestID;
        body._plotHash    = plotHash;
        body._result      = result;
        body._placementID = placementID;
        const bool bSent  = _writer.writeMessage<NetHousingMessage::Table, NetHousingReplyMessage>( body ) && _writer.send( *_pHost, NetSendTarget::connection( connectionID ) );
        if ( bSent == false )
            ++_stats._sendFailedCount;
    }

    HousingReplicationClient::HousingReplicationClient()
        : _listOp{}
        , _listAssembly{}
        , _listAwaitingSnapshot{}
        , _listStalePlot{}
        , _listReply{}
        , _listOwner{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
        , _requestIDAllocator{}
        , _bServerReached{ SW_FALSE }
    {
    }

    void HousingReplicationClient::initialize( INetPeers* pHost )
    {
        _pHost = pHost;
        _listOp.clear();
        _listAssembly.clear();
        _listAwaitingSnapshot.clear();
        _listStalePlot.clear();
        _listReply.clear();
        _listOwner.clear();
        _stats = HousingReplicationStats{};
        _requestIDAllocator.restore( 1 );
        _bServerReached = SW_FALSE;
    }

    bool HousingReplicationClient::pollAwaitingServer()
    {
        if ( _pHost != nullptr && _pHost->isInWorld( 0 ) )
            _bServerReached = SW_TRUE;
        return _bServerReached == SW_FALSE;
    }

    void HousingReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _listOp.clear();
        _listAssembly.clear();
        _listAwaitingSnapshot.clear();
        _listStalePlot.clear();
    }

    uint32 HousingReplicationClient::sendEdit( const hashed_string& plotID, const HousingEditRequest& request )
    {
        using Internal = NetHousingMessageInternal;
        if ( _pHost == nullptr || request._op >= HousingEditOp::Count )
            return 0;
        HousingEditBody body;
        body._requestID = _requestIDAllocator.getNextValue();
        body._plotHash  = Internal::computeIDHash( plotID );
        body._op        = request._op;
        if ( request._op == HousingEditOp::Place )
            body._partHash = Internal::computeIDHash( request._candidate._partID );
        body._placementID = request._placementID;
        body._transform   = Internal::makeNetState( request._candidate._transform );
        body._mode        = request._candidate._mode;
        if ( _writer.writeMessage<NetHousingMessage::Table, NetHousingEditMessage>( body ) == false )
            return 0; // 서버가 깨진 메시지로 볼 범위 밖 변환은 보내지 않는다
        if ( _writer.send( *_pHost, NetSendTarget::connection( 0 ) ) == 0 )
        {
            ++_stats._sendFailedCount;
            return 0;
        }
        static_cast<void>( _requestIDAllocator.allocate() );
        return body._requestID;
    }

    NetHandleResult HousingReplicationClient::receive( NetMessageKey<NetHousingReplyMessage>, const NetMessageContext& /*context*/, const HousingReplyBody& body )
    {
        _listReply.push_back( body ); // 등록 열거자 밖 결과 값은 본문 읽기가 거절했다
        return NetHandleResult::Handled;
    }

    NetHandleResult HousingReplicationClient::receive( NetMessageKey<NetHousingPlotSnapshotMessage>, const NetMessageContext& /*context*/, const HousingPlotSnapshotBody& body )
    {
        const uint64           plotHash  = body._plotHash;
        const HousingPlotOwner owner     = body._owner;
        const int64            funds     = body._funds;
        const int32            totalSize = body._totalSize;
        const int32            offset    = body._offset;
        const vector<uint8>&   chunk     = body._chunk;
        const int32            chunkSize = static_cast<int32>( chunk.size() );
        // 열거자 · 음수 · 조각 길이는 본문 읽기가 봤다. 전체 크기 상한과 조각이 전체 안인지는 값 사이의 관계라 여기서 본다.
        const bool bShape = totalSize <= NetStateDelta::getMaxSplitStateBytes() && chunkSize > 0 && static_cast<int64>( offset ) + chunkSize <= totalSize;
        if ( bShape == false )
            return NetHandleResult::Malformed;
        Assembly* pAssembly = VectorUtil::findIf( _listAssembly, [plotHash]( const Assembly& assembly )
        { return assembly._plotHash == plotHash; } );
        if ( offset == 0 )
        {
            // 새 전송 — 받던 조각은 낡았다(서버가 새 상태로 다시 시작했다).
            if ( pAssembly == nullptr )
            {
                _listAssembly.push_back( Assembly{ {}, plotHash, totalSize } );
                pAssembly = &_listAssembly.back();
            }
            pAssembly->_bytes.clear();
            pAssembly->_totalSize = totalSize;
        }
        const bool bInOrder = pAssembly != nullptr && pAssembly->_totalSize == totalSize && static_cast<int32>( pAssembly->_bytes.size() ) == offset;
        if ( bInOrder == false )
            return NetHandleResult::Malformed; // 신뢰 순서 채널이라 빈 조각 · 어긋난 자리는 깨진 것이다
        pAssembly->_bytes.insert( pAssembly->_bytes.end(), chunk.begin(), chunk.end() );
        if ( static_cast<int32>( pAssembly->_bytes.size() ) < totalSize )
            return NetHandleResult::Handled;
        PendingOp op;
        op._type          = OpType::Snapshot;
        op._plotHash      = plotHash;
        op._owner         = owner;
        op._funds         = funds;
        op._snapshotBytes = std::move( pAssembly->_bytes );
        // 상태는 그 부지의 앞선 일을 모두 담는다. 아직 적용하지 않은 것(부지를 기다리는 것)은 버린다 — 부지마다 상태 하나와 그 뒤의 델타만 남는다.
        (void)VectorUtil::removeIf( _listOp, [plotHash]( const PendingOp& pending )
        { return pending._plotHash == plotHash; } );
        (void)VectorUtil::removeIf( _listStalePlot, [plotHash]( uint64 stale )
        { return stale == plotHash; } );
        _listOp.push_back( std::move( op ) );
        (void)VectorUtil::removeIf( _listAssembly, [plotHash]( const Assembly& assembly )
        { return assembly._plotHash == plotHash; } );
        return NetHandleResult::Handled;
    }

    NetHandleResult HousingReplicationClient::receive( NetMessageKey<NetHousingPlotDeltaMessage>, const NetMessageContext& /*context*/, const HousingPlotDeltaBody& body )
    {
        PendingOp op;
        op._type            = OpType::Delta;
        op._plotHash        = body._plotHash;
        op._owner           = body._owner;
        op._funds           = body._funds;
        op._nextPlacementID = body._nextPlacementID;
        op._listRemovedID   = body._listRemovedID;
        op._listUpsert      = body._listUpsert;
        _listOp.push_back( std::move( op ) );
        return NetHandleResult::Handled;
    }

    bool HousingReplicationClient::applyDelta( const HousingNetPlotRef& plot, const PendingOp& op )
    {
        using Internal                    = NetHousingMessageInternal;
        HousingLayout&           layout   = *plot._pLayout;
        vector<HousingPlacement> listNext = layout.getPlacements();
        (void)VectorUtil::removeIf( listNext, [&op]( const HousingPlacement& placement )
        { return VectorUtil::contains( op._listRemovedID, placement._placementID ); } );
        for ( const HousingDeltaPlacement& received : op._listUpsert )
        {
            const HousingPartDef* pPart = Internal::findPart( *layout.getCatalog(), received._partHash );
            if ( pPart == nullptr )
                return false; // 서버와 카탈로그가 다르다 — 상태를 다시 받는다
            HousingPlacement placement;
            placement._placementID = received._placementID;
            placement._partID      = pPart->_id;
            placement._partVersion = received._partVersion;
            placement._transform   = Internal::makeTransform( received._transform );
            placement._bSwitchedOn = received._bSwitchedOn;
            const size_t slot      = HousingLayout::computePlacementInsertIndex( listNext, placement._placementID );
            if ( slot < listNext.size() && listNext[slot]._placementID == placement._placementID )
                listNext[slot] = placement;
            else
                listNext.insert( listNext.begin() + static_cast<ptrdiff_t>( slot ), placement );
        }
        return layout.applyPlacements( op._nextPlacementID, std::move( listNext ) );
    }

    void HousingReplicationClient::requestSnapshot( uint64 plotHash )
    {
        if ( _pHost == nullptr || VectorUtil::containsBy<&AwaitingSnapshot::_plotHash>( _listAwaitingSnapshot, plotHash ) )
            return;
        // 보내기는 갱신 끝(`resendSnapshotRequests`)이 한다 — 다시 보낼 때가 된 것으로 넣는다
        _listAwaitingSnapshot.push_back( AwaitingSnapshot{ plotHash, NetHousingMessageInternal::kSnapshotRetryUpdateCount, true } );
    }

    void HousingReplicationClient::resendSnapshotRequests()
    {
        using Internal = NetHousingMessageInternal;
        if ( _pHost == nullptr )
            return;
        for ( AwaitingSnapshot& awaiting : _listAwaitingSnapshot )
        {
            // 조각이 오는 중이면 서버가 요청을 받았다 — 다시 보내면 서버가 전송을 처음부터 다시 한다
            const bool bReceiving     = VectorUtil::containsBy<&Assembly::_plotHash>( _listAssembly, awaiting._plotHash );
            awaiting._idleUpdateCount = bReceiving ? 0 : awaiting._idleUpdateCount + 1;
            const bool bDue           = awaiting._bRetry && awaiting._idleUpdateCount >= Internal::kSnapshotRetryUpdateCount;
            if ( bDue == false )
                continue;
            HousingSnapshotRequestBody body;
            body._plotHash   = awaiting._plotHash;
            const bool bSent = _writer.writeMessage<NetHousingMessage::Table, NetHousingSnapshotRequestMessage>( body ) && _writer.send( *_pHost, NetSendTarget::connection( 0 ) );
            if ( bSent == false )
            {
                ++_stats._sendFailedCount; // 다음 갱신에 다시 보낸다
                continue;
            }
            ++_stats._snapshotRequestCount;
            awaiting._idleUpdateCount = 0;
        }
    }

    void HousingReplicationClient::setOwner( uint64 plotHash, HousingPlotOwner owner )
    {
        OwnerEntry* pEntry = VectorUtil::findIf( _listOwner, [plotHash]( const OwnerEntry& entry )
        { return entry._plotHash == plotHash; } );
        if ( pEntry == nullptr )
        {
            _listOwner.push_back( OwnerEntry{ plotHash, owner } );
            return;
        }
        pEntry->_owner = owner;
    }

    void HousingReplicationClient::update( const vector<HousingNetPlotRef>& listPlot, vector<HousingEditReply>& outListReply )
    {
        using Internal = NetHousingMessageInternal;
        // 쌓인 일을 버렸던 부지가 생겼으면 상태를 통째로 다시 받는다.
        (void)VectorUtil::removeIf( _listStalePlot, [this, &listPlot]( uint64 plotHash )
        {
            if ( Internal::findPlotIndex( listPlot, plotHash ).has_value() == false )
                return false;
            requestSnapshot( plotHash );
            return true;
        } );
        // 상태 · 델타 — 받은 순서대로. 목록에 없는 부지의 것은 순서대로 들고 있는다(그 부지의 것은 모두 남으므로 순서가 지켜진다).
        // 남길 것은 같은 목록 앞으로 당긴다(새 목록을 만들어 바꿔 끼우면 매 갱신마다 목록 메모리를 놓고 다시 받는다).
        size_t keptCount = 0;
        for ( size_t opIndex = 0; opIndex < _listOp.size(); ++opIndex )
        {
            PendingOp&             op        = _listOp[opIndex];
            const optional<size_t> plotIndex = Internal::findPlotIndex( listPlot, op._plotHash );
            if ( plotIndex.has_value() == false )
            {
                // 버린 부지의 델타는 더 들지 않는다 — 앞이 빠져 이어 붙일 수 없다
                const bool bStaleDelta = op._type == OpType::Delta && VectorUtil::contains( _listStalePlot, op._plotHash );
                if ( bStaleDelta )
                    continue;
                if ( keptCount != opIndex )
                    _listOp[keptCount] = std::move( op );
                ++keptCount;
                continue;
            }
            const HousingNetPlotRef& plot = listPlot[*plotIndex];
            if ( op._type == OpType::Snapshot )
            {
                Archive archive( op._snapshotBytes.data(), op._snapshotBytes.size() );
                if ( plot._pLayout->readState( archive ) == false )
                {
                    // 서버와 카탈로그 · 규칙이 다르다(다른 콘텐츠) — 다시 받아도 같으므로 요청하지 않고 지금 상태를 그대로 둔다.
                    SW_LOG_ERROR_ID( "HousingReplication.PlotStateRefused", "Housing client: the server state of plot '%#' does not fit this client's catalog or rules - the plot keeps its last state",
                                     plot._pLayout->getSettings()._plotID.c_str() );
                    AwaitingSnapshot* pAwaiting = VectorUtil::findBy<&AwaitingSnapshot::_plotHash>( _listAwaitingSnapshot, op._plotHash );
                    if ( pAwaiting != nullptr )
                        pAwaiting->_bRetry = false;
                    continue;
                }
                (void)VectorUtil::removeIf( _listAwaitingSnapshot, [&op]( const AwaitingSnapshot& awaiting )
                { return awaiting._plotHash == op._plotHash; } );
                ++_stats._snapshotAppliedCount;
            }
            else
            {
                if ( VectorUtil::containsBy<&AwaitingSnapshot::_plotHash>( _listAwaitingSnapshot, op._plotHash ) )
                    continue; // 다시 맞추기를 기다린다 — 그 뒤의 델타는 상태에 이미 들어 있다
                if ( applyDelta( plot, op ) == false )
                {
                    SW_LOG_WARNING_ID( "HousingReplication.DeltaRefused", "Housing client: a delta of plot '%#' does not apply - asking the server for the whole state",
                                       plot._pLayout->getSettings()._plotID.c_str() );
                    requestSnapshot( op._plotHash );
                    continue;
                }
                ++_stats._deltaAppliedCount;
            }
            plot._pWallet->setBalance( plot._pLayout->getCatalog()->getRoot()._currency, op._funds );
            setOwner( op._plotHash, op._owner );
        }
        if ( keptCount > Internal::kMaxHeldOps )
        {
            for ( size_t opIndex = 0; opIndex < keptCount; ++opIndex )
            {
                VectorUtil::addUnique( _listStalePlot, _listOp[opIndex]._plotHash );
            }
            keptCount = 0;
        }
        _listOp.erase( _listOp.begin() + static_cast<ptrdiff_t>( keptCount ), _listOp.end() );
        resendSnapshotRequests();
        // 판정 — 모르는 부지의 답은 버린다(그 부지에 요청을 보낸 적이 없다).
        for ( const HousingReplyBody& received : _listReply )
        {
            const optional<size_t> plotIndex = Internal::findPlotIndex( listPlot, received._plotHash );
            if ( plotIndex.has_value() == false )
                continue;
            HousingEditReply reply;
            reply._plotIndex   = *plotIndex;
            reply._requestID   = received._requestID;
            reply._placementID = received._placementID;
            reply._result      = received._result;
            outListReply.push_back( reply );
        }
        _listReply.clear();
    }

    HousingPlotOwner HousingReplicationClient::findOwner( const hashed_string& plotID ) const
    {
        const uint64      plotHash = NetHousingMessageInternal::computeIDHash( plotID );
        const OwnerEntry* pEntry   = VectorUtil::findIf( _listOwner, [plotHash]( const OwnerEntry& entry )
        { return entry._plotHash == plotHash; } );
        return pEntry != nullptr ? pEntry->_owner : HousingPlotOwner::None;
    }
} // namespace sw
