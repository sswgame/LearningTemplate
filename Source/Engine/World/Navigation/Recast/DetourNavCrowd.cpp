#include "pch.h"

#include "Engine/World/Navigation/Recast/DetourNavCrowd.h"

#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Navigation/Recast/RecastNavMesh.h"
#include "Engine/World/Navigation/Recast/RecastUtil.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

#include <limits>
#include <recastnavigation/DetourCommon.h>
#include <recastnavigation/DetourCrowd.h>
#include <recastnavigation/DetourNavMesh.h>
#include <recastnavigation/DetourNavMeshQuery.h>
#include <recastnavigation/DetourObstacleAvoidance.h>

namespace sw
{
    namespace
    {
        struct DetourNavCrowdInternal
        {
            static constexpr float32 kArrivalSlack       = 0.01f;
            static constexpr float32 kArrivalRadiusRatio = 0.25f;

            /** @brief 군중 밖 질의 객체의 노드 수입니다(목적지 붙이기와 위치 맞추기는 짧습니다). */
            static constexpr int32 kQueryNodeCount = 512;
            /** @brief 건너는 중이지만 어느 링크인지 모르는 표시입니다(한 갱신 안에서 모퉁이를 찾고 바로 올랐다). 모든 비트가 1 인 참조는 타일 번호가 상한(2^28 - 1)이라 Detour 가 내지 않는다(`RecastNavMesh::initialize` 가 타일 수를 그 아래로 묶는다). */
            static constexpr NavPolyRef kUnknownLinkPoly = static_cast<NavPolyRef>( ~uint64{ 0 } );
            /** @brief 회피 품질 하나의 적응 샘플입니다. */
            struct AdaptiveSample
            {
                uint8 _division;
                uint8 _ring;
                uint8 _depth;
            };
            /** @brief 회피 품질 넷의 적응 샘플입니다. Detour 예제의 Low, Medium, Good, High 값입니다. */
            static constexpr AdaptiveSample kArrAdaptiveSample[] = {
                {5, 2, 1},
                {5, 2, 2},
                {7, 2, 3},
                {7, 3, 3},
            };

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

            /** @brief 읽은 폴리곤 참조가 0(없음)이거나 이 내비메시에 있으면 true 입니다. 타일을 다시 끼운 뒤의 옛 참조는 거절한다. */
            static bool isKnownPoly( const dtNavMesh& navMesh, uint64 polyRef ) { return polyRef == 0 || navMesh.isValidPolyRef( static_cast<dtPolyRef>( polyRef ) ); }
            /** @brief 군중 통로가 담는 폴리곤 수입니다(`dtCrowd::init` 이 통로를 256 으로 연다 — `setCorridor` 는 그보다 작아야 한다). */
            static constexpr uint32 kPathCapacity = 256;
            /** @brief 에이전트 상태 바이트(`writeAgentState`)입니다. */
            static constexpr StateFormatDesc kAgentStateFormat{ "SWCA" };
            /** @brief 경로 줄의 노드 풀 크기입니다. `dtCrowd::init` 이 줄을 여는 값(`MAX_PATHQUEUE_NODES`)과 같아야 다시 연 줄이 같은 탐색을 한다. */
            static constexpr int32 kPathQueueNodeCount = 4096;
            /** @brief 다시 세운 탐색을 끝까지 돌리는 반복 예산입니다. 탐색 하나는 열린 목록이 비면 끝나므로 예산이 먼저 바닥나지 않는다. */
            static constexpr int32 kPathQueueUnlimitedIterations = std::numeric_limits<int32>::max();

            /** @brief 링크 건너기 칸의 폴리곤 참조가 0 · "어느 링크인지 모름" · 이 내비메시의 폴리곤이면 true 입니다. */
            static bool isKnownLinkPoly( const dtNavMesh& navMesh, NavPolyRef polyRef ) { return polyRef == kUnknownLinkPoly || isKnownPoly( navMesh, static_cast<uint64>( polyRef ) ); }

            /** @brief 처음 여는 에이전트 칸 수입니다. 칸 하나가 통로까지 약 3 KB 라 상한(`_maxCrowdAgentCount`)만큼 미리 잡지 않고, 차면 두 배로 늘린다. */
            static constexpr uint32 kInitialAgentCapacity = 256;
            /** @brief 갱신 단계를 나누는 청크 수의 상한입니다(스크래치 질의 수의 상한이기도 하다). */
            static constexpr uint32 kMaxStepChunkCount = 32;
            /** @brief 탐색 · 회피 단계에서 청크 하나의 최소 에이전트 수입니다 — 더 잘게 나누면 일을 넘기는 비용이 일보다 크다. */
            static constexpr uint32 kMinAgentsPerChunk = 32;
            /** @brief 적분 · 밀어내기처럼 탐색도 샘플도 없는 단계의 최소 에이전트 수입니다. */
            static constexpr uint32 kMinAgentsPerLightChunk = 256;

            /** @brief 에이전트의 경로 탐색이 줄에 서 있거나 도는 중이면 true 입니다. */
            static bool isPathSearchPending( const dtCrowdAgent& agent, const dtPathQueue& pathQueue )
            {
                if ( agent.targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE )
                    return true;
                if ( agent.targetState != DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
                    return false;
                // 줄의 상태는 시작 전이 0 이고 도는 중이 진행 중이다. 둘 다 아직 끝나지 않은 탐색이다.
                const dtStatus status = pathQueue.getRequestStatus( agent.targetPathqRef );
                return dtStatusSucceed( status ) == false && dtStatusFailed( status ) == false;
            }
        };
    } // namespace

    /**
     * @brief 군중 에이전트 하나의 상태입니다(`DetourNavCrowd::writeAgentState` 의 머리 뒤 본문). 이웃 · 변위 · 속도 샘플은 `update` 가 처음부터 다시 구해 싣지 않는다.
     * @details 값 범위(상태 · 개수)는 읽기가 거절한다. 폴리곤 참조가 이 내비메시에 있는지는 내비메시를 아는 `readAgentState` 가 본다.
     */
    struct DetourNavCrowd::AgentState
    {
        struct Corner
        {
            float3 _vertex{};
            uint8  _flags{ 0 };
            uint64 _poly{ 0 };
        };
        float3         _arrMotion[4]{}; ///< npos · dvel · nvel · vel
        vector<Corner> _listCorner;     ///< 갱신 앞에서 링크 폴리곤을 읽는 데 쓴다(`update` 첫머리)
        float3         _targetPosition{};
        float3         _pathPosition{};
        float3         _pathTarget{};
        vector<uint64> _listPath;
        float3         _boundaryCenter{}; ///< 지역 경계는 (첫 폴리곤, 중심)으로 다시 지으면 같은 벽 조각이 나온다(`dtLocalBoundary::update` 는 둘만 읽는다)
        float3         _arrAnim[3]{};     ///< 링크 애니메이션의 initPos · startPos · endPos
        float3         _target{};
        float32        _topologyOptTime{ 0.0f };
        LinkTraversal  _link{};
        uint64         _targetRef{ 0 };
        uint64         _boundaryPoly{ 0 };
        uint64         _animPoly{ 0 };
        float32        _desiredSpeed{ 0.0f };
        float32        _targetReplanTime{ 0.0f };
        float32        _animTime{ 0.0f };
        float32        _animTimeMax{ 0.0f }; ///< Detour `dtCrowdAgentAnimation::tmax` 의 비트 그대로다(되돌린 갱신이 기록과 비트까지 같아야 해 float 로 둔다)
        uint8          _state{ 0 };
        uint8          _targetState{ 0 };
        uint8          _bFailed{ 0 };
        bool           _bPartial{ false };
        bool           _bTargetReplan{ false };
        bool           _bAnimActive{ false };

        SW_DECLARE_STATE_IO();
    };

    /** @brief `dtCrowd::update` 의 에이전트별 단계를 청크로 나눠 작업 풀에 냅니다. 경로 줄의 예산 탐색은 회피 단계와 함께 냅니다(반복 수가 0 이면 줄을 건드리지 않습니다). 갱신 하나 동안만 삽니다. */
    class DetourNavCrowd::StepRunner final : public dtCrowdStepRunner
    {
    public:
        StepRunner( const vector<StepScratch>& listScratch, dtPathQueue& pathQueue, int32 pathSearchIterations )
            : _listScratch{ listScratch }
            , _pathQueue{ pathQueue }
            , _pCrowd{ nullptr }
            , _step{ DT_CROWD_STEP_PATH }
            , _pathSearchIterations{ pathSearchIterations }
            , _agentCount{ 0 }
            , _chunkCount{ 0 }
            , _pathQueueBlockCount{ 0 }
            , _sampleCount{ 0 }
        {
        }

        int runAll( dtCrowd& crowd, const dtCrowdStep step, const int count ) override
        {
            using Internal = DetourNavCrowdInternal;
            _pCrowd        = &crowd;
            _step          = step;
            _agentCount    = static_cast<uint32>( count );
            switch ( step )
            {
                case DT_CROWD_STEP_PATH:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.crowdPath" );
                    return runChunks( Internal::kMinAgentsPerChunk );
                }
                case DT_CROWD_STEP_STEER:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.crowdSteer" );
                    return runChunks( Internal::kMinAgentsPerChunk );
                }
                case DT_CROWD_STEP_PLAN:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.avoidance" );
                    return runChunksWithPathQueue( Internal::kMinAgentsPerChunk );
                }
                case DT_CROWD_STEP_INTEGRATE:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.crowdIntegrate" );
                    return runChunks( Internal::kMinAgentsPerLightChunk );
                }
                case DT_CROWD_STEP_COLLIDE:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.crowdCollide" );
                    return runChunks( Internal::kMinAgentsPerLightChunk );
                }
                case DT_CROWD_STEP_MOVE:
                {
                    SW_PROFILE_SCOPE( "Task.Navigation.crowdMove" );
                    return runChunks( Internal::kMinAgentsPerChunk );
                }
            }
            return 0;
        }

    private:
        int32 runChunks( uint32 minAgentsPerChunk )
        {
            _chunkCount          = MathUtil::min( static_cast<uint32>( _listScratch.size() ), MathUtil::divideAndRoundUp( _agentCount, minAgentsPerChunk ) );
            _pathQueueBlockCount = 0;
            return runBlocks();
        }

        /**
         * @brief 청크와 함께 경로 줄의 예산 탐색을 돌립니다. 줄은 첫 블록이라 부른 스레드가 바로 집고, 그동안 워커가 청크를 돈다.
         * @details 청크가 하나뿐이면 일을 넘기는 비용이 줄보다 크다 — 줄을 먼저 돌리고 청크를 이 스레드에서 돈다(작은 군중은 전과 같이 직렬이다).
         */
        int32 runChunksWithPathQueue( uint32 minAgentsPerChunk )
        {
            _chunkCount          = MathUtil::min( static_cast<uint32>( _listScratch.size() ), MathUtil::divideAndRoundUp( _agentCount, minAgentsPerChunk ) );
            const bool bAdvance  = _pathSearchIterations > 0; // `dtPathQueue::update( 0 )` 도 끝난 칸의 수명을 줄이므로 부르지 않는다
            _pathQueueBlockCount = bAdvance && _chunkCount >= 2 ? 1u : 0u;
            if ( bAdvance && _pathQueueBlockCount == 0 )
                advancePathQueue();
            return runBlocks();
        }

        int32 runBlocks()
        {
            _sampleCount.store( 0, std::memory_order_relaxed );
            EngineThreadAccess::parallelFor( _pathQueueBlockCount + _chunkCount, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &StepRunner::runBlockRange, this ) );
            return _sampleCount.load( std::memory_order_relaxed );
        }

        /** @brief 줄의 탐색을 예산만큼 돌립니다. 줄 칸과 줄의 질의 객체만 쓰고 내비메시는 읽기만 한다 — 함께 도는 회피 청크는 줄을 만지지 않는다. */
        void advancePathQueue() const
        {
            SW_PROFILE_SCOPE( "Task.Navigation.pathQueue" );
            // 예산 밖의 탐색은 다음 갱신이 잇는다. 반복 수로 끊으므로 끊긴 자리도 실행마다 같다(Detour 군중이 안에서 더 도는 100 번은 따로다).
            _pathQueue.update( _pathSearchIterations );
        }

        /** @brief 병렬 본문 — 청크는 자기 스크래치 질의와 자기 구간 에이전트만 씁니다. 남의 에이전트는 그 단계가 쓰지 않는 값만 읽는다. 줄 블록(있으면 첫 블록)은 줄만 쓴다. */
        void runBlockRange( uint32 blockStart, uint32 blockEnd )
        {
            for ( uint32 block = blockStart; block < blockEnd; ++block )
            {
                if ( block < _pathQueueBlockCount )
                {
                    advancePathQueue();
                    continue;
                }
                const uint32       chunk   = block - _pathQueueBlockCount;
                const int32        begin   = static_cast<int32>( static_cast<uint64>( _agentCount ) * chunk / _chunkCount );
                const int32        end     = static_cast<int32>( static_cast<uint64>( _agentCount ) * ( chunk + 1 ) / _chunkCount );
                const StepScratch& scratch = _listScratch[chunk];
                _sampleCount.fetch_add( _pCrowd->runStep( _step, begin, end, scratch._pNavQuery, scratch._pObstacleQuery ), std::memory_order_relaxed );
            }
        }

    private:
        const vector<StepScratch>& _listScratch;
        dtPathQueue&               _pathQueue;
        dtCrowd*                   _pCrowd;
        dtCrowdStep                _step;
        int32                      _pathSearchIterations;
        uint32                     _agentCount;
        uint32                     _chunkCount;
        uint32                     _pathQueueBlockCount; ///< 도는 중인 단계가 청크 앞에 낸 줄 블록 수(0 또는 1)
        atomic<int32>              _sampleCount;
    };

    /**
     * @brief 갱신의 준비 단계입니다 — 적어 둔 바깥 자리(`syncAgentPosition`)를 통로를 따라 받고, 갱신 직전의 자리와 마지막 모퉁이의 링크를 적습니다. 갱신 하나 동안만 삽니다.
     * @details 칸의 시작 포인터는 부른 스레드가 span 으로 한 번 집는다(워커는 컨테이너를 만지지 않는다). 청크는 칸을 고르게 자른 구간이고 자기 스크래치 질의를 쓴다.
     */
    class DetourNavCrowd::PrepareStep final
    {
    public:
        PrepareStep( dtCrowd& crowd, const vector<StepScratch>& listScratch, span<LinkTraversal> listLink, span<uint8> listPushed, span<const float3> listPushedPosition, uint32 chunkCount )
            : _crowd{ crowd }
            , _listScratch{ listScratch }
            , _listLink{ listLink }
            , _listPushed{ listPushed }
            , _listPushedPosition{ listPushedPosition }
            , _chunkCount{ chunkCount }
        {
        }

        /** @brief 병렬 본문 — 청크는 자기 스크래치 질의와 자기 구간의 칸(에이전트 · 링크 기록 · 바깥 자리 표시)만 쓰고 내비메시는 읽기만 합니다. 결과는 청크 수와 상관없다. */
        void runChunkRange( uint32 chunkStart, uint32 chunkEnd ) const
        {
            const uint64 slotCount = _listLink.size();
            for ( uint32 chunk = chunkStart; chunk < chunkEnd; ++chunk )
            {
                const size_t          slotBegin = static_cast<size_t>( slotCount * chunk / _chunkCount );
                const size_t          slotEnd   = static_cast<size_t>( slotCount * ( chunk + 1 ) / _chunkCount );
                dtNavMeshQuery* const pQuery    = _listScratch[chunk]._pNavQuery;
                for ( size_t slot = slotBegin; slot < slotEnd; ++slot )
                {
                    dtCrowdAgent* pAgent = _crowd.getEditableAgent( static_cast<int32>( slot ) );
                    if ( pAgent->active == false )
                        continue;
                    if ( _listPushed[slot] == SW_TRUE )
                    {
                        _listPushed[slot] = SW_FALSE;
                        // 통로를 따라 새 위치로 끌어 옮긴다(벽을 넘지 않는다). 경로는 유지한다.
                        if ( pAgent->corridor.movePosition( _listPushedPosition[slot].data(), pQuery, _crowd.getFilter( 0 ) ) )
                            dtVcopy( pAgent->npos, pAgent->corridor.getPos() );
                    }
                    // 갱신이 에이전트를 링크 위로 옮기면 모퉁이를 지운다 — 어느 링크인지는 갱신 전의 마지막 모퉁이로만 알 수 있다.
                    LinkTraversal& traversal    = _listLink[slot];
                    const bool     bLastIsLink  = pAgent->ncorners > 0 && ( pAgent->cornerFlags[pAgent->ncorners - 1] & DT_STRAIGHTPATH_OFFMESH_CONNECTION ) != 0;
                    traversal._previousPosition = float3( pAgent->npos );
                    traversal._pendingPoly      = bLastIsLink ? RecastUtil::toNavPolyRef( pAgent->cornerPolys[pAgent->ncorners - 1] ) : NavPolyRef::Invalid;
                }
            }
        }

    private:
        dtCrowd&                   _crowd;
        const vector<StepScratch>& _listScratch;
        span<LinkTraversal>        _listLink;
        span<uint8>                _listPushed;
        span<const float3>         _listPushedPosition;
        uint32                     _chunkCount;
    };

    void DetourNavCrowd::LinkTraversal::serializeState( StateIO& io )
    {
        // 폴리곤 참조는 64 비트 정수로 싣는다(쓰기 · 읽기가 같은 줄을 지나도록 지역 값으로 오간다).
        uint64 pendingPoly = static_cast<uint64>( _pendingPoly );
        uint64 linkPoly    = static_cast<uint64>( _linkPoly );
        io.value( _start );
        io.value( _end );
        io.value( _previousPosition );
        io.value( _velocity );
        io.value( pendingPoly );
        io.value( linkPoly );
        io.value( _linkID );
        _pendingPoly = static_cast<NavPolyRef>( pendingPoly );
        _linkPoly    = static_cast<NavPolyRef>( linkPoly );
    }

    void DetourNavCrowd::AgentState::serializeState( StateIO& io )
    {
        io.value( _state );
        io.flag( _bPartial );
        io.value( _topologyOptTime );
        io.value( _desiredSpeed );
        for ( float3& motion : _arrMotion )
        {
            io.value( motion );
        }
        io.list( _listCorner, []( StateIO& entryIO, Corner& corner )
        {
            entryIO.value( corner._vertex );
            entryIO.value( corner._flags );
            entryIO.value( corner._poly );
        } );
        if ( io.validate( _listCorner.size() <= static_cast<size_t>( DT_CROWDAGENT_MAX_CORNERS ) ) == false )
            return;
        // 경로 줄을 기다리는 상태(`WAITING_FOR_PATH`)는 그대로 싣는다. 줄의 탐색 진행은 실을 수 없어, 뜨는 쪽과 읽는 쪽 모두 다음 갱신이 빈 줄에서 다시 세운다(`restartPathSearches`).
        io.value( _targetState );
        io.value( _targetRef );
        io.value( _targetPosition );
        io.flag( _bTargetReplan );
        io.value( _targetReplanTime );
        io.value( _pathPosition );
        io.value( _pathTarget );
        io.list( _listPath );
        if ( io.validate( _listPath.empty() == false && _listPath.size() < DetourNavCrowdInternal::kPathCapacity ) == false )
            return;
        io.value( _boundaryCenter );
        io.value( _boundaryPoly );
        io.flag( _bAnimActive );
        for ( float3& anim : _arrAnim )
        {
            io.value( anim );
        }
        io.value( _animPoly );
        io.value( _animTime );
        io.value( _animTimeMax );
        io.flag( _bFailed );
        io.value( _target );
        _link.serializeState( io );
        io.validate( _state <= DT_CROWDAGENT_STATE_OFFMESH && _targetState <= DT_CROWDAGENT_TARGET_VELOCITY );
        io.end();
    }

    DetourNavCrowd::DetourNavCrowd()
        : _pCrowd{ nullptr }
        , _pQuery{ nullptr }
        , _pNavMesh{ nullptr }
        , _listStepScratch{}
        , _listFailed{}
        , _listTarget{}
        , _listLink{}
        , _listPushedPosition{}
        , _listPushed{}
        , _pushedCount{ 0 }
        , _maxAgentCount{ 0 }
        , _activeAgentCount{ 0 }
        , _pathSearchIterationsPerUpdate{ 0 }
        , _searchedRevision{ 0 }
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
        const uint32 capacity       = MathUtil::min( maxAgentCount, Internal::kInitialAgentCapacity );
        _pNavMesh                   = &navMesh;
        _pCrowd                     = dtAllocCrowd();
        _pQuery                     = dtAllocNavMeshQuery();
        const bool bCrowdInitFailed = _pCrowd == nullptr || _pQuery == nullptr || _pCrowd->init( static_cast<int32>( capacity ), maxAgentRadius, pNavMesh ) == false ||
                                      dtStatusFailed( _pQuery->init( pNavMesh, Internal::kQueryNodeCount ) ) || reserveStepScratch( capacity ) == false;
        if ( bCrowdInitFailed )
        {
            shutdown();
            return false;
        }
        for ( size_t quality = 0; quality < SW_COUNT_OF( Internal::kArrAdaptiveSample ); ++quality )
        {
            const Internal::AdaptiveSample& sample    = Internal::kArrAdaptiveSample[quality];
            dtObstacleAvoidanceParams       avoidance = *_pCrowd->getObstacleAvoidanceParams( 0 );
            avoidance.velBias                         = 0.5f;
            avoidance.adaptiveDivs                    = sample._division;
            avoidance.adaptiveRings                   = sample._ring;
            avoidance.adaptiveDepth                   = sample._depth;
            _pCrowd->setObstacleAvoidanceParams( static_cast<int32>( quality ), &avoidance );
        }
        _maxAgentCount                 = maxAgentCount;
        _pathSearchIterationsPerUpdate = static_cast<int32>( navMesh.getAgentType()._pathSearchIterationsPerUpdate ); // PROPERTY 상한(2^20)이 int32 안이다
        _searchedRevision              = navMesh.getRevision();
        _bRestartPathSearches          = SW_FALSE;
        _listFailed.assign( capacity, SW_FALSE );
        _listTarget.assign( capacity, float3{} );
        _listLink.assign( capacity, LinkTraversal{} );
        _listPushedPosition.assign( capacity, float3{} );
        _listPushed.assign( capacity, SW_FALSE );
        return true;
    }

    void DetourNavCrowd::shutdown()
    {
        dtFreeCrowd( _pCrowd );
        dtFreeNavMeshQuery( _pQuery );
        _pCrowd   = nullptr;
        _pQuery   = nullptr;
        _pNavMesh = nullptr;
        for ( const StepScratch& scratch : _listStepScratch )
        {
            dtFreeNavMeshQuery( scratch._pNavQuery );
            dtFreeObstacleAvoidanceQuery( scratch._pObstacleQuery );
        }
        _listStepScratch.clear();
        _listFailed.clear();
        _listTarget.clear();
        _listLink.clear();
        _listPushedPosition.clear();
        _listPushed.clear();
        _pushedCount                   = 0;
        _maxAgentCount                 = 0;
        _activeAgentCount              = 0;
        _pathSearchIterationsPerUpdate = 0;
        _searchedRevision              = 0;
        _bRestartPathSearches          = SW_FALSE;
    }

    bool DetourNavCrowd::reserveStepScratch( uint32 agentCount )
    {
        using Internal          = DetourNavCrowdInternal;
        const uint32 chunkCount = MathUtil::min( Internal::kMaxStepChunkCount, MathUtil::divideAndRoundUp( agentCount, Internal::kMinAgentsPerChunk ) );
        while ( _listStepScratch.size() < chunkCount )
        {
            _listStepScratch.push_back( StepScratch{ dtAllocNavMeshQuery(), dtAllocObstacleAvoidanceQuery() } );
            const StepScratch& scratch = _listStepScratch.back();
            const bool         bOpened = scratch._pNavQuery != nullptr && scratch._pObstacleQuery != nullptr &&
                                         dtStatusSucceed( scratch._pNavQuery->init( _pNavMesh->getDetourNavMesh(), DT_CROWD_MAX_COMMON_NODES ) ) &&
                                         scratch._pObstacleQuery->init( DT_CROWDAGENT_MAX_NEIGHBOURS, DT_CROWD_MAX_AVOIDANCE_SEGMENTS );
            if ( bOpened )
                continue;
            dtFreeNavMeshQuery( scratch._pNavQuery );
            dtFreeObstacleAvoidanceQuery( scratch._pObstacleQuery );
            _listStepScratch.pop_back();
            return false;
        }
        return true;
    }

    bool DetourNavCrowd::reserveAgentSlots( uint32 slotCount )
    {
        const uint32 slotCapacity = static_cast<uint32>( _listLink.size() );
        if ( slotCount <= slotCapacity )
            return true;
        if ( slotCount > _maxAgentCount )
            return false;
        const uint32 grownCapacity = MathUtil::min( _maxAgentCount, MathUtil::max( slotCount, slotCapacity * 2 ) );
        if ( reserveStepScratch( grownCapacity ) == false || _pCrowd->reserveAgents( static_cast<int32>( grownCapacity ) ) == false )
        {
            SW_LOG_ERROR_ID( "DetourNavCrowd.AgentSlotsNotGrown", "군중 칸을 %# 개에서 %# 개로 늘리지 못했다(메모리 부족). 새 에이전트는 들어가지 못하고 있던 에이전트는 그대로 움직인다", slotCapacity, grownCapacity );
            return false;
        }
        _listFailed.resize( grownCapacity, SW_FALSE );
        _listTarget.resize( grownCapacity, float3{} );
        _listLink.resize( grownCapacity, LinkTraversal{} );
        _listPushedPosition.resize( grownCapacity, float3{} );
        _listPushed.resize( grownCapacity, SW_FALSE );
        return true;
    }

    bool DetourNavCrowd::isActiveAgent( NavCrowdAgentID agentID ) const
    {
        if ( _pCrowd == nullptr )
            return false;
        const dtCrowdAgent* pAgent = _pCrowd->getAgent( agentID.getValue() ); // 칸 밖이면 null 이다
        return pAgent != nullptr && pAgent->active;
    }

    template <typename TFunction>
    void DetourNavCrowd::forEachActiveAgent( TFunction&& function ) const
    {
        for ( uint32 agentIndex = 0; agentIndex < static_cast<uint32>( _listLink.size() ); ++agentIndex )
        {
            if ( isActiveAgent( static_cast<NavCrowdAgentID>( agentIndex ) ) )
                function( agentIndex );
        }
    }

    NavCrowdAgentID DetourNavCrowd::addAgent( const float3& position, const NavCrowdAgentParams& params, NavCrowdAgentID slot )
    {
        if ( _pCrowd == nullptr )
            return NavCrowdAgentID{};
        const bool bSlotRequested = slot.getValue() >= 0;
        if ( bSlotRequested && reserveAgentSlots( static_cast<uint32>( slot.getValue() ) + 1 ) == false )
            return NavCrowdAgentID{};
        dtCrowdAgentParams detourParams{};
        DetourNavCrowdInternal::toDetourParams( params, detourParams );
        int32      agentIndex     = _pCrowd->addAgent( position.data(), &detourParams, slot.getValue() );
        const bool bEverySlotUsed = agentIndex < 0 && bSlotRequested == false;
        if ( bEverySlotUsed && reserveAgentSlots( static_cast<uint32>( _listLink.size() ) + 1 ) )
            agentIndex = _pCrowd->addAgent( position.data(), &detourParams, slot.getValue() );
        if ( agentIndex < 0 )
            return NavCrowdAgentID{};
        // Detour 는 목표 자리 · 모퉁이 수 · 링크 애니메이션을 채우지 않아 앞 할당의 힙 값(NaN 일 수 있다)이 남는다. 리플레이 키가 그 값을 실으면 읽는 쪽이 거절한다.
        dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( agentIndex );
        dtVset( pAgent->targetPos, 0.0f, 0.0f, 0.0f );
        pAgent->ncorners = 0;
        Memory::set( _pCrowd->getEditableAgentAnim( agentIndex ), 0, sizeof( dtCrowdAgentAnimation ) );
        _listFailed[static_cast<size_t>( agentIndex )] = SW_FALSE;
        _listTarget[static_cast<size_t>( agentIndex )] = position;
        _listLink[static_cast<size_t>( agentIndex )]   = LinkTraversal{};
        discardPushedPosition( static_cast<size_t>( agentIndex ) ); // 이 칸을 쓰던 에이전트의 것이다
        ++_activeAgentCount;
        return NavCrowdAgentID{ agentIndex };
    }

    void DetourNavCrowd::removeAgent( NavCrowdAgentID agentID )
    {
        if ( isActiveAgent( agentID ) == false )
            return;
        _pCrowd->removeAgent( agentID.getValue() );
        discardPushedPosition( static_cast<size_t>( agentID.getValue() ) );
        --_activeAgentCount;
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
        const dtPolyRef targetRef = RecastUtil::findPolyInBox( _pQuery, target.data(), _pCrowd->getQueryHalfExtents(), _pCrowd->getFilter( 0 ), arrNearest ); // 상자 밖이면 0 이다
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
        // Detour 의 addAgent 가 하는 것과 같은 초기화다. 통로를 새 위치에서 다시 시작한다 — 그 앞에 알린 바깥 자리는 옛 통로의 것이라 버린다.
        discardPushedPosition( static_cast<size_t>( agentID.getValue() ) );
        dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( agentID.getValue() );
        float32       arrNearest[3]{ position._x, position._y, position._z };
        // 못 찾거나 상자 밖이면 ref 0 이고 붙은 점 대신 요청한 위치를 쓴다.
        float32         arrFound[3]{};
        const dtPolyRef polyRef = RecastUtil::findPolyInBox( _pQuery, position.data(), _pCrowd->getQueryHalfExtents(), _pCrowd->getFilter( 0 ), arrFound );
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
        // 통로를 따라 끌어 옮기는 내비메시 질의는 다음 `update` 의 준비 단계가 청크로 나눠 한다 — 여기(게임 스레드, 에이전트마다 직렬)는 자리만 적는다.
        const size_t slot = static_cast<size_t>( agentID.getValue() );
        if ( _listPushed[slot] == SW_FALSE )
            ++_pushedCount;
        _listPushed[slot]         = SW_TRUE;
        _listPushedPosition[slot] = position;
    }

    void DetourNavCrowd::discardPushedPosition( size_t slot )
    {
        if ( _listPushed[slot] == SW_FALSE )
            return;
        _listPushed[slot] = SW_FALSE;
        --_pushedCount;
    }

    void DetourNavCrowd::update( float32 deltaTime )
    {
        using Internal          = DetourNavCrowdInternal;
        const bool bTimeStopped = deltaTime <= 0.0f;
        const bool bNothingToDo = bTimeStopped && _pushedCount == 0;
        if ( _pCrowd == nullptr || bNothingToDo )
            return;
        // 준비 단계 — 바깥이 옮긴 자리는 시간이 서 있는 갱신에서도 받는다(받지 않으면 그 자리가 다음 키에 실리지 않는다). 질의는 알린 에이전트만 하므로 청크 수는 칸 수가 아니라 알린 수로 정한다.
        const uint32      lightChunkCount  = MathUtil::divideAndRoundUp( static_cast<uint32>( _listLink.size() ), Internal::kMinAgentsPerLightChunk );
        const uint32      pushedChunkCount = MathUtil::divideAndRoundUp( _pushedCount, Internal::kMinAgentsPerChunk );
        const uint32      chunkCount       = MathUtil::min( static_cast<uint32>( _listStepScratch.size() ), MathUtil::max( lightChunkCount, pushedChunkCount ) );
        const PrepareStep prepare{ *_pCrowd, _listStepScratch, span<LinkTraversal>( _listLink ), span<uint8>( _listPushed ), span<const float3>( _listPushedPosition ), chunkCount };
        EngineThreadAccess::parallelFor( chunkCount, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &PrepareStep::runChunkRange, &prepare ) );
        _pushedCount = 0;
        if ( bTimeStopped )
            return;
        // Detour 는 줄을 읽기 전용(`getPathQueue`)으로만 내준다. 줄은 군중이 쥔 상수가 아닌 칸이라 const 를 벗겨 돌려도 된다.
        dtPathQueue& pathQueue = *const_cast<dtPathQueue*>( _pCrowd->getPathQueue() );
        // 지난 갱신이 끝낸 탐색은 이번 갱신이 받는다. 그 사이 타일이 바뀌었으면 결과의 폴리곤 참조가 낡아 닿을 길도 `Failed` 로 끝난다 — 기다리는 탐색을 지금 내비메시에서 다시 찾는다.
        const uint32 revision            = _pNavMesh->getRevision();
        const bool   bSearchesStale      = revision != _searchedRevision && hasQueuedSearch();
        int32        avoidanceIterations = _pathSearchIterationsPerUpdate; // 회피 단계와 함께 도는 예산
        _searchedRevision                = revision;
        if ( _bRestartPathSearches == SW_TRUE )
        {
            // 끝까지 돌려 다시 세운 차례가 결과에 닿지 않게 한다 — 되돌린 쪽은 에이전트를 다른 번호로 넣을 수 있다.
            _bRestartPathSearches = SW_FALSE;
            restartQueuedSearches( pathQueue, Internal::kPathQueueUnlimitedIterations );
        }
        else if ( bSearchesStale )
        {
            // 이 갱신의 예산을 수확 앞에서 쓴다. 회피 단계까지 미루면 타일이 갱신마다 바뀌는 동안(장애물 캐시 · 스트리밍) 결과를 받기 전에 계속 버린다.
            // 예산이 노드 풀보다 작아도 풀만큼은 돌려 탐색 하나가 한 갱신에 끝나게 한다. 끊긴 진행은 다음 판에서 버려지기 때문이다.
            restartQueuedSearches( pathQueue, MathUtil::max( _pathSearchIterationsPerUpdate, Internal::kPathQueueNodeCount ) );
            avoidanceIterations = 0;
        }
        if ( _pCrowd == nullptr )
            return; // 줄을 다시 열지 못해 군중을 내렸다
        StepRunner runner{ _listStepScratch, pathQueue, avoidanceIterations };
        _pCrowd->update( deltaTime, nullptr, &runner );
        // 본문은 군중(진행이 끝나 읽기만 한다)과 줄(읽기)을 읽고, 자기 칸의 링크 기록에만 쓴다. 남은 탐색 수는 구간 합을 한 번 더한다.
        atomic<uint32> carriedCount{ 0 };
        EngineThreadAccess::parallelFor( static_cast<uint32>( _listLink.size() ), ParallelSchedule::byCost(), [this, deltaTime, &pathQueue, &carriedCount]( uint32 slotStart, uint32 slotEnd, span<LinkTraversal> listLink )
        {
            uint32 rangeCarriedCount = 0;
            for ( uint32 agentIndex = slotStart; agentIndex < slotEnd; ++agentIndex )
            {
                LinkTraversal&      traversal = listLink[agentIndex - slotStart];
                const dtCrowdAgent* pAgent    = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
                if ( pAgent->active == false )
                    continue;
                if ( DetourNavCrowdInternal::isPathSearchPending( *pAgent, pathQueue ) )
                    ++rangeCarriedCount;
                if ( pAgent->state != DT_CROWDAGENT_STATE_OFFMESH )
                {
                    traversal._linkPoly = NavPolyRef::Invalid;
                    traversal._linkID   = 0;
                    continue;
                }
                if ( traversal._linkPoly == NavPolyRef::Invalid )
                    beginLinkTraversal( traversal );
                traversal._velocity = ( float3( pAgent->npos ) - traversal._previousPosition ) * ( 1.0f / deltaTime );
            }
            carriedCount.fetch_add( rangeCarriedCount, std::memory_order_relaxed );
        }, span<LinkTraversal>( _listLink ) );
        // 0 이 아닌 갱신이 이어지면 예산이 모자란다(시나리오 `nav_path_budget` 가 본다). 이 갱신의 예산까지 돈 뒤에 남은 탐색이다.
        SW_PROFILE_COUNT( "Task.Navigation.pathSearchesCarried", carriedCount.load( std::memory_order_relaxed ) );
    }

    bool DetourNavCrowd::hasQueuedSearch() const
    {
        for ( uint32 agentIndex = 0; agentIndex < static_cast<uint32>( _listLink.size() ); ++agentIndex )
        {
            const dtCrowdAgent* pAgent = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            if ( pAgent->active && pAgent->targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
                return true;
        }
        return false;
    }

    void DetourNavCrowd::restartQueuedSearches( dtPathQueue& pathQueue, int32 iterations )
    {
        using Internal = DetourNavCrowdInternal;
        SW_PROFILE_SCOPE( "Task.Navigation.pathQueue" );
        if ( pathQueue.init( static_cast<int32>( Internal::kPathCapacity ), Internal::kPathQueueNodeCount, _pNavMesh->getDetourNavMesh() ) == false )
        {
            SW_LOG_ERROR_ID( "DetourNavCrowd.PathQueueReopenFailed", "The crowd path queue could not be reopened (out of memory) - the crowd stops and its agents no longer move" );
            shutdown();
            return;
        }
        // 줄의 칸은 `DT_PATHQ_MAX_REQUESTS` 개이고 경로를 기다리는 에이전트는 저마다 칸 하나를 쥐고 있었으므로 빈 줄에는 모두 들어간다. 그래도 못 들면 Detour 처럼 줄을 기다린다.
        forEachActiveAgent( [this, &pathQueue]( uint32 agentIndex )
        {
            dtCrowdAgent* pAgent = _pCrowd->getEditableAgent( static_cast<int32>( agentIndex ) );
            if ( pAgent->targetState != DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
                return;
            // `dtCrowd::updateMoveRequest` 가 줄에 넣는 인자 그대로다.
            pAgent->targetPathqRef = pathQueue.request( pAgent->corridor.getLastPoly(), pAgent->targetRef, pAgent->corridor.getTarget(), pAgent->targetPos, _pCrowd->getFilter( pAgent->params.queryFilterType ) );
            if ( pAgent->targetPathqRef == DT_PATHQ_INVALID )
                pAgent->targetState = DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE;
        } );
        pathQueue.update( iterations );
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
        forEachActiveAgent( [this, pPathQueue, &count]( uint32 agentIndex )
        {
            count += DetourNavCrowdInternal::isPathSearchPending( *_pCrowd->getAgent( static_cast<int32>( agentIndex ) ), *pPathQueue ) ? 1u : 0u;
        } );
        return count;
    }

    void DetourNavCrowd::beginLinkTraversal( LinkTraversal& inoutTraversal ) const
    {
        const bool                 bPending = inoutTraversal._pendingPoly != NavPolyRef::Invalid;
        const dtOffMeshConnection* pLink    = bPending ? _pNavMesh->getDetourNavMesh()->getOffMeshConnectionByRef( RecastUtil::toDetourPolyRef( inoutTraversal._pendingPoly ) ) : nullptr;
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
        const float3 first       = float3( &pLink->pos[0] );
        const float3 second      = float3( &pLink->pos[3] );
        const bool   bForward    = float3::getHorizontalDistance( first, inoutTraversal._previousPosition ) <=
                                   float3::getHorizontalDistance( second, inoutTraversal._previousPosition );
        inoutTraversal._linkPoly = inoutTraversal._pendingPoly;
        inoutTraversal._linkID   = pLink->userId;
        inoutTraversal._start    = bForward ? first : second;
        inoutTraversal._end      = bForward ? second : first;
    }

    bool DetourNavCrowd::tryGetAgentState( NavCrowdAgentID agentID, NavCrowdAgentState& outState ) const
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
                const bool    bNoCorner      = pAgent->ncorners == 0 && targetDistance <= pAgent->params.radius + DetourNavCrowdInternal::kArrivalSlack;
                const bool    bArrived       = bNoCorner || ( bLastIsEnd && pAgent->ncorners == 1 && remaining <= pAgent->params.radius * DetourNavCrowdInternal::kArrivalRadiusRatio + DetourNavCrowdInternal::kArrivalSlack );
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
        AgentState                   state;
        state._state           = pAgent->state;
        state._bPartial        = pAgent->partial;
        state._topologyOptTime = pAgent->topologyOptTime;
        state._desiredSpeed    = pAgent->desiredSpeed;
        state._arrMotion[0]    = float3( pAgent->npos );
        state._arrMotion[1]    = float3( pAgent->dvel );
        state._arrMotion[2]    = float3( pAgent->nvel );
        state._arrMotion[3]    = float3( pAgent->vel );
        for ( int32 cornerIndex = 0; cornerIndex < pAgent->ncorners; ++cornerIndex )
        {
            state._listCorner.push_back( AgentState::Corner{ float3( &pAgent->cornerVerts[static_cast<ptrdiff_t>( cornerIndex ) * 3] ), pAgent->cornerFlags[cornerIndex], static_cast<uint64>( pAgent->cornerPolys[cornerIndex] ) } );
        }
        state._targetState = pAgent->targetState;
        // 목표가 없거나 실패 · 속도 요청이면 Detour 는 targetRef 를 읽지 않고, 타일을 다시 지은 뒤의 낡은 값이 남아 있다 — 0 으로 써야 읽는 쪽이 거절하지 않는다.
        const bool bTargetRefUsed       = pAgent->targetState != DT_CROWDAGENT_TARGET_NONE && pAgent->targetState != DT_CROWDAGENT_TARGET_FAILED && pAgent->targetState != DT_CROWDAGENT_TARGET_VELOCITY;
        state._targetRef                = bTargetRefUsed ? static_cast<uint64>( pAgent->targetRef ) : 0u;
        state._targetPosition           = float3( pAgent->targetPos );
        state._bTargetReplan            = pAgent->targetReplan;
        state._targetReplanTime         = pAgent->targetReplanTime;
        const dtPathCorridor& agentPath = pAgent->corridor;
        state._pathPosition             = float3( agentPath.getPos() );
        state._pathTarget               = float3( agentPath.getTarget() );
        for ( int32 pathIndex = 0; pathIndex < agentPath.getPathCount(); ++pathIndex )
        {
            state._listPath.push_back( static_cast<uint64>( agentPath.getPath()[pathIndex] ) );
        }
        state._boundaryCenter = float3( pAgent->boundary.getCenter() );
        state._boundaryPoly   = pAgent->boundary.getPolyCount() > 0 ? static_cast<uint64>( pAgent->boundary.getPoly( 0 ) ) : 0u;
        state._bAnimActive    = pAnim->active;
        state._arrAnim[0]     = float3( pAnim->initPos );
        state._arrAnim[1]     = float3( pAnim->startPos );
        state._arrAnim[2]     = float3( pAnim->endPos );
        state._animPoly       = pAnim->active ? static_cast<uint64>( pAnim->polyRef ) : 0u; // 꺼진 링크 애니메이션의 참조는 읽히지 않고 낡아 있을 수 있다
        state._animTime       = pAnim->t;
        state._animTimeMax    = pAnim->tmax;
        const size_t slot     = static_cast<size_t>( agentIndex );
        state._bFailed        = _listFailed[slot];
        state._target         = _listTarget[slot];
        state._link           = _listLink[slot];
        Archive arch;
        arch.writeFormatHeader( Internal::kAgentStateFormat );
        state.writeState( arch );
        if ( arch.isOk() == false )
        {
            SW_LOG_ERROR_ID( "DetourNavCrowd.AgentStateNotWritten", "Crowd agent %# state could not be written - the bytes are left empty", agentID.getValue() );
            return false;
        }
        arch.writeData( outBytes );
        return true;
    }

    bool DetourNavCrowd::readAgentState( NavCrowdAgentID agentID, const vector<uint8>& bytes )
    {
        using Internal = DetourNavCrowdInternal;
        if ( isActiveAgent( agentID ) == false )
            return false;
        // 끝까지 읽고 참조를 모두 확인한 뒤에만 에이전트에 쓴다.
        Archive arch( bytes.data(), bytes.size() );
        if ( arch.validateFormatHeader( Internal::kAgentStateFormat ).has_value() == false )
            return false;
        AgentState state;
        if ( state.readState( arch ) == false )
            return false;
        const dtNavMesh& navMesh       = *_pNavMesh->getDetourNavMesh();
        bool             bPolygonKnown = Internal::isKnownPoly( navMesh, state._targetRef ) && Internal::isKnownPoly( navMesh, state._boundaryPoly ) && Internal::isKnownPoly( navMesh, state._animPoly ) &&
                                         Internal::isKnownPoly( navMesh, static_cast<uint64>( state._link._pendingPoly ) ) && Internal::isKnownLinkPoly( navMesh, state._link._linkPoly );
        for ( const AgentState::Corner& corner : state._listCorner )
        {
            bPolygonKnown = bPolygonKnown && Internal::isKnownPoly( navMesh, corner._poly );
        }
        for ( const uint64 polyRef : state._listPath )
        {
            bPolygonKnown = bPolygonKnown && Internal::isKnownPoly( navMesh, polyRef );
        }
        if ( bPolygonKnown == false )
            return false;

        const int32   agentIndex = agentID.getValue();
        dtCrowdAgent* pAgent     = _pCrowd->getEditableAgent( agentIndex );
        discardPushedPosition( static_cast<size_t>( agentIndex ) ); // 통로를 통째로 입힌다
        pAgent->state           = state._state;
        pAgent->partial         = state._bPartial;
        pAgent->topologyOptTime = state._topologyOptTime;
        pAgent->desiredSpeed    = state._desiredSpeed;
        dtVcopy( pAgent->npos, state._arrMotion[0].data() );
        dtVcopy( pAgent->dvel, state._arrMotion[1].data() );
        dtVcopy( pAgent->nvel, state._arrMotion[2].data() );
        dtVcopy( pAgent->vel, state._arrMotion[3].data() );
        // 쓰지 않는 모퉁이 칸은 0 이다(뜬 쪽과 같은 메모리여야 다음 갱신이 비트까지 같다).
        float32   arrCornerVert[DT_CROWDAGENT_MAX_CORNERS * 3]{};
        uint8     arrCornerFlag[DT_CROWDAGENT_MAX_CORNERS]{};
        dtPolyRef arrCornerPoly[DT_CROWDAGENT_MAX_CORNERS]{};
        for ( size_t cornerIndex = 0; cornerIndex < state._listCorner.size(); ++cornerIndex )
        {
            const AgentState::Corner& corner = state._listCorner[cornerIndex];
            dtVcopy( &arrCornerVert[cornerIndex * 3], corner._vertex.data() );
            arrCornerFlag[cornerIndex] = corner._flags;
            arrCornerPoly[cornerIndex] = static_cast<dtPolyRef>( corner._poly );
        }
        pAgent->ncorners = static_cast<int32>( state._listCorner.size() );
        Memory::copy( pAgent->cornerVerts, arrCornerVert, sizeof( arrCornerVert ) );
        Memory::copy( pAgent->cornerFlags, arrCornerFlag, sizeof( arrCornerFlag ) );
        Memory::copy( pAgent->cornerPolys, arrCornerPoly, sizeof( arrCornerPoly ) );
        pAgent->targetState      = state._targetState;
        pAgent->targetRef        = static_cast<dtPolyRef>( state._targetRef );
        pAgent->targetPathqRef   = DT_PATHQ_INVALID;
        pAgent->targetReplan     = state._bTargetReplan;
        pAgent->targetReplanTime = state._targetReplanTime;
        dtVcopy( pAgent->targetPos, state._targetPosition.data() );
        vector<dtPolyRef> listPath;
        listPath.reserve( state._listPath.size() );
        for ( const uint64 polyRef : state._listPath )
        {
            listPath.push_back( static_cast<dtPolyRef>( polyRef ) );
        }
        pAgent->corridor.reset( listPath[0], state._pathPosition.data() );
        pAgent->corridor.setCorridor( state._pathTarget.data(), listPath.data(), static_cast<int32>( listPath.size() ) );
        // 이 에이전트의 탐색은 다음 갱신이 빈 줄에서 다시 세운다. 키를 입히는 쪽(`SceneNavigationSubsystem`)도 걸지만, 군중에 늦게 든 에이전트도 줄 칸 없이 남지 않게 여기서도 건다.
        if ( state._targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH )
            restartPathSearches();
        if ( state._boundaryPoly != 0 )
            pAgent->boundary.update( static_cast<dtPolyRef>( state._boundaryPoly ), state._boundaryCenter.data(), pAgent->params.collisionQueryRange, _pQuery, _pCrowd->getFilter( pAgent->params.queryFilterType ) );
        else
            pAgent->boundary.reset();
        dtCrowdAgentAnimation* pAnim = _pCrowd->getEditableAgentAnim( agentIndex );
        pAnim->active                = state._bAnimActive;
        dtVcopy( pAnim->initPos, state._arrAnim[0].data() );
        dtVcopy( pAnim->startPos, state._arrAnim[1].data() );
        dtVcopy( pAnim->endPos, state._arrAnim[2].data() );
        pAnim->polyRef    = static_cast<dtPolyRef>( state._animPoly );
        pAnim->t          = state._animTime;
        pAnim->tmax       = state._animTimeMax;
        const size_t slot = static_cast<size_t>( agentIndex );
        _listFailed[slot] = state._bFailed;
        _listTarget[slot] = state._target;
        _listLink[slot]   = state._link;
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

    void DetourNavCrowd::drawDebug( IPhysicsDebugRenderer& renderer, bool bPath, bool bVelocity ) const
    {
        const float3 kLift{ 0.0f, 0.15f, 0.0f };
        const float4 kPathColor{ 1.0f, 0.8f, 0.1f, 1.0f };
        const float4 kVelocityColor{ 0.1f, 1.0f, 0.3f, 1.0f };
        const float4 kDesiredColor{ 0.2f, 0.5f, 1.0f, 1.0f };
        forEachActiveAgent( [&]( uint32 agentIndex )
        {
            const dtCrowdAgent* pAgent   = _pCrowd->getAgent( static_cast<int32>( agentIndex ) );
            const float3        position = float3( pAgent->npos ) + kLift;
            if ( bPath )
            {
                float3 from = position;
                for ( int32 cornerIndex = 0; cornerIndex < pAgent->ncorners; ++cornerIndex )
                {
                    const float3 corner = float3( &pAgent->cornerVerts[static_cast<ptrdiff_t>( cornerIndex ) * 3] ) + kLift;
                    renderer.drawLine( from, corner, kPathColor );
                    from = corner;
                }
            }
            if ( bVelocity )
            {
                renderer.drawLine( position, position + float3( pAgent->vel ), kVelocityColor );
                renderer.drawLine( position + kLift, position + kLift + float3( pAgent->dvel ), kDesiredColor );
            }
        } );
    }
} // namespace sw
