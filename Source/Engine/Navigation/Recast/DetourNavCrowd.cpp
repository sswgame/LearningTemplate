#include "pch.h"

#include "Engine/Navigation/Recast/DetourNavCrowd.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Navigation/Recast/RecastNavMesh.h"
#include "Engine/Navigation/Recast/RecastUtil.h"
#include "Engine/Physics/IPhysicsDebugRenderer.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include <limits>
#include <recastnavigation/DetourCommon.h>
#include <recastnavigation/DetourCrowd.h>
#include <recastnavigation/DetourNavMesh.h>
#include <recastnavigation/DetourNavMeshQuery.h>

namespace sw
{
    namespace
    {
        struct DetourNavCrowdInternal
        {
            /** @brief 군중 밖 질의 객체의 노드 수입니다(목적지 붙이기와 위치 맞추기는 짧습니다). */
            static constexpr int32 kQueryNodeCount = 512;
            /** @brief 건너는 중이지만 어느 링크인지 모르는 표시입니다(한 갱신 안에서 모퉁이를 찾고 바로 올랐다). 모든 비트가 1 인 참조는 타일 번호가 상한(2^28 - 1)이라 Detour 가 내지 않는다(`RecastNavMesh::initialize` 가 타일 수를 그 아래로 묶는다). */
            static constexpr NavPolyRef kUnknownLinkPoly = static_cast<NavPolyRef>( ~uint64{ 0 } );
            /** @brief 회피 품질 넷의 적응 샘플(분할 수, 고리 수, 깊이)입니다. Detour 예제의 Low, Medium, Good, High 값입니다. */
            static constexpr uint8 kArrAdaptiveDivision[4] = { 5, 5, 7, 7 };
            static constexpr uint8 kArrAdaptiveRing[4]     = { 2, 2, 2, 3 };
            static constexpr uint8 kArrAdaptiveDepth[4]    = { 1, 2, 3, 3 };

            static void toDetourParams( const NavCrowdAgentParams& params, dtCrowdAgentParams& outParams )
            {
                outParams                       = dtCrowdAgentParams{};
                outParams.radius                = params._radius;
                outParams.height                = params._height;
                outParams.maxAcceleration       = params._maxAcceleration;
                outParams.maxSpeed              = params._maxSpeed;
                outParams.collisionQueryRange   = params._collisionQueryRange;
                outParams.pathOptimizationRange = params._pathOptimizationRange;
                outParams.separationWeight      = params._separationWeight;
                uint8 flags                     = DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
                if ( params._bAnticipateTurns )
                    flags |= DT_CROWD_ANTICIPATE_TURNS;
                if ( params._bAvoidance )
                    flags |= DT_CROWD_OBSTACLE_AVOIDANCE;
                if ( params._bSeparation )
                    flags |= DT_CROWD_SEPARATION;
                outParams.updateFlags           = flags;
                outParams.obstacleAvoidanceType = static_cast<uint8>( params._avoidanceQuality );
                outParams.queryFilterType       = 0;
                outParams.userData              = nullptr;
            }

            // 에이전트 상태 바이트(`writeAgentState`)의 낱칸입니다.
            static void appendVector( vector<uint8>& inoutBytes, const float32* pValue )
            {
                for ( int32 axis = 0; axis < 3; ++axis )
                {
                    ByteOrderCodec::appendFloat32( inoutBytes, pValue[axis] );
                }
            }
            static void readVector( ByteReader& reader, float32* pOutValue )
            {
                for ( int32 axis = 0; axis < 3; ++axis )
                {
                    pOutValue[axis] = reader.readFloat32();
                }
            }
            static void   appendVector( vector<uint8>& inoutBytes, const float3& value ) { appendVector( inoutBytes, &value._x ); }
            static float3 readVector( ByteReader& reader )
            {
                float3 value{};
                readVector( reader, &value._x );
                return value;
            }
            static void appendFlag( vector<uint8>& inoutBytes, bool bValue ) { inoutBytes.push_back( bValue ? uint8{ 1 } : uint8{ 0 } ); }
            static void appendPoly( vector<uint8>& inoutBytes, dtPolyRef polyRef ) { ByteOrderCodec::appendUint64( inoutBytes, static_cast<uint64>( polyRef ) ); }
            /** @brief 읽은 폴리곤 참조가 0(없음)이거나 이 내비메시에 있으면 true 입니다. 타일을 다시 끼운 뒤의 옛 참조는 거절한다. */
            static bool isKnownPoly( const dtNavMesh& navMesh, uint64 polyRef ) { return polyRef == 0 || navMesh.isValidPolyRef( static_cast<dtPolyRef>( polyRef ) ); }
            /** @brief 군중 통로가 담는 폴리곤 수입니다(`dtCrowd::init` 이 통로를 256 으로 연다 — `setCorridor` 는 그보다 작아야 한다). */
            static constexpr uint32 kPathCapacity = 256;
            /** @brief 에이전트 상태 바이트(`writeAgentState`)입니다. 칸을 더하거나 바꾸면 판을 올린다 — 옛 리플레이 키는 칸을 잘못 읽지 않고 거절된다. */
            static constexpr FormatDesc kAgentStateFormat{ "SWCA" };
            /** @brief 경로 줄의 노드 풀 크기입니다. `dtCrowd::init` 이 줄을 여는 값(`MAX_PATHQUEUE_NODES`)과 같아야 다시 연 줄이 같은 탐색을 한다. */
            static constexpr int32 kPathQueueNodeCount = 4096;
            /** @brief 다시 세운 탐색을 끝까지 돌리는 반복 예산입니다. 탐색 하나는 열린 목록이 비면 끝나므로 예산이 먼저 바닥나지 않는다. */
            static constexpr int32 kPathQueueUnlimitedIterations = std::numeric_limits<int32>::max();

            /** @brief 링크 건너기 칸의 폴리곤 참조가 0 · "어느 링크인지 모름" · 이 내비메시의 폴리곤이면 true 입니다. */
            static bool isKnownLinkPoly( const dtNavMesh& navMesh, NavPolyRef polyRef ) { return polyRef == kUnknownLinkPoly || isKnownPoly( navMesh, static_cast<uint64>( polyRef ) ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    DetourNavCrowd::DetourNavCrowd()
        : _pCrowd{ nullptr }
        , _pQuery{ nullptr }
        , _pNavMesh{ nullptr }
        , _listFailed{}
        , _listTarget{}
        , _listLink{}
        , _maxAgentCount{ 0 }
        , _pathSearchIterationsPerUpdate{ 0 }
        , _bRestartPathSearches{ SW_FALSE }
    {
    }

    DetourNavCrowd::~DetourNavCrowd()
    {
        shutdown();
    }

    bool DetourNavCrowd::initialize( RecastNavMesh& navMesh, uint32 maxAgentCount, float32 maxAgentRadius )
    {
        using Internal = DetourNavCrowdInternal;
        shutdown();
        dtNavMesh* pNavMesh = navMesh.getDetourNavMesh();
        if ( pNavMesh == nullptr || maxAgentCount == 0 )
            return false;
        _pCrowd                     = dtAllocCrowd();
        _pQuery                     = dtAllocNavMeshQuery();
        const bool bCrowdInitFailed = _pCrowd == nullptr || _pQuery == nullptr || _pCrowd->init( static_cast<int32>( maxAgentCount ), maxAgentRadius, pNavMesh ) == false ||
                                      dtStatusFailed( _pQuery->init( pNavMesh, Internal::kQueryNodeCount ) );
        if ( bCrowdInitFailed )
        {
            shutdown();
            return false;
        }
        for ( uint32 quality = 0; quality < 4; ++quality )
        {
            dtObstacleAvoidanceParams avoidance = *_pCrowd->getObstacleAvoidanceParams( 0 );
            avoidance.velBias                   = 0.5f;
            avoidance.adaptiveDivs              = Internal::kArrAdaptiveDivision[quality];
            avoidance.adaptiveRings             = Internal::kArrAdaptiveRing[quality];
            avoidance.adaptiveDepth             = Internal::kArrAdaptiveDepth[quality];
            _pCrowd->setObstacleAvoidanceParams( static_cast<int32>( quality ), &avoidance );
        }
        _maxAgentCount                 = maxAgentCount;
        _pNavMesh                      = pNavMesh;
        _pathSearchIterationsPerUpdate = static_cast<int32>( navMesh.getAgentType()._pathSearchIterationsPerUpdate ); // PROPERTY 상한(2^20)이 int32 안이다
        _bRestartPathSearches          = SW_FALSE;
        _listFailed.assign( maxAgentCount, SW_FALSE );
        _listTarget.assign( maxAgentCount, float3{} );
        _listLink.assign( maxAgentCount, LinkTraversal{} );
        return true;
    }

    void DetourNavCrowd::shutdown()
    {
        dtFreeCrowd( _pCrowd );
        dtFreeNavMeshQuery( _pQuery );
        _pCrowd   = nullptr;
        _pQuery   = nullptr;
        _pNavMesh = nullptr;
        _listFailed.clear();
        _listTarget.clear();
        _listLink.clear();
        _maxAgentCount                 = 0;
        _pathSearchIterationsPerUpdate = 0;
        _bRestartPathSearches          = SW_FALSE;
    }

    bool DetourNavCrowd::isActiveAgent( NavCrowdAgentID agentID ) const
    {
        const bool bInvalidAgentID = _pCrowd == nullptr || agentID.getValue() < 0 || static_cast<uint32>( agentID.getValue() ) >= _maxAgentCount;
        if ( bInvalidAgentID )
            return false;
        const dtCrowdAgent* pAgent = _pCrowd->getAgent( agentID.getValue() );
        return pAgent != nullptr && pAgent->active;
    }

    NavCrowdAgentID DetourNavCrowd::addAgent( const float3& position, const NavCrowdAgentParams& params, NavCrowdAgentID slot )
    {
        if ( _pCrowd == nullptr )
            return NavigationConstant::kInvalidAgentID;
        const bool bSlotRequested = slot != NavigationConstant::kInvalidAgentID;
        const bool bSlotOutside   = bSlotRequested && ( slot.getValue() < 0 || static_cast<uint32>( slot.getValue() ) >= _maxAgentCount );
        if ( bSlotOutside || isActiveAgent( slot ) )
            return NavigationConstant::kInvalidAgentID;
        // `dtCrowd::addAgent` 는 빈 첫 슬롯을 준다. 요청한 슬롯 앞의 빈 슬롯을 잠시 찬 것으로 막았다가 넣은 뒤 푼다(그 사이 군중을 읽는 일은 없다).
        vector<int32> listBlocked;
        for ( int32 blockIndex = 0; bSlotRequested && blockIndex < slot.getValue(); ++blockIndex )
        {
            dtCrowdAgent* pBlocked = _pCrowd->getEditableAgent( blockIndex );
            if ( pBlocked->active )
                continue;
            pBlocked->active = true;
            listBlocked.push_back( blockIndex );
        }
        dtCrowdAgentParams detourParams{};
        DetourNavCrowdInternal::toDetourParams( params, detourParams );
        const int32 agentIndex = _pCrowd->addAgent( &position._x, &detourParams );
        for ( const int32 blockIndex : listBlocked )
        {
            _pCrowd->getEditableAgent( blockIndex )->active = false;
        }
        if ( agentIndex < 0 )
            return NavigationConstant::kInvalidAgentID;
        if ( bSlotRequested && agentIndex != slot.getValue() )
        {
            SW_LOG_ERROR_ID( "DetourNavCrowd.SlotNotKept", "Detour 가 요청한 슬롯 %# 대신 슬롯 %# 에 에이전트를 넣었다. 빈 슬롯 고르기가 바뀌어 리플레이 키가 군중 차례를 지키지 못한다", slot.getValue(), agentIndex );
            _pCrowd->removeAgent( agentIndex );
            return NavigationConstant::kInvalidAgentID;
        }
        // Detour 는 목표 자리 · 모퉁이 수 · 링크 애니메이션을 채우지 않아 앞 할당의 힙 값(NaN 일 수 있다)이 남는다. 리플레이 키가 그 값을 실으면 읽는 쪽이 거절한다.
        dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( agentIndex );
        dtVset( pAgent->targetPos, 0.0f, 0.0f, 0.0f );
        pAgent->ncorners = 0;
        Memory::set( _pCrowd->getEditableAgentAnim( agentIndex ), 0, sizeof( dtCrowdAgentAnimation ) );
        _listFailed[static_cast<size_t>( agentIndex )] = SW_FALSE;
        _listTarget[static_cast<size_t>( agentIndex )] = position;
        _listLink[static_cast<size_t>( agentIndex )]   = LinkTraversal{};
        return NavCrowdAgentID{ agentIndex };
    }

    void DetourNavCrowd::removeAgent( NavCrowdAgentID agentID )
    {
        if ( isActiveAgent( agentID ) )
            _pCrowd->removeAgent( agentID.getValue() );
    }

    void DetourNavCrowd::updateAgentParams( NavCrowdAgentID agentID, const NavCrowdAgentParams& params )
    {
        if ( isActiveAgent( agentID ) == false )
            return;
        dtCrowdAgentParams detourParams{};
        DetourNavCrowdInternal::toDetourParams( params, detourParams );
        _pCrowd->updateAgentParameters( agentID.getValue(), &detourParams );
    }

    bool DetourNavCrowd::requestMoveTarget( NavCrowdAgentID agentID, const float3& target )
    {
        if ( isActiveAgent( agentID ) == false )
            return false;
        _listTarget[static_cast<size_t>( agentID.getValue() )] = target;
        float32         arrNearest[3]{};
        const dtPolyRef targetRef = RecastUtil::findPolyInBox( _pQuery, &target._x, _pCrowd->getQueryHalfExtents(), _pCrowd->getFilter( 0 ), arrNearest ); // 상자 밖이면 0 이다
        if ( targetRef == 0 )
        {
            _pCrowd->resetMoveTarget( agentID.getValue() );
            _listFailed[static_cast<size_t>( agentID.getValue() )] = SW_TRUE;
            return false;
        }
        _listFailed[static_cast<size_t>( agentID.getValue() )] = SW_FALSE;
        return _pCrowd->requestMoveTarget( agentID.getValue(), targetRef, arrNearest );
    }

    void DetourNavCrowd::resetMoveTarget( NavCrowdAgentID agentID )
    {
        if ( isActiveAgent( agentID ) == false )
            return;
        _pCrowd->resetMoveTarget( agentID.getValue() );
        _listFailed[static_cast<size_t>( agentID.getValue() )] = SW_FALSE;
    }

    void DetourNavCrowd::teleportAgent( NavCrowdAgentID agentID, const float3& position )
    {
        if ( isActiveAgent( agentID ) == false )
            return;
        // Detour 의 addAgent 가 하는 것과 같은 초기화다. 통로를 새 위치에서 다시 시작한다.
        dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( agentID.getValue() );
        float32       arrNearest[3]{ position._x, position._y, position._z };
        // 못 찾거나 상자 밖이면 ref 0 이고 붙은 점 대신 요청한 위치를 쓴다.
        float32         arrFound[3]{};
        const dtPolyRef polyRef = RecastUtil::findPolyInBox( _pQuery, &position._x, _pCrowd->getQueryHalfExtents(), _pCrowd->getFilter( 0 ), arrFound );
        if ( polyRef != 0 )
        {
            arrNearest[0] = arrFound[0];
            arrNearest[1] = arrFound[1];
            arrNearest[2] = arrFound[2];
        }
        pAgent->corridor.reset( polyRef, arrNearest );
        pAgent->boundary.reset();
        pAgent->partial          = false;
        pAgent->topologyOptTime  = 0.0f;
        pAgent->targetReplanTime = 0.0f;
        pAgent->nneis            = 0;
        pAgent->ncorners         = 0;
        pAgent->desiredSpeed     = 0.0f;
        dtVset( pAgent->dvel, 0.0f, 0.0f, 0.0f );
        dtVset( pAgent->nvel, 0.0f, 0.0f, 0.0f );
        dtVset( pAgent->vel, 0.0f, 0.0f, 0.0f );
        dtVcopy( pAgent->npos, arrNearest );
        pAgent->state = polyRef != 0 ? DT_CROWDAGENT_STATE_WALKING : DT_CROWDAGENT_STATE_INVALID;
        _pCrowd->resetMoveTarget( agentID.getValue() );
        _listFailed[static_cast<size_t>( agentID.getValue() )] = SW_FALSE;
        _listLink[static_cast<size_t>( agentID.getValue() )]   = LinkTraversal{};
    }

    void DetourNavCrowd::syncAgentPosition( NavCrowdAgentID agentID, const float3& position )
    {
        if ( isActiveAgent( agentID ) == false )
            return;
        dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( agentID.getValue() );
        // 링크를 건너는 동안 위치는 군중이 정한다. 바깥(컨트롤러 · 폰)은 아직 출발점에 있으므로 받아들이면 순간이동이 되어 건너기가 끊긴다.
        if ( pAgent->state == DT_CROWDAGENT_STATE_OFFMESH )
            return;
        if ( pAgent->state != DT_CROWDAGENT_STATE_WALKING || pAgent->corridor.getFirstPoly() == 0 )
        {
            teleportAgent( agentID, position );
            return;
        }
        // 통로를 따라 새 위치로 끌어 옮긴다(벽을 넘지 않는다). 경로는 유지한다.
        if ( pAgent->corridor.movePosition( &position._x, _pQuery, _pCrowd->getFilter( 0 ) ) )
            dtVcopy( pAgent->npos, pAgent->corridor.getPos() );
    }

    void DetourNavCrowd::update( float32 deltaTime )
    {
        if ( _pCrowd == nullptr || deltaTime <= 0.0f )
            return;
        advancePathQueue();
        if ( _pCrowd == nullptr )
            return; // 줄을 다시 열지 못해 군중을 내렸다(`restartQueuedSearches`)
        // 갱신이 에이전트를 링크 위로 옮기면 모퉁이를 지운다 — 어느 링크인지는 갱신 전의 마지막 모퉁이로만 알 수 있다.
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) == false )
                continue;
            const dtCrowdAgent* pAgent      = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            LinkTraversal&      traversal   = _listLink[agentIndex];
            const bool          bLastIsLink = pAgent->ncorners > 0 && ( pAgent->cornerFlags[pAgent->ncorners - 1] & DT_STRAIGHTPATH_OFFMESH_CONNECTION ) != 0;
            traversal._previousPosition     = float3( pAgent->npos );
            traversal._pendingPoly          = bLastIsLink ? RecastUtil::toNavPolyRef( pAgent->cornerPolys[pAgent->ncorners - 1] ) : NavigationConstant::kInvalidPolyRef;
        }
        _pCrowd->update( deltaTime, nullptr );
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) == false )
                continue;
            const dtCrowdAgent* pAgent    = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            LinkTraversal&      traversal = _listLink[agentIndex];
            if ( pAgent->state != DT_CROWDAGENT_STATE_OFFMESH )
            {
                traversal._linkPoly = NavigationConstant::kInvalidPolyRef;
                traversal._linkID   = 0;
                continue;
            }
            if ( traversal._linkPoly == NavigationConstant::kInvalidPolyRef )
                beginLinkTraversal( traversal );
            traversal._velocity = ( float3( pAgent->npos ) - traversal._previousPosition ) * ( 1.0f / deltaTime );
        }
    }

    void DetourNavCrowd::advancePathQueue()
    {
        SW_PROFILE_SCOPE( "Task.Navigation.pathQueue" );
        // Detour 는 줄을 읽기 전용(`getPathQueue`)으로만 내준다. 줄은 군중이 쥔 상수가 아닌 칸이라 const 를 벗겨 돌려도 된다.
        dtPathQueue* pPathQueue = const_cast<dtPathQueue*>( _pCrowd->getPathQueue() );
        if ( _bRestartPathSearches == SW_TRUE )
        {
            _bRestartPathSearches = SW_FALSE;
            restartQueuedSearches( *pPathQueue );
            if ( _pCrowd == nullptr )
                return;
        }
        else
        {
            // 예산 밖의 탐색은 다음 갱신이 잇는다. 반복 수로 끊으므로 끊긴 자리도 실행마다 같다(Detour 군중이 안에서 더 도는 100 번은 따로다).
            pPathQueue->update( _pathSearchIterationsPerUpdate );
        }
        // 0 이 아닌 갱신이 이어지면 예산이 모자란다(시나리오 `navpathbudget` 가 본다).
        SW_PROFILE_COUNT( "Task.Navigation.pathSearchesCarried", getPendingPathSearchCount() );
    }

    void DetourNavCrowd::restartQueuedSearches( dtPathQueue& pathQueue )
    {
        using Internal = DetourNavCrowdInternal;
        if ( pathQueue.init( static_cast<int32>( Internal::kPathCapacity ), Internal::kPathQueueNodeCount, _pNavMesh ) == false )
        {
            SW_LOG_ERROR_ID( "DetourNavCrowd.PathQueueReopenFailed", "The crowd path queue could not be reopened (out of memory) - the crowd stops and its agents no longer move" );
            shutdown();
            return;
        }
        // 줄의 칸은 8 개이고 경로를 기다리는 에이전트는 저마다 칸 하나를 쥐고 있었으므로 빈 줄에는 모두 들어간다. 그래도 못 들면 Detour 처럼 줄을 기다린다.
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) == false )
                continue;
            dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( static_cast<int32>( agentIndex ) );
            if ( pAgent->targetState != DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
                continue;
            // `dtCrowd::updateMoveRequest` 가 줄에 넣는 인자 그대로다.
            pAgent->targetPathqRef = pathQueue.request( pAgent->corridor.getLastPoly(), pAgent->targetRef, pAgent->corridor.getTarget(), pAgent->targetPos, _pCrowd->getFilter( pAgent->params.queryFilterType ) );
            if ( pAgent->targetPathqRef == DT_PATHQ_INVALID )
                pAgent->targetState = DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE;
        }
        pathQueue.update( Internal::kPathQueueUnlimitedIterations );
    }

    void DetourNavCrowd::restartPathSearches() const
    {
        _bRestartPathSearches = SW_TRUE;
    }

    uint32 DetourNavCrowd::getPendingPathSearchCount() const
    {
        if ( _pCrowd == nullptr )
            return 0;
        const dtPathQueue* pPathQueue = _pCrowd->getPathQueue();
        uint32             count      = 0;
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) == false )
                continue;
            const dtCrowdAgent* pAgent  = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            const bool          bQueued = pAgent->targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE;
            // 줄의 상태는 시작 전이 0 이고 도는 중이 진행 중이다. 둘 다 아직 끝나지 않은 탐색이다.
            const dtStatus status   = pAgent->targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH ? pPathQueue->getRequestStatus( pAgent->targetPathqRef ) : DT_SUCCESS;
            const bool     bPending = dtStatusSucceed( status ) == false && dtStatusFailed( status ) == false;
            count += bQueued || bPending ? 1u : 0u;
        }
        return count;
    }

    void DetourNavCrowd::beginLinkTraversal( LinkTraversal& inoutTraversal ) const
    {
        const bool                 bPending = inoutTraversal._pendingPoly != NavigationConstant::kInvalidPolyRef;
        const dtOffMeshConnection* pLink    = bPending ? _pNavMesh->getOffMeshConnectionByRef( RecastUtil::toDetourPolyRef( inoutTraversal._pendingPoly ) ) : nullptr;
        if ( pLink == nullptr )
        {
            // 한 갱신 안에서 모퉁이를 찾고 바로 올랐다 — 링크는 모르지만 건너는 중이라는 것은 알린다.
            inoutTraversal._linkPoly = DetourNavCrowdInternal::kUnknownLinkPoly;
            inoutTraversal._linkID   = 0;
            inoutTraversal._start    = inoutTraversal._previousPosition;
            inoutTraversal._end      = inoutTraversal._previousPosition;
            return;
        }
        // 양방향 링크는 거꾸로 건널 수 있다 — 오르기 직전 위치에 가까운 끝이 오른 끝이다.
        const float3 first    = float3( &pLink->pos[0] );
        const float3 second   = float3( &pLink->pos[3] );
        const bool   bForward = float3::getHorizontalDistance( first, inoutTraversal._previousPosition ) <=
                              float3::getHorizontalDistance( second, inoutTraversal._previousPosition );
        inoutTraversal._linkPoly = inoutTraversal._pendingPoly;
        inoutTraversal._linkID   = pLink->userId;
        inoutTraversal._start    = bForward ? first : second;
        inoutTraversal._end      = bForward ? second : first;
    }

    bool DetourNavCrowd::findAgentState( NavCrowdAgentID agentID, NavCrowdAgentState& outState ) const
    {
        outState = NavCrowdAgentState{};
        if ( isActiveAgent( agentID ) == false )
            return false;
        const dtCrowdAgent* pAgent = _pCrowd->getAgent( agentID.getValue() );
        outState._position         = float3( pAgent->npos );
        outState._velocity         = float3( pAgent->vel );
        outState._desiredVelocity  = float3( pAgent->dvel );
        outState._target           = _listTarget[static_cast<size_t>( agentID.getValue() )];
        outState._bOnNavMesh       = pAgent->state == DT_CROWDAGENT_STATE_WALKING;
        outState._nextCorner       = pAgent->ncorners > 0 ? float3( pAgent->cornerVerts ) : outState._position;
        if ( _listFailed[static_cast<size_t>( agentID.getValue() )] == SW_TRUE )
        {
            outState._moveState = NavMoveStatus::Failed;
            return true;
        }
        // 링크를 건너는 동안 Detour 는 모퉁이를 비운다 — 모퉁이 수로 도착을 판정하면 링크 위에서 도착으로 읽힌다.
        if ( pAgent->state == DT_CROWDAGENT_STATE_OFFMESH )
        {
            const LinkTraversal& traversal = _listLink[static_cast<size_t>( agentID.getValue() )];
            const float3         span      = traversal._end - traversal._start;
            const float32        spanSq    = span._x * span._x + span._z * span._z;
            const float3         along     = outState._position - traversal._start;
            const float32        progress  = spanSq > 0.0f ? ( along._x * span._x + along._z * span._z ) / spanSq : 1.0f;
            outState._bOnOffMeshLink       = true;
            outState._velocity             = traversal._velocity;
            outState._nextCorner           = traversal._end;
            outState._link._start          = traversal._start;
            outState._link._end            = traversal._end;
            outState._link._linkID         = traversal._linkID;
            outState._link._progress       = MathUtil::clamp( progress, 0.0f, 1.0f );
            outState._moveState            = NavMoveStatus::Moving;
            return true;
        }
        switch ( pAgent->targetState )
        {
            case DT_CROWDAGENT_TARGET_NONE:
            case DT_CROWDAGENT_TARGET_VELOCITY:
            {
                outState._moveState = NavMoveStatus::Idle;
                break;
            }
            case DT_CROWDAGENT_TARGET_FAILED:
            {
                outState._moveState = NavMoveStatus::Failed;
                break;
            }
            case DT_CROWDAGENT_TARGET_VALID:
            {
                // 마지막 모퉁이가 엔드포인트이고 몸 반지름의 4 분의 1 안이면 닿았다(Detour 는 엔드포인트 앞에서 감속해 멈춘다).
                const bool bLastIsEnd = pAgent->ncorners > 0 && ( pAgent->cornerFlags[pAgent->ncorners - 1] & DT_STRAIGHTPATH_END ) != 0;
                float32    remaining  = MathUtil::kMaxFloat;
                if ( bLastIsEnd )
                    remaining = dtVdist2D( pAgent->npos, &pAgent->cornerVerts[static_cast<size_t>( pAgent->ncorners - 1 ) * 3] );
                // 모퉁이가 하나도 없는 프레임은 경로를 다시 찾기 전(링크 착지 직후 등)일 수 있다 — 목표가 몸 반지름 안일 때만 도착이다.
                const float32 targetDistance = dtVdist2D( pAgent->npos, pAgent->targetPos );
                const bool    bNoCorner      = pAgent->ncorners == 0 && targetDistance <= pAgent->params.radius + 0.01f;
                const bool    bArrived       = bNoCorner || ( bLastIsEnd && pAgent->ncorners == 1 && remaining <= pAgent->params.radius * 0.25f + 0.01f );
                outState._moveState          = bArrived ? NavMoveStatus::Arrived : NavMoveStatus::Moving;
                break;
            }
            default:
            {
                outState._moveState = NavMoveStatus::Moving; // 경로를 구하는 중
                break;
            }
        }
        return true;
    }

    bool DetourNavCrowd::writeAgentState( NavCrowdAgentID agentID, vector<uint8>& outBytes ) const
    {
        using Internal = DetourNavCrowdInternal;
        outBytes.clear();
        if ( isActiveAgent( agentID ) == false )
            return false;
        const int32                  agentIndex = agentID.getValue();
        const dtCrowdAgent*          pAgent     = _pCrowd->getAgent( agentIndex );
        const dtCrowdAgentAnimation* pAnim      = _pCrowd->getEditableAgentAnim( agentIndex );
        // 이웃 · 변위 · 속도 샘플은 `update` 가 처음부터 다시 구한다. 나머지는 지난 갱신에서 이어 받으므로 모두 싣는다.
        Internal::kAgentStateFormat.write( outBytes );
        outBytes.push_back( pAgent->state );
        Internal::appendFlag( outBytes, pAgent->partial );
        ByteOrderCodec::appendFloat32( outBytes, pAgent->topologyOptTime );
        ByteOrderCodec::appendFloat32( outBytes, pAgent->desiredSpeed );
        for ( const float32* pValue : { pAgent->npos, pAgent->dvel, pAgent->nvel, pAgent->vel } )
        {
            Internal::appendVector( outBytes, pValue );
        }
        // 모퉁이는 갱신 앞에서 링크 폴리곤을 읽는 데 쓴다(`update` 첫머리).
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( pAgent->ncorners ) );
        for ( int32 cornerIndex = 0; cornerIndex < pAgent->ncorners; ++cornerIndex )
        {
            Internal::appendVector( outBytes, &pAgent->cornerVerts[static_cast<ptrdiff_t>( cornerIndex ) * 3] );
            outBytes.push_back( pAgent->cornerFlags[cornerIndex] );
            Internal::appendPoly( outBytes, pAgent->cornerPolys[cornerIndex] );
        }
        // 경로 줄을 기다리는 상태(`WAITING_FOR_PATH`)는 그대로 싣는다. 줄의 탐색 진행은 실을 수 없어, 뜨는 쪽과 읽는 쪽 모두 다음 갱신이 빈 줄에서 다시 세운다(`restartPathSearches`).
        outBytes.push_back( pAgent->targetState );
        // 목표가 없거나 실패 · 속도 요청이면 Detour 는 targetRef 를 읽지 않고, 타일을 다시 지은 뒤의 낡은 값이 남아 있다 — 0 으로 써야 읽는 쪽이 거절하지 않는다.
        const bool bTargetRefUsed = pAgent->targetState != DT_CROWDAGENT_TARGET_NONE && pAgent->targetState != DT_CROWDAGENT_TARGET_FAILED && pAgent->targetState != DT_CROWDAGENT_TARGET_VELOCITY;
        Internal::appendPoly( outBytes, bTargetRefUsed ? pAgent->targetRef : dtPolyRef{ 0 } );
        Internal::appendVector( outBytes, pAgent->targetPos );
        Internal::appendFlag( outBytes, pAgent->targetReplan );
        ByteOrderCodec::appendFloat32( outBytes, pAgent->targetReplanTime );
        const dtPathCorridor& agentPath = pAgent->corridor;
        Internal::appendVector( outBytes, agentPath.getPos() );
        Internal::appendVector( outBytes, agentPath.getTarget() );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( agentPath.getPathCount() ) );
        for ( int32 pathIndex = 0; pathIndex < agentPath.getPathCount(); ++pathIndex )
        {
            Internal::appendPoly( outBytes, agentPath.getPath()[pathIndex] );
        }
        // 지역 경계는 (첫 폴리곤, 중심)으로 다시 지으면 같은 벽 조각이 나온다(`dtLocalBoundary::update` 는 둘만 읽는다).
        Internal::appendVector( outBytes, pAgent->boundary.getCenter() );
        Internal::appendPoly( outBytes, pAgent->boundary.getPolyCount() > 0 ? pAgent->boundary.getPoly( 0 ) : dtPolyRef{ 0 } );
        Internal::appendFlag( outBytes, pAnim->active );
        for ( const float32* pValue : { pAnim->initPos, pAnim->startPos, pAnim->endPos } )
        {
            Internal::appendVector( outBytes, pValue );
        }
        Internal::appendPoly( outBytes, pAnim->active ? pAnim->polyRef : dtPolyRef{ 0 } ); // 꺼진 링크 애니메이션의 참조는 읽히지 않고 낡아 있을 수 있다
        ByteOrderCodec::appendFloat32( outBytes, pAnim->t );
        ByteOrderCodec::appendFloat32( outBytes, pAnim->tmax );
        const size_t         slot      = static_cast<size_t>( agentIndex );
        const LinkTraversal& traversal = _listLink[slot];
        outBytes.push_back( _listFailed[slot] );
        Internal::appendVector( outBytes, _listTarget[slot] );
        for ( const float3* pValue : { &traversal._start, &traversal._end, &traversal._previousPosition, &traversal._velocity } )
        {
            Internal::appendVector( outBytes, *pValue );
        }
        ByteOrderCodec::appendUint64( outBytes, static_cast<uint64>( traversal._pendingPoly ) );
        ByteOrderCodec::appendUint64( outBytes, static_cast<uint64>( traversal._linkPoly ) );
        ByteOrderCodec::appendUint32( outBytes, traversal._linkID );
        return true;
    }

    bool DetourNavCrowd::readAgentState( NavCrowdAgentID agentID, const vector<uint8>& bytes )
    {
        using Internal = DetourNavCrowdInternal;
        if ( isActiveAgent( agentID ) == false )
            return false;
        // 끝까지 읽고 참조를 모두 확인한 뒤에만 에이전트에 쓴다.
        ByteReader reader{ bytes.data(), bytes.size() };
        if ( Internal::kAgentStateFormat.check( reader ).has_value() == false )
            return false;
        const uint8   state           = reader.readUint8();
        const bool    bPartial        = reader.readUint8() != 0;
        const float32 topologyOptTime = reader.readFloat32();
        const float32 desiredSpeed    = reader.readFloat32();
        float32       arrMotion[4][3]{};
        for ( float32* pValue : arrMotion )
        {
            Internal::readVector( reader, pValue );
        }
        const uint32 cornerCount = reader.readUint32();
        if ( cornerCount > static_cast<uint32>( DT_CROWDAGENT_MAX_CORNERS ) )
            return false;
        float32   arrCornerVert[DT_CROWDAGENT_MAX_CORNERS * 3]{};
        uint8     arrCornerFlag[DT_CROWDAGENT_MAX_CORNERS]{};
        dtPolyRef arrCornerPoly[DT_CROWDAGENT_MAX_CORNERS]{};
        bool      bPolygonKnown = true;
        for ( uint32 cornerIndex = 0; cornerIndex < cornerCount; ++cornerIndex )
        {
            Internal::readVector( reader, &arrCornerVert[static_cast<size_t>( cornerIndex ) * 3] );
            arrCornerFlag[cornerIndex] = reader.readUint8();
            const uint64 polyRef       = reader.readUint64();
            bPolygonKnown              = bPolygonKnown && Internal::isKnownPoly( *_pNavMesh, polyRef );
            arrCornerPoly[cornerIndex] = static_cast<dtPolyRef>( polyRef );
        }
        const uint8  targetState = reader.readUint8();
        const uint64 targetRef   = reader.readUint64();
        float32      arrTargetPosition[3]{};
        Internal::readVector( reader, arrTargetPosition );
        const bool    bTargetReplan    = reader.readUint8() != 0;
        const float32 targetReplanTime = reader.readFloat32();
        float32       arrPathPosition[3]{};
        float32       arrPathTarget[3]{};
        Internal::readVector( reader, arrPathPosition );
        Internal::readVector( reader, arrPathTarget );
        const uint32 pathCount = reader.readUint32();
        if ( pathCount == 0 || pathCount >= Internal::kPathCapacity )
            return false;
        vector<dtPolyRef> listPath( pathCount );
        for ( dtPolyRef& polyRef : listPath )
        {
            const uint64 value = reader.readUint64();
            bPolygonKnown      = bPolygonKnown && Internal::isKnownPoly( *_pNavMesh, value );
            polyRef            = static_cast<dtPolyRef>( value );
        }
        float32 arrBoundaryCenter[3]{};
        Internal::readVector( reader, arrBoundaryCenter );
        const uint64 boundaryPoly = reader.readUint64();
        const bool   bAnimActive  = reader.readUint8() != 0;
        float32      arrAnim[3][3]{};
        for ( float32* pValue : arrAnim )
        {
            Internal::readVector( reader, pValue );
        }
        const uint64  animPoly     = reader.readUint64();
        const float32 animTime     = reader.readFloat32();
        const float32 animDuration = reader.readFloat32();
        const uint8   bFailed      = reader.readUint8();
        const float3  target       = Internal::readVector( reader );
        LinkTraversal traversal{};
        traversal._start            = Internal::readVector( reader );
        traversal._end              = Internal::readVector( reader );
        traversal._previousPosition = Internal::readVector( reader );
        traversal._velocity         = Internal::readVector( reader );
        traversal._pendingPoly      = static_cast<NavPolyRef>( reader.readUint64() );
        traversal._linkPoly         = static_cast<NavPolyRef>( reader.readUint64() );
        traversal._linkID           = reader.readUint32();
        bPolygonKnown               = bPolygonKnown && Internal::isKnownPoly( *_pNavMesh, targetRef ) && Internal::isKnownPoly( *_pNavMesh, boundaryPoly ) && Internal::isKnownPoly( *_pNavMesh, animPoly ) &&
                        Internal::isKnownPoly( *_pNavMesh, static_cast<uint64>( traversal._pendingPoly ) ) && Internal::isKnownLinkPoly( *_pNavMesh, traversal._linkPoly );
        const bool bValidState   = state <= DT_CROWDAGENT_STATE_OFFMESH && targetState <= DT_CROWDAGENT_TARGET_VELOCITY && bFailed <= SW_TRUE;
        const bool bContentValid = bPolygonKnown && bValidState;
        if ( reader.isFullyRead() == false || bContentValid == false )
            return false;

        const int32   agentIndex = agentID.getValue();
        dtCrowdAgent* pAgent     = _pCrowd->getEditableAgent( agentIndex );
        pAgent->state            = state;
        pAgent->partial          = bPartial;
        pAgent->topologyOptTime  = topologyOptTime;
        pAgent->desiredSpeed     = desiredSpeed;
        dtVcopy( pAgent->npos, arrMotion[0] );
        dtVcopy( pAgent->dvel, arrMotion[1] );
        dtVcopy( pAgent->nvel, arrMotion[2] );
        dtVcopy( pAgent->vel, arrMotion[3] );
        pAgent->ncorners = static_cast<int32>( cornerCount );
        Memory::copy( pAgent->cornerVerts, arrCornerVert, sizeof( arrCornerVert ) );
        Memory::copy( pAgent->cornerFlags, arrCornerFlag, sizeof( arrCornerFlag ) );
        Memory::copy( pAgent->cornerPolys, arrCornerPoly, sizeof( arrCornerPoly ) );
        pAgent->targetState      = targetState;
        pAgent->targetRef        = static_cast<dtPolyRef>( targetRef );
        pAgent->targetPathqRef   = DT_PATHQ_INVALID;
        pAgent->targetReplan     = bTargetReplan;
        pAgent->targetReplanTime = targetReplanTime;
        dtVcopy( pAgent->targetPos, arrTargetPosition );
        pAgent->corridor.reset( listPath[0], arrPathPosition );
        pAgent->corridor.setCorridor( arrPathTarget, listPath.data(), static_cast<int32>( pathCount ) );
        // 이 에이전트의 탐색은 다음 갱신이 빈 줄에서 다시 세운다. 키를 입히는 쪽(`SceneNavigationSubsystem`)도 걸지만, 군중에 늦게 든 에이전트도 줄 칸 없이 남지 않게 여기서도 건다.
        if ( targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
            restartPathSearches();
        if ( boundaryPoly != 0 )
            pAgent->boundary.update( static_cast<dtPolyRef>( boundaryPoly ), arrBoundaryCenter, pAgent->params.collisionQueryRange, _pQuery, _pCrowd->getFilter( pAgent->params.queryFilterType ) );
        else
            pAgent->boundary.reset();
        dtCrowdAgentAnimation* pAnim = _pCrowd->getEditableAgentAnim( agentIndex );
        pAnim->active                = bAnimActive;
        dtVcopy( pAnim->initPos, arrAnim[0] );
        dtVcopy( pAnim->startPos, arrAnim[1] );
        dtVcopy( pAnim->endPos, arrAnim[2] );
        pAnim->polyRef    = static_cast<dtPolyRef>( animPoly );
        pAnim->t          = animTime;
        pAnim->tmax       = animDuration;
        const size_t slot = static_cast<size_t>( agentIndex );
        _listFailed[slot] = bFailed;
        _listTarget[slot] = target;
        _listLink[slot]   = traversal;
        return true;
    }

    void DetourNavCrowd::setQueryFilter( const NavQueryFilter& filter )
    {
        if ( _pCrowd == nullptr )
            return;
        dtQueryFilter* pFilter = _pCrowd->getEditableFilter( 0 );
        if ( pFilter != nullptr )
            RecastNavMesh::applyQueryFilter( filter, *pFilter );
    }

    uint32 DetourNavCrowd::getActiveAgentCount() const
    {
        uint32 count = 0;
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            count += isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) ? 1u : 0u;
        }
        return count;
    }

    void DetourNavCrowd::drawDebug( IPhysicsDebugRenderer& renderer, bool bPath, bool bVelocity ) const
    {
        const float3 lift{ 0.0f, 0.15f, 0.0f };
        const float4 pathColor{ 1.0f, 0.8f, 0.1f, 1.0f };
        const float4 velocityColor{ 0.1f, 1.0f, 0.3f, 1.0f };
        const float4 desiredColor{ 0.2f, 0.5f, 1.0f, 1.0f };
        for ( uint32 agentIndex = 0; agentIndex < _maxAgentCount; ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) == false )
                continue;
            const dtCrowdAgent* pAgent   = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            const float3        position = float3( pAgent->npos ) + lift;
            if ( bPath )
            {
                float3 from = position;
                for ( int32 cornerIndex = 0; cornerIndex < pAgent->ncorners; ++cornerIndex )
                {
                    const float3 corner = float3( &pAgent->cornerVerts[static_cast<ptrdiff_t>( cornerIndex ) * 3] ) + lift;
                    renderer.drawLine( from, corner, pathColor );
                    from = corner;
                }
            }
            if ( bVelocity )
            {
                renderer.drawLine( position, position + float3( pAgent->vel ), velocityColor );
                renderer.drawLine( position + lift, position + lift + float3( pAgent->dvel ), desiredColor );
            }
        }
    }
} // namespace sw
