#include "pch.h"

#include "Engine/World/Navigation/Scene/NavMeshState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/File/ByteRange.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"

namespace sw
{
    namespace
    {
        struct NavMeshStateInternal
        {
            /** @brief 자리를 내비메시에 붙이는 범위를 몸 반지름에서 정하는 배율입니다. */
            static constexpr float32 kSearchReachRadiusScale = 4.0f;
            /** @brief 몸을 돌리기 시작하는 속도(m/s)입니다. */
            static constexpr float32 kTurnSpeed = 0.05f;
            /** @brief 앞선 가장자리 점을 타일 경계에서 안쪽으로 당기는 거리(미터)입니다 — 경계 바로 위 점은 이웃 타일이 내려가면 붙을 폴리곤이 없다. */
            static constexpr float32 kFrontierInset = 0.5f;
            /** @brief 새 중간 목표가 이전 것과 이보다 가까우면 군중 요청을 다시 넣지 않는다(미터). */
            static constexpr float32 kSameTargetDistance = 0.05f;
            /** @brief 가장자리 점을 내비메시에 붙일 때 종류의 찾기 범위에 곱하는 배율입니다(타일 가장자리는 걷는 면이 깎여 있다). */
            static constexpr float32 kSnapExtentScale = 2.0f;

            /** @brief 타일 중복 표(`_uniqueDirtyTile`)의 키입니다. */
            static uint64 makeTileKey( const int2& tile ) { return ( static_cast<uint64>( static_cast<uint32>( tile._x ) ) << 32 ) | static_cast<uint32>( tile._y ); }

            static int2 computeTile( const NavTileGrid& grid, const float3& position )
            {
                const float32 size = MathUtil::max( grid._tileWorldSize, MathUtil::kLooseEpsilon );
                return int2{ GridTopology::floorToCoordinate( ( position._x - grid._origin._x ) / size ), GridTopology::floorToCoordinate( ( position._z - grid._origin._z ) / size ) };
            }

            /**
             * @brief 격자의 타일 가운데 `predicate( const int2& tile )` 이 true 인 것을 (Z, X) 차례로 모읍니다.
             * @details @p predicate 는 워커 여럿이 같이 부른다 — 타일마다 두 기하의 영역 해시를 재는 일이라 읽기만 해야 한다. 차례는 워커 수와 상관없다.
             */
            template <typename TPredicate>
            static vector<int2> collectTilesIf( const NavTileGrid& grid, const TPredicate& predicate )
            {
                const uint32 tileCountX = static_cast<uint32>( grid._tileCountX );
                const auto   toTile     = [tileCountX]( const uint32 tileIndex )
                { return int2{ static_cast<int32>( tileIndex % tileCountX ), static_cast<int32>( tileIndex / tileCountX ) }; };
                vector<uint8> listMatched( static_cast<size_t>( grid.getTileCount() ) );
                // 본문은 @p predicate 가 읽는 것(기하 · 격자)을 읽고 제 타일의 칸에만 쓴다.
                EngineThreadAccess::parallelFor( span<uint8>( listMatched ), ParallelSchedule::byCost(), [&predicate, &toTile]( uint32 tileIndex, uint8& outMatched )
                { outMatched = predicate( toTile( tileIndex ) ) ? SW_TRUE : SW_FALSE; } );
                vector<int2> listTile;
                for ( uint32 tileIndex = 0; tileIndex < listMatched.size(); ++tileIndex )
                {
                    if ( listMatched[tileIndex] == SW_TRUE )
                        listTile.push_back( toTile( tileIndex ) );
                }
                return listTile;
            }

            /** @brief 격자의 타일마다(행 우선) @p geometry 의 입력 해시를 잽니다. 색인을 지은 뒤 워커에서 부릅니다. */
            static vector<uint64> computeTileInputHashes( const INavMesh& navMesh, const NavMeshGeometry& geometry )
            {
                const uint32   tileCountX = static_cast<uint32>( navMesh.getTileGrid()._tileCountX );
                vector<uint64> listHash( static_cast<size_t>( navMesh.getTileGrid().getTileCount() ) );
                // 본문은 바뀌지 않는 기하 · 격자를 읽고 제 타일의 칸에만 쓴다.
                EngineThreadAccess::parallelFor( span<uint64>( listHash ), ParallelSchedule::byCost(), [&navMesh, &geometry, tileCountX]( uint32 tileIndex, uint64& outHash )
                { outHash = geometry.computeRegionHash( navMesh.computeTileBakeRegion( static_cast<int32>( tileIndex % tileCountX ), static_cast<int32>( tileIndex / tileCountX ) ) ); } );
                return listHash;
            }

            static bool overlapsAnyCell( span<const StreamingCellBounds> listCellBounds, const AABB& region )
            {
                for ( const StreamingCellBounds& bounds : listCellBounds )
                {
                    const bool bOverlapsX = bounds._minX <= region._max._x && bounds._maxX >= region._min._x;
                    const bool bOverlapsZ = bounds._minZ <= region._max._z && bounds._maxZ >= region._min._z;
                    if ( bOverlapsX && bOverlapsZ )
                        return true;
                }
                return false;
            }

            /**
             * @brief 가상 이동에서 돌아왔거나 군중 에이전트가 메시 밖이면 @p start(절대)로 순간이동합니다.
             * @details 내려갔다 다시 오른 타일 위의 에이전트는 Detour 가 스스로 되살리지 않는다.
             */
            static void restoreOnNavMesh( INavCrowd& crowd, NavCrowdAgentID agentID, bool bWasVirtual, const float3& start )
            {
                NavCrowdAgentState state;
                const bool         bOffNavMesh = bWasVirtual == false && crowd.tryGetAgentState( agentID, state ) && state._bOnNavMesh == false;
                if ( bWasVirtual || bOffNavMesh )
                    crowd.teleportAgent( agentID, start );
            }
        };
    } // namespace

    /** @brief 타일 하나를 워커에서 다시 베이크하는 일입니다. 입력은 공유 사본이라 그 사이 게임 스레드가 새 입력을 만들어도 이 일은 옛 것을 끝까지 읽는다. */
    struct NavMeshState::TileBaker::Job
    {
        const INavMesh*                           _pNavMesh{ nullptr }; ///< 베이크 워커는 `bakeTile` 만 부른다. const 라 교체(`replaceTile`)는 부를 수 없다
        shared_ptr<const NavMeshGeometry>         _pGeometry;
        shared_ptr<const vector<NavConvexVolume>> _pVolume;
        NavTileData                               _result;
        TaskHandle                                _task; ///< 비어 있으면 인라인으로 이미 돌았다(`isCompleted()` 가 true). 기다림은 줄의 `_bakeTaskGroup` 로 한다.
        int32                                     _tileX{ 0 };
        int32                                     _tileZ{ 0 };
        bool                                      _bSucceeded{ false };

        void run()
        {
            _bSucceeded = _pNavMesh->bakeTile( *_pGeometry, _pVolume.get(), _tileX, _tileZ, _result );
        }
    };

    /**
     * @brief 기하 하나의 줄에 선 입력을 풀고 공간 색인을 지은 뒤, 타일 입력 해시와 옛 기하 견주기까지 하는 일입니다.
     * @details 끝날 때까지 이 일이 기하를 혼자 만진다 — 줄이 비어 있던 기하면 색인 칸만 쓰므로 그 사이 삼각형 · 경계를 읽어도 된다.
     */
    struct NavMeshState::TileBaker::IndexJob
    {
        const INavMesh*                   _pNavMesh{ nullptr }; ///< 격자와 타일 영역만 읽는다(마련한 뒤 바뀌지 않는다)
        shared_ptr<NavMeshGeometry>       _pGeometry;
        shared_ptr<const NavMeshGeometry> _pOldGeometry;      ///< 견줄 옛 기하. 없으면 모든 타일이 바뀐 것이다
        vector<uint64>                    _listTileInputHash; ///< `_bHashesTiles` 일 때 타일마다의 입력 해시(행 우선)
        vector<int2>                      _listChangedTile;   ///< `_bComparesTiles` 일 때 옛 기하와 입력이 다른 타일
        TaskHandle                        _task;              ///< 비어 있으면 인라인으로 이미 지었다
        float32                           _cellSize{ 0.0f };
        bool                              _bHashesTiles{ false };
        bool                              _bComparesTiles{ false }; ///< 결과를 `collectChangedTiles` 가 아직 거두지 않았다

        void run()
        {
            _pGeometry->resolveQueuedInputs();
            _pGeometry->rebuildSpatialIndex( _cellSize );
            if ( _bHashesTiles )
                _listTileInputHash = NavMeshStateInternal::computeTileInputHashes( *_pNavMesh, *_pGeometry );
            if ( _bComparesTiles == false )
                return;
            _listChangedTile = NavMeshStateInternal::collectTilesIf( _pNavMesh->getTileGrid(), [this]( const int2& tile )
            {
                const AABB region = _pNavMesh->computeTileBakeRegion( tile._x, tile._y );
                return _pOldGeometry == nullptr || _pOldGeometry->computeRegionHash( region ) != _pGeometry->computeRegionHash( region );
            } );
            _pOldGeometry.reset();
        }
    };

    NavMeshState::TileBaker::TileBaker( INavMesh& navMesh )
        : _pNavMesh{ &navMesh }
        , _pGeometry{}
        , _pIndexJob{}
        , _pVolume{}
        , _listDirtyTile{}
        , _uniqueDirtyTile{}
        , _listTileScratch{}
        , _listJob{}
        , _indexTaskGroup{}
        , _bakeTaskGroup{}
        , _bakeStats{}
        , _bHashesTiles{ SW_FALSE }
    {
    }

    NavMeshState::TileBaker::~TileBaker()
    {
        wait();
        waitForIndex();
    }

    void NavMeshState::TileBaker::setGeometry( shared_ptr<NavMeshGeometry> pGeometry )
    {
        launchIndex( std::move( pGeometry ), false );
    }

    void NavMeshState::TileBaker::replaceGeometry( shared_ptr<NavMeshGeometry> pGeometry )
    {
        launchIndex( std::move( pGeometry ), true );
    }

    void NavMeshState::TileBaker::launchIndex( shared_ptr<NavMeshGeometry> pGeometry, const bool bCompareTiles )
    {
        // 앞 색인 일을 놓는다. 그 일이 찾은 바뀐 타일은 먼저 거둔다 — 새 견주기는 앞 기하와의 차이만 안다.
        waitForIndex();
        (void)collectChangedTiles();
        _pIndexJob                  = make_unique<IndexJob>();
        _pIndexJob->_pNavMesh       = _pNavMesh;
        _pIndexJob->_pGeometry      = pGeometry;
        _pIndexJob->_pOldGeometry   = bCompareTiles ? _pGeometry : nullptr;
        _pIndexJob->_cellSize       = NavMeshGeometry::computeIndexCellSize( _pNavMesh->getTileGrid()._tileWorldSize );
        _pIndexJob->_bHashesTiles   = _bHashesTiles == SW_TRUE;
        _pIndexJob->_bComparesTiles = bCompareTiles;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            _pIndexJob->_task          = taskManager.emplaceTask( "NavGeometryIndex", SW_DELEGATE_METHOD( TaskDelegate, &IndexJob::run, _pIndexJob.get() ) );
        }
        if ( _pIndexJob->_task.isValid() )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            taskManager.addToTaskGroup( _indexTaskGroup, _pIndexJob->_task, "NavGeometryIndex" );
            // 줄에 선 입력(메시 정점)을 읽는 일이면 에셋 일 묶음도 그 끝을 기다린다 — 메시를 제자리에서 바꾸는 핫 리로드(`MeshCache`)가 그 묶음을 기다린다. 태스크는 묶음 하나에만 들므로 뒤에 빈 태스크를 잇는다.
            TaskHandle meshReadEnd;
            bool       bReadGuarded = true;
            if ( pGeometry->hasQueuedInputs() )
            {
                meshReadEnd  = taskManager.emplaceTask( "NavGeometryMeshRead", TaskDelegate{} );
                bReadGuarded = meshReadEnd.runAfter( _pIndexJob->_task );
            }
            if ( meshReadEnd.isValid() )
            {
                engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().addLoadTask( meshReadEnd );
                meshReadEnd.submit();
            }
            _pIndexJob->_task.submit();
            if ( bReadGuarded == false )
                waitForIndex(); // 잇지 못했다 — 읽기가 이 자리를 넘지 않게 한다
        }
        else
        {
            _pIndexJob->run();
        }
        _pGeometry = std::move( pGeometry );
    }

    bool NavMeshState::TileBaker::collectChangedTiles()
    {
        const bool bCompared = _pIndexJob != nullptr && _pIndexJob->_task.isCompleted() && _pIndexJob->_bComparesTiles;
        if ( bCompared == false )
            return false;
        for ( const int2& tile : _pIndexJob->_listChangedTile )
        {
            addTile( tile );
        }
        _pIndexJob->_listChangedTile.clear();
        _pIndexJob->_bComparesTiles = false;
        return true;
    }

    bool NavMeshState::TileBaker::isGeometryBusy() const
    {
        return _pIndexJob != nullptr && ( _pIndexJob->_task.isCompleted() == false || _pIndexJob->_bComparesTiles );
    }

    void NavMeshState::TileBaker::addTile( const int2& tile )
    {
        if ( _uniqueDirtyTile.insert( NavMeshStateInternal::makeTileKey( tile ) ).second )
            _listDirtyTile.push_back( tile );
    }

    void NavMeshState::TileBaker::addTilesOverlapping( const AABB& area )
    {
        _pNavMesh->collectTilesOverlapping( area, _listTileScratch );
        for ( const int2& tile : _listTileScratch )
        {
            addTile( tile );
        }
    }

    void NavMeshState::TileBaker::addTilesWithOtherInput( const NavMeshAssetEntry& entry )
    {
        const uint64                 emptyHash = NavMeshGeometry{}.computeRegionHash( AABB{} );
        const NavMeshGeometry* const pGeometry = findGeometry();
        const vector<int2>           listTile  = NavMeshStateInternal::collectTilesIf( _pNavMesh->getTileGrid(), [this, &entry, emptyHash, pGeometry]( const int2& tile )
        {
            const NavTileData* pCooked    = VectorUtil::findIf( entry._listTile, [&tile]( const NavTileData& cooked )
            { return cooked._tileX == tile._x && cooked._tileZ == tile._y; } );
            const uint64       cookedHash = pCooked != nullptr ? entry._listTileInputHash[static_cast<size_t>( pCooked - entry._listTile.data() )] : emptyHash;
            const uint64       inputHash  = pGeometry != nullptr ? pGeometry->computeRegionHash( _pNavMesh->computeTileBakeRegion( tile._x, tile._y ) ) : 0;
            return inputHash != cookedHash;
        } );
        for ( const int2& tile : listTile )
        {
            addTile( tile );
        }
    }

    void NavMeshState::TileBaker::addTileIfVolumeOverlaps( const int2& tile )
    {
        if ( _pVolume == nullptr )
            return;
        for ( const NavConvexVolume& volume : *_pVolume )
        {
            _pNavMesh->collectTilesOverlapping( volume.computeBounds(), _listTileScratch );
            const bool bOverlaps = ContainerUtil::containsIf( _listTileScratch, [&tile]( const int2& touched )
            { return touched._x == tile._x && touched._y == tile._y; } );
            if ( bOverlaps == false )
                continue;
            addTile( tile );
            return;
        }
    }

    bool NavMeshState::TileBaker::installTiles( const vector<NavTileData>& listTile )
    {
        const Stopwatch stopwatch;
        if ( NavMeshAsset::installTiles( *_pNavMesh, listTile ) == false )
            return false;
        _bakeStats                  = NavMeshBakeStats{};
        _bakeStats._milliseconds    = static_cast<float64>( stopwatch.getElapsed().toMicroseconds() ) / constant::time::kMicrosecondsPerMillisecond;
        _bakeStats._tileCount       = static_cast<uint32>( _pNavMesh->getTileGrid().getTileCount() );
        _bakeStats._filledTileCount = _pNavMesh->getLoadedTileCount();
        _bakeStats._polygonCount    = _pNavMesh->getPolygonCount();
        return true;
    }

    bool NavMeshState::TileBaker::bakeAllTiles( shared_ptr<NavMeshGeometry> pGeometry, vector<NavTileData>* pOutListTile )
    {
        // 공간 색인은 `NavMeshAsset::bakeAllTiles` 가 짓는다.
        waitForIndex();
        _pIndexJob           = nullptr;
        const bool bAllBaked = NavMeshAsset::bakeAllTiles( *_pNavMesh, *pGeometry, _pVolume.get(), &_bakeStats, pOutListTile );
        _pGeometry           = std::move( pGeometry );
        return bAllBaked;
    }

    void NavMeshState::TileBaker::launch( uint32 maxConcurrent )
    {
        const uint32 jobLimit = MathUtil::max( 1u, maxConcurrent );
        // 넘긴 타일을 빼며 남는 타일을 앞으로 당긴다(차례 유지) — 원소마다 지우면 뒤 원소를 매번 당긴다.
        size_t keptCount = 0;
        for ( const int2 tile : _listDirtyTile )
        {
            const bool bLaunch = _listJob.size() < jobLimit && isTileInFlight( tile ) == false;
            if ( bLaunch == false )
            {
                _listDirtyTile[keptCount] = tile;
                ++keptCount;
                continue;
            }
            (void)_uniqueDirtyTile.erase( NavMeshStateInternal::makeTileKey( tile ) );
            Job& job       = *_listJob.emplace_back( make_unique<Job>() );
            job._pNavMesh  = _pNavMesh;
            job._pGeometry = _pGeometry;
            job._pVolume   = _pVolume;
            job._tileX     = tile._x;
            job._tileZ     = tile._y;
            // 워커가 없으면(테스트 · 도구) 지금 베이크한다 — 끼우기는 그래도 다음 갱신이다.
            if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            {
                TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
                job._task                  = taskManager.emplaceTask( "NavTileBake", SW_DELEGATE_METHOD( TaskDelegate, &Job::run, &job ) );
                job._task.setPriority( Priority::Low ); // 여러 프레임에 걸쳐 굽는다 — 프레임 안의 합류가 집지 않는다(`TaskSubsystem::launchBackground`)
                // 색인을 읽는 굽기는 색인 뒤에 돈다. 잇지 못하면 여기서 기다린다.
                const bool bIndexOnWorker = _pIndexJob != nullptr && _pIndexJob->_task.isValid();
                if ( bIndexOnWorker && job._task.runAfter( _pIndexJob->_task ) == false )
                    waitForIndex();
                taskManager.addToTaskGroup( _bakeTaskGroup, job._task, "NavTileBake" );
                job._task.submit();
            }
            else
            {
                job.run();
            }
        }
        _listDirtyTile.erase( _listDirtyTile.begin() + static_cast<ptrdiff_t>( keptCount ), _listDirtyTile.end() );
    }

    uint32 NavMeshState::TileBaker::applyFinished( const StreamTileSet& streamTiles, const NavMeshWriteAccess& /*access*/, uint32& inoutInstallBudget )
    {
        uint32 replacedCount = 0;
        for ( size_t jobIndex = 0; jobIndex < _listJob.size(); )
        {
            const Job& job = *_listJob[jobIndex];
            // 내린 구역의 타일은 되살리지 않는다 — 다시 올릴 때 쿠킹본 타일을 끼우고 그 자리의 장애물로 다시 베이크한다. 상한이 찼어도 버린다(남기면 다시 오른 타일을 옛 결과로 덮는다).
            const optional<AsyncLoadState> streamState  = streamTiles.findTileState( job._tileX, job._tileZ );
            const bool                     bStreamedOut = streamState.has_value() && *streamState != AsyncLoadState::Ready;
            const bool                     bNoBudget    = bStreamedOut == false && inoutInstallBudget == 0;
            if ( job._task.isCompleted() == false || bNoBudget )
            {
                ++jobIndex;
                continue;
            }
            const bool bCanReplace = bStreamedOut == false && job._bSucceeded;
            if ( bCanReplace )
                --inoutInstallBudget;
            if ( bCanReplace && _pNavMesh->replaceTile( job._result ) )
                ++replacedCount;
            else if ( bStreamedOut == false )
                SW_LOG_WARNING_ID( "NavMeshState.TileRebakeFailed", "Navmesh '%#' tile (%#, %#) failed to rebake", _pNavMesh->getAgentType()._name.c_str(), job._tileX, job._tileZ );
            VectorUtil::removeAtSwap( _listJob, jobIndex );
        }
        return replacedCount;
    }

    void NavMeshState::TileBaker::wait() const
    {
        for ( const unique_ptr<Job>& pJob : _listJob )
        {
            if ( pJob->_task.isCompleted() )
                continue;
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _bakeTaskGroup, "NavMeshState" );
            break;
        }
        if ( _pIndexJob != nullptr && _pIndexJob->_bComparesTiles )
            waitForIndex();
    }

    void NavMeshState::TileBaker::waitForIndex() const
    {
        if ( _pIndexJob != nullptr && _pIndexJob->_task.isCompleted() == false )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().joinTaskGroup( _indexTaskGroup, "NavMeshState" );
    }

    const NavMeshGeometry* NavMeshState::TileBaker::findGeometry() const
    {
        waitForIndex();
        return _pGeometry.get();
    }

    uint64 NavMeshState::TileBaker::getTileInputHash( const int2& tile ) const
    {
        waitForIndex();
        if ( _pIndexJob == nullptr )
            return 0;
        const size_t tileIndex = static_cast<size_t>( tile._y ) * static_cast<size_t>( _pNavMesh->getTileGrid()._tileCountX ) + static_cast<size_t>( tile._x );
        SW_ASSERT( tileIndex < _pIndexJob->_listTileInputHash.size() );
        return _pIndexJob->_listTileInputHash[tileIndex];
    }

    uint32 NavMeshState::TileBaker::getPendingCount() const
    {
        const uint32 compareCount = _pIndexJob != nullptr && _pIndexJob->_bComparesTiles ? 1u : 0u;
        return static_cast<uint32>( _listDirtyTile.size() + _listJob.size() ) + compareCount;
    }

    bool NavMeshState::TileBaker::isTileInFlight( const int2& tile ) const
    {
        return ContainerUtil::containsIf( _listJob, [&tile]( const unique_ptr<Job>& pJob )
        { return pJob->_tileX == tile._x && pJob->_tileZ == tile._y; } );
    }

    /**
     * @brief 쿠킹본 타일 하나의 자리 · 구간 · 단계입니다.
     * @details 읽기는 IO 스레드가 하고 결과(`Read`)는 완료 콜백이 쥔 사본과 나눈다 — 취소하면 이쪽만 놓는다. 요청 핸들은 결과와 따로 든다(완료 콜백이 결과를 쥐어 고리가 되지 않게).
     */
    struct NavMeshState::StreamTileSet::Tile
    {
        /** @brief 워커가 채우는 읽기 결과(쿠킹본 타일 바이트)입니다. */
        using Read = AsyncLoadResult<vector<uint8>>;
        int32                _tileX{ 0 };
        int32                _tileZ{ 0 };
        ByteRange            _range{ 0, 0 };
        const vector<uint8>* _pMemoryBytes{ nullptr }; ///< 메모리 쿠킹본(테스트 · 도구 — `SceneNavigationSubsystem::setCookedAsset`)의 바이트. 있으면 읽지 않고 끼운다
        uint64               _cookedInputHash{ 0 };    ///< 쿠킹 때 이 타일 영역의 입력 해시(0 이면 모른다)
        uint64               _geometryHash{ 0 };       ///< 지금 이 타일이 바탕으로 삼은 입력의 영역 해시(`NavMeshGeometry::computeRegionHash`). 셀이 오르내리면 다시 잰다
        shared_ptr<Read>     _pRead;
        AsyncReadHandle      _readHandle;
        AsyncLoadState       _state{ AsyncLoadState::Idle };
    };

    NavMeshState::StreamTileSet::StreamTileSet( INavMesh& navMesh )
        : _pNavMesh{ &navMesh }
        , _listTile{}
        , _listPendingBounds{}
        , _clusterGraph{}
        , _pAsset{}
        , _assetPath{}
    {
    }

    NavMeshState::StreamTileSet::~StreamTileSet() = default;

    void NavMeshState::StreamTileSet::install( shared_ptr<const NavMeshAsset> pAsset, const NavMeshAssetEntry& entry, string_view assetPath )
    {
        _listTile.clear();
        // 걸을 곳이 있는 타일만 자리를 둔다 — 빈 타일은 끼울 것이 없다.
        for ( size_t tileIndex = 0; tileIndex < entry._listTile.size(); ++tileIndex )
        {
            const NavTileData& cooked    = entry._listTile[tileIndex];
            const ByteRange&   range     = entry._listTileRange.size() == entry._listTile.size() ? entry._listTileRange[tileIndex] : ByteRange{ 0, cooked._bytes.size() };
            const bool         bWalkable = pAsset->hasTileBytes() ? cooked._bytes.empty() == false : range._size != 0;
            if ( bWalkable == false )
                continue;
            Tile tile{};
            tile._tileX           = cooked._tileX;
            tile._tileZ           = cooked._tileZ;
            tile._range           = range;
            tile._pMemoryBytes    = pAsset->hasTileBytes() ? &cooked._bytes : nullptr;
            tile._cookedInputHash = tileIndex < entry._listTileInputHash.size() ? entry._listTileInputHash[tileIndex] : 0; // 0 — 모른다(그 타일은 다시 굽는다)
            _listTile.push_back( std::move( tile ) );
        }
        // (Z, X) 순 — 타일 자리 찾기(`findTileState`)가 이분 찾기다. 장애물 캐시의 묶음 순서는 쿠킹본이 약속하지 않는다.
        VectorUtil::sort( _listTile, []( const Tile& lhs, const Tile& rhs )
        {
            return lhs._tileZ != rhs._tileZ ? lhs._tileZ < rhs._tileZ : lhs._tileX < rhs._tileX;
        } );
        _clusterGraph = entry._clusterGraph;
        _pAsset       = std::move( pAsset );
        _assetPath    = string{ assetPath };
    }

    void NavMeshState::StreamTileSet::addChangedBounds( span<const StreamingCellBounds> listChangedBounds )
    {
        _listPendingBounds.insert( _listPendingBounds.end(), listChangedBounds.begin(), listChangedBounds.end() );
    }

    bool NavMeshState::StreamTileSet::hasPendingBounds() const
    {
        return _listPendingBounds.empty() == false;
    }

    void NavMeshState::StreamTileSet::update( const SceneStreamingSubsystem& streaming, const WorldOrigin& worldOrigin, TileBaker& tileBaker, const NavMeshWriteAccess& /*access*/,
                                              uint32& inoutInstallBudget )
    {
        const SceneStreamingSubsystem::Grid& cellGrid         = streaming.getHostGrid();
        const span<const StreamingSource>    listSource       = cellGrid.getActiveSources();
        const float32                        unloadMargin     = cellGrid.getUnloadMargin();
        const bool                           bFinishEachFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        const NavTileGrid&                   grid             = _pNavMesh->getTileGrid();
        for ( Tile& tile : _listTile )
        {
            // 타일의 XZ 사각형과 원점 사이 거리를 원점마다 그 반경과 잰다 — 셀과 같은 재기(`StreamingCellGrid::computeCellDistanceSquared` · 원점 반경)다.
            const AABB tileBounds = grid.computeTileBounds( tile._tileX, tile._tileZ, 0.0f, 0.0f );
            bool       bInLoad    = false;
            bool       bInKeep    = false; // 어느 원점이든 (반경 + 여유) 안이면 내리지 않는다
            for ( const StreamingSource& source : listSource )
            {
                const float32 dx              = MathUtil::max( MathUtil::max( tileBounds._min._x - source._position._x, 0.0f ), source._position._x - tileBounds._max._x );
                const float32 dz              = MathUtil::max( MathUtil::max( tileBounds._min._z - source._position._z, 0.0f ), source._position._z - tileBounds._max._z );
                const float32 distanceSquared = dx * dx + dz * dz;
                const float32 keepRadius      = source._loadingRadius + unloadMargin;
                bInLoad                       = bInLoad || distanceSquared <= source._loadingRadius * source._loadingRadius;
                bInKeep                       = bInKeep || distanceSquared <= keepRadius * keepRadius;
            }
            if ( bInKeep == false )
            {
                // 실패한 타일도 `Idle` 로 돌린다. 남겨 두면 반경에 다시 들어와도 `Idle && bInLoad` 에 걸리지 않아 그 세션 내내 다시 읽지 않는다.
                // 끼우기가 실패하면 옛 타일이 남아 있을 수 있어(`INavMesh::replaceTile`) 실패한 자리도 뺀다.
                if ( tile._state != AsyncLoadState::Idle )
                    unload( tile );
                continue;
            }
            const int2 tileCoord{ tile._tileX, tile._tileZ };
            const AABB region    = _pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ );
            const bool bLoadIdle = tile._state == AsyncLoadState::Idle && bInLoad;
            // 오르내린 셀이 이 타일 영역에 닿았다 — 입력이 바뀌었으면 다시 정한다(같으면 그대로 둔다).
            const bool bMayHaveChanged = tile._state == AsyncLoadState::Ready && NavMeshStateInternal::overlapsAnyCell( _listPendingBounds, region );
            const bool bInputChanged   = bMayHaveChanged && tileBaker.getTileInputHash( tileCoord ) != tile._geometryHash;
            if ( bLoadIdle || bInputChanged )
            {
                // IO 우선순위는 그 자리 셀의 우선순위다(셀 읽기와 같은 값). 타일은 절대, 묻는 자리는 로컬이다.
                resolveInput( tile, tileBaker.getTileInputHash( tileCoord ), cellGrid.computePriorityAt( worldOrigin.toLocal( region.getCenter() ) ), tileBaker );
            }
            if ( tile._state != AsyncLoadState::Pending )
                continue;
            if ( bFinishEachFrame && tile._readHandle.isValid() )
                tile._readHandle.wait();
            installRead( tile, tileBaker, inoutInstallBudget );
        }
        _listPendingBounds.clear();
    }

    bool NavMeshState::StreamTileSet::startRead( Tile& inoutTile, Priority priority ) const
    {
        const shared_ptr<Tile::Read> pRead = make_shared<Tile::Read>();
        if ( inoutTile._pMemoryBytes != nullptr )
        {
            pRead->getValueToFill() = *inoutTile._pMemoryBytes;
            pRead->publish( AsyncLoadState::Ready );
            inoutTile._pRead = pRead;
            return true;
        }
        inoutTile._readHandle = AssetIO::readBinaryAssetAsync( AssetID{ _assetPath }, inoutTile._range, priority, SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [pRead]( bool bSuccess, vector<uint8>& bytes )
        {
            if ( bSuccess )
                pRead->getValueToFill().swap( bytes );
            pRead->publish( bSuccess ? AsyncLoadState::Ready : AsyncLoadState::Failed );
        } ) );
        if ( inoutTile._readHandle.isValid() == false )
        {
            SW_LOG_ERROR_ID( "NavMeshState.TileReadNotStarted", "Navmesh '%#' could not start reading tile (%#, %#) from '%#' - it stays out", _pNavMesh->getAgentType()._name.c_str(), inoutTile._tileX,
                             inoutTile._tileZ, _assetPath.c_str() );
            return false;
        }
        inoutTile._pRead = pRead;
        return true;
    }

    void NavMeshState::StreamTileSet::resolveInput( Tile& inoutTile, uint64 inputHash, Priority priority, TileBaker& tileBaker ) const
    {
        inoutTile._geometryHash = inputHash;
        if ( inoutTile._cookedInputHash != 0 && inputHash == inoutTile._cookedInputHash )
        {
            inoutTile._state = startRead( inoutTile, priority ) ? AsyncLoadState::Pending : AsyncLoadState::Failed;
            return;
        }
        inoutTile._state = AsyncLoadState::Ready; // 자리는 끼운 것으로 친다 — 다시 베이크 결과를 받는다
        tileBaker.addTile( int2{ inoutTile._tileX, inoutTile._tileZ } );
    }

    void NavMeshState::StreamTileSet::installRead( Tile& inoutTile, TileBaker& tileBaker, uint32& inoutInstallBudget ) const
    {
        const AsyncLoadState readState = inoutTile._pRead->getState();
        if ( readState == AsyncLoadState::Pending || inoutInstallBudget == 0 )
            return;
        --inoutInstallBudget;
        NavTileData tileData{};
        tileData._tileX = inoutTile._tileX;
        tileData._tileZ = inoutTile._tileZ;
        tileData._bytes = std::move( inoutTile._pRead->getValue() );
        inoutTile._pRead.reset();
        inoutTile._readHandle = AsyncReadHandle{};
        if ( readState != AsyncLoadState::Ready || _pNavMesh->replaceTile( tileData ) == false )
        {
            SW_LOG_ERROR_ID( "NavMeshState.TileStreamFailed", "Navmesh '%#' could not stream in tile (%#, %#) - it stays out", _pNavMesh->getAgentType()._name.c_str(), inoutTile._tileX, inoutTile._tileZ );
            inoutTile._state = AsyncLoadState::Failed;
            return;
        }
        inoutTile._state = AsyncLoadState::Ready;
        const int2 tileCoord{ inoutTile._tileX, inoutTile._tileZ };
        // 읽는 동안 입력이 바뀌었으면 그 변화는 이미 소비돼 다시 오지 않는다 — 끼운 뒤 지금 기하와 견줘 다시 굽는다.
        const uint64 installedHash = tileBaker.getTileInputHash( tileCoord );
        if ( installedHash != inoutTile._geometryHash )
        {
            inoutTile._geometryHash = installedHash;
            tileBaker.addTile( tileCoord );
        }
        // 쿠킹본에는 장애물이 없다 — 끼운 타일에 닿는 장애물이 있으면 그 타일을 다시 베이크한다(쿠킹본을 처음 끼울 때와 같다).
        tileBaker.addTileIfVolumeOverlaps( tileCoord );
    }

    void NavMeshState::StreamTileSet::unload( Tile& inoutTile ) const
    {
        if ( inoutTile._state == AsyncLoadState::Pending )
            (void)inoutTile._readHandle.cancel(); // 결과는 완료 콜백이 쥔 사본과 함께 사라진다
        inoutTile._pRead.reset();
        inoutTile._readHandle = AsyncReadHandle{};
        // 바이트가 빈 타일은 그 자리를 뺀다(`dtNavMesh::removeTile`) — 그 구역의 질의 · 군중은 "경로 없음" 이 된다. 끼운 적 없는 자리면 할 일이 없다.
        NavTileData removal{};
        removal._tileX = inoutTile._tileX;
        removal._tileZ = inoutTile._tileZ;
        if ( _pNavMesh->replaceTile( removal ) == false )
            SW_LOG_ERROR_ID( "NavMeshState.TileNotUnloaded", "Navmesh '%#' could not unload tile (%#, %#) - the old tile stays in the navmesh", _pNavMesh->getAgentType()._name.c_str(), inoutTile._tileX, inoutTile._tileZ );
        inoutTile._geometryHash = 0;
        inoutTile._state        = AsyncLoadState::Idle;
    }

    NavPathStatus NavMeshState::StreamTileSet::findPath( const float3& start, const float3& end, const float3& searchExtent, const NavQueryFilter& filter, NavPath& outPath ) const
    {
        outPath._listCoarsePoint.clear();
        RoutePlan route;
        if ( tryPlanRoute( start, end, route ) == false || route.isLoadedToGoal() )
            return _pNavMesh->findPath( start, end, searchExtent, filter, outPath );
        if ( route._bStartLoaded == false )
        {
            // 시작 타일이 내려가 있다 — 세밀 경로 없이 대략 점만 낸다(가상 이동의 길).
            outPath = NavPath{};
            outPath._listPoint.push_back( start );
            outPath._status = NavPathStatus::Partial;
            collectCoarsePoints( route, 1, end, outPath._listCoarsePoint );
            return outPath._status;
        }
        const float3 target = computeFrontierTarget( route, end, searchExtent, filter );
        if ( _pNavMesh->findPath( start, target, searchExtent, filter, outPath ) == NavPathStatus::Failed )
            return NavPathStatus::Failed;
        outPath._status = NavPathStatus::Partial;
        collectCoarsePoints( route, route._frontier + 1, end, outPath._listCoarsePoint );
        return outPath._status;
    }

    bool NavMeshState::StreamTileSet::tryPlanRoute( const float3& start, const float3& end, RoutePlan& outPlan ) const
    {
        outPlan = RoutePlan{};
        if ( usesRoutes() == false )
            return false;
        const uint32 startCluster      = findNearbyCluster( start );
        const uint32 goalCluster       = findNearbyCluster( end );
        const bool   bBothClusterFound = startCluster != NavClusterGraph::kNoCluster && goalCluster != NavClusterGraph::kNoCluster;
        if ( bBothClusterFound == false || _clusterGraph.tryGetRoute( startCluster, goalCluster, outPlan._listCluster ) == false )
            return false;
        outPlan._bStartLoaded = isPositionLoaded( start );
        if ( outPlan._bStartLoaded == false )
            return true;
        // 시작 클러스터부터 타일이 이어 오른 데까지가 세밀 경로의 몫이다.
        const vector<NavClusterGraph::Cluster>& listCluster = _clusterGraph.getClusterList();
        for ( uint32 routeIndex = 0; routeIndex < outPlan._listCluster.size(); ++routeIndex )
        {
            const NavClusterGraph::Cluster& cluster = listCluster[outPlan._listCluster[routeIndex]];
            if ( isTileLoaded( cluster._tileX, cluster._tileZ ) == false )
                break;
            outPlan._frontier = routeIndex;
        }
        return true;
    }

    float3 NavMeshState::StreamTileSet::computeFrontierTarget( const RoutePlan& route, const float3& end, const float3& searchExtent, const NavQueryFilter& filter ) const
    {
        using Internal = NavMeshStateInternal;
        if ( route.isLoadedToGoal() )
            return end;
        const vector<NavClusterGraph::Cluster>& listCluster = _clusterGraph.getClusterList();
        const NavClusterGraph::Cluster&         frontier    = listCluster[route._listCluster[route._frontier]];
        const NavClusterGraph::Cluster&         next        = listCluster[route._listCluster[route._frontier + 1]];
        // 앞선 중심에서 다음 중심으로 가는 선이 앞선 타일을 나가는 자리(조금 안쪽)다.
        const AABB   bounds = _pNavMesh->getTileGrid().computeTileBounds( frontier._tileX, frontier._tileZ, 0.0f, 0.0f );
        const float3 delta  = next._center - frontier._center;
        float32      exit   = 1.0f;
        if ( delta._x > MathUtil::kLooseEpsilon )
            exit = MathUtil::min( exit, ( bounds._max._x - Internal::kFrontierInset - frontier._center._x ) / delta._x );
        else if ( delta._x < -MathUtil::kLooseEpsilon )
            exit = MathUtil::min( exit, ( bounds._min._x + Internal::kFrontierInset - frontier._center._x ) / delta._x );
        if ( delta._z > MathUtil::kLooseEpsilon )
            exit = MathUtil::min( exit, ( bounds._max._z - Internal::kFrontierInset - frontier._center._z ) / delta._z );
        else if ( delta._z < -MathUtil::kLooseEpsilon )
            exit = MathUtil::min( exit, ( bounds._min._z + Internal::kFrontierInset - frontier._center._z ) / delta._z );
        const float3 wanted = frontier._center + delta * MathUtil::clamp( exit, 0.0f, 1.0f );
        NavLocation  location{};
        if ( _pNavMesh->tryGetNearestPoint( wanted, searchExtent * Internal::kSnapExtentScale, filter, location ) )
            return location._position;
        return frontier._center;
    }

    void NavMeshState::StreamTileSet::collectCoarsePoints( const RoutePlan& route, uint32 firstIndex, const float3& end, vector<float3>& outListPoint ) const
    {
        outListPoint.clear();
        const vector<NavClusterGraph::Cluster>& listCluster = _clusterGraph.getClusterList();
        // 마지막 클러스터의 중심은 넣지 않는다 — 목적지가 그 덩어리 안이다.
        for ( size_t routeIndex = firstIndex; routeIndex + 1 < route._listCluster.size(); ++routeIndex )
        {
            outListPoint.push_back( listCluster[route._listCluster[routeIndex]]._center );
        }
        outListPoint.push_back( end );
    }

    bool NavMeshState::StreamTileSet::isEmpty() const
    {
        return _listTile.empty();
    }

    bool NavMeshState::StreamTileSet::isPositionLoaded( const float3& position ) const
    {
        if ( isEmpty() )
            return true;
        const int2 tile = NavMeshStateInternal::computeTile( _pNavMesh->getTileGrid(), position );
        return isTileLoaded( tile._x, tile._y );
    }

    optional<AsyncLoadState> NavMeshState::StreamTileSet::findTileState( int32 tileX, int32 tileZ ) const
    {
        const auto found = std::lower_bound( _listTile.begin(), _listTile.end(), int2{ tileX, tileZ }, []( const Tile& tile, const int2& key )
        {
            return tile._tileZ != key._y ? tile._tileZ < key._y : tile._tileX < key._x;
        } );
        if ( found == _listTile.end() )
            return nullopt;
        const bool bSameTile = found->_tileX == tileX && found->_tileZ == tileZ;
        return bSameTile ? optional<AsyncLoadState>{ found->_state } : nullopt;
    }

    uint32 NavMeshState::StreamTileSet::getTileCount() const
    {
        return static_cast<uint32>( _listTile.size() );
    }

    uint32 NavMeshState::StreamTileSet::countTiles( AsyncLoadState state ) const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _listTile, [state]( const Tile& tile )
        { return tile._state == state; } ) );
    }

    bool NavMeshState::StreamTileSet::isTileLoaded( int32 tileX, int32 tileZ ) const
    {
        return findTileState( tileX, tileZ ) == AsyncLoadState::Ready;
    }

    uint32 NavMeshState::StreamTileSet::findNearbyCluster( const float3& position ) const
    {
        const int2   tile  = NavMeshStateInternal::computeTile( _pNavMesh->getTileGrid(), position );
        const uint32 found = _clusterGraph.findCluster( tile._x, tile._y, position );
        if ( found != NavClusterGraph::kNoCluster )
            return found;
        uint32  best         = NavClusterGraph::kNoCluster;
        float32 bestDistance = MathUtil::kMaxFloat;
        for ( int32 offsetZ = -1; offsetZ <= 1; ++offsetZ )
        {
            for ( int32 offsetX = -1; offsetX <= 1; ++offsetX )
            {
                const uint32 neighbour = _clusterGraph.findCluster( tile._x + offsetX, tile._y + offsetZ, position );
                if ( neighbour == NavClusterGraph::kNoCluster )
                    continue;
                const float32 distanceSquared = float3::getDistanceSquared( _clusterGraph.getClusterList()[neighbour]._center, position );
                if ( distanceSquared < bestDistance )
                {
                    bestDistance = distanceSquared;
                    best         = neighbour;
                }
            }
        }
        return best;
    }

    bool NavMeshState::ObstacleCache::isUsed() const
    {
        return _pNavMesh->getObstacleMode() == NavObstacleMode::TileCache;
    }

    void NavMeshState::ObstacleCache::add( const NavMeshObstacleComponent& obstacle )
    {
        NavCacheObstacleDesc desc;
        if ( isUsed() == false || obstacle.tryMakeCacheObstacle( desc ) == false )
            return;
        const NavObstacleRef ref = _pNavMesh->addCacheObstacle( desc );
        if ( ref != 0 )
            _listEntry.push_back( Entry{ &obstacle, ref } );
    }

    void NavMeshState::ObstacleCache::remove( const NavMeshObstacleComponent& obstacle )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&Entry::_pObstacle>( _listEntry, &obstacle );
        if ( index.has_value() == false )
            return;
        _pNavMesh->removeCacheObstacle( _listEntry[*index]._ref );
        VectorUtil::removeAtSwap( _listEntry, *index );
    }

    void NavMeshState::ObstacleCache::update( float32 deltaSeconds, const NavMeshWriteAccess& /*access*/ )
    {
        if ( isUsed() )
            (void)_pNavMesh->updateCacheObstacles( deltaSeconds ); // 다시 지었으면 내비메시 번호가 오른다 — 경로 캐시가 그것을 본다
    }

    void NavMeshState::ObstacleCache::finish( const NavMeshWriteAccess& /*access*/ )
    {
        if ( isUsed() == false )
            return;
        // Detour 는 갱신마다 타일 하나를 짓고 줄이 빌 때까지 새 요청을 받지 않는다. 그래서 쌓인 타일 한 바퀴, 그동안 기다린 요청 한 바퀴로 끝나고 한 바퀴는 타일 자리 × 층 수를 넘지 않는다.
        const int32 maxBuildCount = _pNavMesh->getTileGrid().getTileCount() * static_cast<int32>( NavigationConstant::kMaxCacheLayerCount ) * 2 + 1;
        int32       buildCount    = 0;
        while ( buildCount < maxBuildCount && _pNavMesh->updateCacheObstacles( 0.0f ) )
        {
            ++buildCount;
        }
    }

    NavMeshState::NavMeshState( const NavAgentTypeDef& agentType, const NavMeshSurfaceComponent* pSurface, const NavQueryFilter& filter )
        : _agentType{ agentType._name }
        , _pSurface{ pSurface }
        , _pNavMesh{ NavMeshBackend::createNavMesh() }
        , _pCrowd{}
        , _tileBaker{ *_pNavMesh }
        , _streamTiles{ *_pNavMesh }
        , _obstacleCache{ *_pNavMesh }
        , _filter{ filter }
        , _bounds{}
        , _searchExtent{}
        , _crowdDeltaTime{ 0.0f }
        , _bFromCooked{ SW_FALSE }
        , _routeReplanCount{ 0 }
    {
        const float32 reach = MathUtil::max( 1.0f, agentType._radius * NavMeshStateInternal::kSearchReachRadiusScale );
        _searchExtent       = float3{ reach, MathUtil::max( 1.0f, agentType._height ), reach };
    }

    NavMeshState::~NavMeshState() = default;

    bool NavMeshState::initializeGrid( const NavAgentTypeDef& agentType, const NavMeshSettings& settings, const AABB& bounds )
    {
        _bounds = bounds;
        return _pNavMesh->initialize( agentType, settings, bounds );
    }

    bool NavMeshState::installCooked( const NavAgentTypeDef& agentType, const NavMeshSettings& settings, shared_ptr<const NavMeshAsset> pAsset, const NavMeshAssetEntry& entry, string_view assetPath, bool bStreamTiles )
    {
        if ( initializeGrid( agentType, settings, entry._bounds ) == false )
            return false;
        if ( bStreamTiles )
        {
            _streamTiles.install( std::move( pAsset ), entry, assetPath );
            _tileBaker.enableTileInputHashes();
        }
        else if ( _tileBaker.installTiles( entry._listTile ) == false )
        {
            return false;
        }
        _bFromCooked = SW_TRUE;
        return true;
    }

    void NavMeshState::setCrowd( unique_ptr<INavCrowd> pCrowd )
    {
        _pCrowd = std::move( pCrowd );
        if ( _pCrowd != nullptr )
            _pCrowd->setQueryFilter( _filter );
    }

    void NavMeshState::setFilter( const NavQueryFilter& filter )
    {
        _filter = filter;
        if ( _pCrowd != nullptr )
            _pCrowd->setQueryFilter( _filter );
    }

    void NavMeshState::clearSurface( const NavMeshSurfaceComponent& surface )
    {
        if ( _pSurface == &surface )
            _pSurface = nullptr;
    }

    void NavMeshState::syncAgent( NavMeshAgentComponent& agent )
    {
        GameObject&                   owner           = agent.getOwner();
        CharacterControllerComponent* pController     = agent.findDrivenController();
        SceneComponent*               pScene          = agent.findOwnerScene();
        const float3                  currentPosition = pController != nullptr ? pController->getWorldPosition() : ( pScene != nullptr ? pScene->getWorldPosition() : agent._agentPosition );
        INavCrowd&                    crowd           = *_pCrowd;
        const WorldOrigin&            origin          = agent.getWorldOrigin(); // 에이전트는 로컬, 군중은 절대 자리다
        const bool                    bJoining        = agent._crowdAgentID == NavCrowdAgentID{};
        const float3                  bodyScale       = agent.computeBodyScale();
        NavExternalMove               outsideMove     = NavExternalMove::None; // 막 넣은 에이전트는 그 자리 그대로다
        if ( bJoining )
        {
            if ( agent._driveMode == NavAgentDriveMode::CharacterController && pController == nullptr )
                SW_LOG_WARNING_ID( "NavMeshState.AgentHasNoController", "NavMesh agent '%#' drives a character controller but the object has none - it does not move", owner.getName().c_str() );
            const NavCrowdAgentParams params = agent.makeCrowdParams( _pNavMesh->getAgentType() );
            // 키 복원이면 기록 쪽 슬롯에 넣는다(`INavCrowd::addAgent`). 슬롯을 다른 에이전트가 차지했으면 대신 넣지 않고 오류로 알린다.
            const NavCrowdAgentID savedSlot = agent._pendingCrowdSlot;
            agent._crowdAgentID             = crowd.addAgent( origin.toAbsolute( currentPosition ), params, savedSlot );
            agent._pendingCrowdSlot         = NavCrowdAgentID{};
            if ( agent._crowdAgentID == NavCrowdAgentID{} && savedSlot != NavCrowdAgentID{} )
            {
                SW_LOG_ERROR_ID( "NavMeshState.CrowdSlotTaken", "내비메시 에이전트 '%#': 리플레이 키의 군중 슬롯 %# 에 넣지 못했다(다른 에이전트가 차지했다) - 움직이지 않는다", owner.getName().c_str(), savedSlot.getValue() );
                agent._moveStatus = NavMoveStatus::Failed;
                return;
            }
            if ( agent._crowdAgentID == NavCrowdAgentID{} )
            {
                SW_LOG_WARNING_ID( "NavMeshState.CrowdFull", "Navmesh '%#' crowd is full (%# agents) - '%#' does not move", _agentType.c_str(), crowd.getMaxAgentCount(), owner.getName().c_str() );
                agent._moveStatus = NavMoveStatus::Failed;
                return;
            }
            agent._pNavMeshState   = this;
            agent._writtenPosition = currentPosition;
            agent._bHasWritten     = SW_TRUE;
            if ( pScene != nullptr )
                (void)agent._teleport.consume( *pScene ); // 들어오기 전의 순간이동은 이미 이 자리다
            // 키 복원 뒤 이 갱신 앞에 건 목적지(AI 의 새 요청)다. 키의 상태를 입은 뒤에도 요청해야 한다 — 기록 쪽은 같은 틱에 요청했다.
            const uint8 requestedSinceRestore = agent._bDestinationDirty;
            agent._bDestinationDirty          = agent._bHasDestination;
            agent._bParamsDirty               = SW_FALSE;
            agent._crowdScale                 = bodyScale;
            if ( agent._pendingCrowdState.empty() == false )
            {
                // 키 복원 — 통로 · 속도 · 목표 요청을 기록 그대로 잇는다. 목적지를 다시 요청하면 경로를 처음부터 다시 찾아 기록과 갈린다.
                vector<uint8> bytes;
                bytes.swap( agent._pendingCrowdState );
                if ( crowd.readAgentState( agent._crowdAgentID, bytes ) )
                {
                    agent._bDestinationDirty = requestedSinceRestore;
                    agent._routeRevision     = _pNavMesh->getRevision(); // 기록의 먼 경로를 잇는다 — 판 번호 차이로 다시 계획하지 않는다
                    // 기록에서 이 갱신은 이미 든 에이전트의 갈래를 탔다 — `Transform` 은 키가 실은 바깥 이동을, 다른 방식은 바깥이 옮긴 자리를 받는다.
                    outsideMove = agent._driveMode == NavAgentDriveMode::Transform ? agent._pendingOutsideMove : NavExternalMove::Push;
                    if ( pScene != nullptr )
                        agent._writtenTransformVersion = pScene->getWorldTransformVersion();
                }
                else
                {
                    SW_LOG_ERROR_ID( "NavMeshState.CrowdStateRejected", "NavMesh agent '%#': the crowd state of the replay key does not fit this navmesh - the path is found again from the destination",
                                     owner.getName().c_str() );
                }
            }
        }
        else if ( agent._driveMode != NavAgentDriveMode::Transform )
        {
            outsideMove = NavExternalMove::Push; // 컨트롤러 · 폰 이동이 옮긴 자리(SteerOnly 는 군중이 낸 속도를 조종자가 의도로 바꿔 폰이 걸었다)
        }
        else
        {
            outsideMove = agent.classifyExternalMove( agent._teleport );
        }
        // 군중에 들기 전에 건 순간이동(풀에서 꺼낸 직후)도 여기서 한다.
        if ( agent._bWarpPending == SW_TRUE )
        {
            crowd.teleportAgent( agent._crowdAgentID, origin.toAbsolute( agent._pendingWarp ) );
            if ( pController == nullptr && pScene != nullptr )
                pScene->teleportTo( agent._pendingWarp ); // 걸어간 길이 아니다 — 몸 · 칼 궤적 · 화면 속도가 사이를 쓸지 않는다
            else if ( pController != nullptr )
                pController->teleportTo( agent._pendingWarp );
            if ( pScene != nullptr )
                (void)agent._teleport.consume( *pScene ); // 스스로 한 순간이동이다
            agent._writtenPosition   = agent._pendingWarp;
            agent._bDestinationDirty = agent._bHasDestination;
            agent.clearRoute(); // 새 자리에서 다시 계획한다(가상 이동도 끝난다)
        }
        else if ( outsideMove == NavExternalMove::Push )
        {
            crowd.syncAgentPosition( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
        }
        else if ( outsideMove == NavExternalMove::Teleport )
        {
            crowd.teleportAgent( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
            agent._bDestinationDirty = agent._bHasDestination;
            agent.clearRoute();
        }
        agent._bWarpPending = SW_FALSE;
        if ( agent._bParamsDirty == SW_TRUE || agent._crowdScale != bodyScale )
        {
            crowd.updateAgentParams( agent._crowdAgentID, agent.makeCrowdParams( _pNavMesh->getAgentType() ) );
            agent._bParamsDirty = SW_FALSE;
            agent._crowdScale   = bodyScale;
        }
        // 스트리밍 월드의 먼 경로 — 타일이 오르내렸거나 가상 이동이 오른 타일에 들었으면 다시 계획한다.
        refreshAgentRoute( agent, currentPosition );
        if ( agent._bDestinationDirty == SW_FALSE )
            return;
        agent._bDestinationDirty = SW_FALSE;
        if ( agent._bHasDestination == SW_TRUE )
        {
            requestAgentRoute( agent, currentPosition );
            return;
        }
        agent.clearRoute();
        crowd.resetMoveTarget( agent._crowdAgentID );
    }

    void NavMeshState::removeAgent( NavMeshAgentComponent& agent )
    {
        if ( _pCrowd != nullptr )
            _pCrowd->removeAgent( agent._crowdAgentID );
        agent.leaveCrowd();
        agent._velocity = float3{};
    }

    void NavMeshState::launchCrowdUpdate( FrameJob& job, float32 deltaTime )
    {
        if ( _pCrowd == nullptr || _pCrowd->getActiveAgentCount() == 0 )
            return;
        _crowdDeltaTime = deltaTime;
        job.launch( SW_DELEGATE_METHOD( TaskDelegate, &NavMeshState::updateCrowd, this ) );
    }

    bool NavMeshState::canWriteOnWorker( const NavMeshAgentComponent& agent ) const
    {
        // 가상 이동은 군중을 옮기고, 부모 있는 트랜스폼은 세터로 다른 상태를 쓴다.
        if ( agent._bVirtualMove == SW_TRUE )
            return false;
        const SceneComponent* pScene = agent.findOwnerScene();
        if ( pScene != nullptr && pScene->getParent() != nullptr )
            return false;
        if ( agent._driveMode != NavAgentDriveMode::CharacterController )
            return true;
        // 컨트롤러 방식: 속도 넘기기(`setMoveVelocity`)는 잠근 입력 칸에 적는 것이라 아무 스레드에서 된다. 링크 위에서는 컨트롤러를 군중의 자리로 옮기므로(세터) 게임 스레드 몫이다.
        NavCrowdAgentState state;
        return _pCrowd->tryGetAgentState( agent._crowdAgentID, state ) && state._bOnOffMeshLink == false;
    }

    NavAgentWriteResult NavMeshState::writeAgentResult( NavMeshAgentComponent& agent, float32 deltaTime )
    {
        NavAgentWriteResult result{};
        if ( agent._bVirtualMove == SW_TRUE )
        {
            // 내려간 타일 위 — 군중이 아니라 대략 점을 따라 시간을 진행한다(파일 머리말).
            writeVirtualResult( agent, deltaTime, result._write );
            result._bWritten = true;
            return result;
        }
        NavCrowdAgentState state;
        if ( _pCrowd->tryGetAgentState( agent._crowdAgentID, state ) == false )
            return result;
        result._bWritten          = true;
        const WorldOrigin& origin = agent.getWorldOrigin();
        state._position           = origin.toLocal( state._position ); // 이 아래로는 모두 로컬이다
        state._target             = origin.toLocal( state._target );
        state._nextCorner         = origin.toLocal( state._nextCorner );
        state._link._start        = origin.toLocal( state._link._start );
        state._link._end          = origin.toLocal( state._link._end );
        agent._agentPosition      = state._position;
        agent._velocity           = state._velocity;
        agent._desiredVelocity    = state._desiredVelocity;
        agent._nextCorner         = state._nextCorner;
        agent._bOnNavMesh         = state._bOnNavMesh ? SW_TRUE : SW_FALSE;
        // 링크에 오른 첫 갱신에만 종류 이름을 찾는다. 찾기는 링크의 월드 캐시를 채울 수 있어 `finishAgentResult` 가 한다.
        result._bEnteredLink  = state._bOnOffMeshLink && ( agent._bOnOffMeshLink == SW_FALSE || agent._linkTraversal._linkID != state._link._linkID );
        agent._bOnOffMeshLink = state._bOnOffMeshLink ? SW_TRUE : SW_FALSE;
        agent._linkTraversal  = state._link;
        if ( agent._bHasDestination == SW_TRUE && agent._moveStatus != NavMoveStatus::Arrived )
        {
            const bool bWithinStop = float3::getHorizontalDistance( state._position, agent._destination ) <= agent._stoppingDistance;
            if ( agent._bRouteIntermediate == SW_TRUE && bWithinStop == false )
            {
                // 목적지가 아니라 앞선 타일 가장자리로 가는 중이다 — 닿으면 다시 계획하고(그 사이 오른 타일로 이어 가거나, 가장자리에서 가상 이동으로) 도착으로 두지 않는다.
                if ( state._moveState == NavMoveStatus::Arrived || float3::getHorizontalDistance( state._position, agent._routeTarget ) <= agent.computeRouteArrivalRadius() )
                    agent._bDestinationDirty = SW_TRUE;
                agent._moveStatus = state._moveState == NavMoveStatus::Failed ? NavMoveStatus::Failed : NavMoveStatus::Moving;
            }
            else
            {
                // 군중이 맺은 결과(실패 · 도착)는 그대로 받고, 아니면 멈춤 거리로 정한다.
                const bool          bResolved = state._moveState == NavMoveStatus::Failed || state._moveState == NavMoveStatus::Arrived;
                const NavMoveStatus moving    = bWithinStop ? NavMoveStatus::Arrived : NavMoveStatus::Moving;
                agent._moveStatus             = bResolved ? state._moveState : moving;
            }
            if ( agent._moveStatus == NavMoveStatus::Arrived )
            {
                result._bArrived = true;
                agent.clearRoute();
            }
        }

        CharacterControllerComponent* pController = agent.findDrivenController();
        SceneComponent*               pScene      = agent.findOwnerScene();
        // 부모 없는 트랜스폼은 월드가 곧 로컬이다 — 자리 · 회전을 한 건으로 모아 부른 쪽이 한 번에 적용한다(에이전트마다 세터 · 월드 합성을 부르지 않는다).
        const bool           bBatched = pScene != nullptr && pScene->getParent() == nullptr;
        SceneTransformWrite& write    = result._write;
        // 링크(사다리 · 틈)는 물리로 걸을 수 없다 — 건너는 동안은 군중이 정한 위치로 컨트롤러를 옮긴다.
        if ( pController != nullptr && state._bOnOffMeshLink == false )
            pController->setMoveVelocity( float3{ state._velocity._x, 0.0f, state._velocity._z } );
        else
            agent.writePosition( state._position, write );
        const float32 speed           = MathUtil::sqrt( state._velocity._x * state._velocity._x + state._velocity._z * state._velocity._z );
        const bool    bTurnToVelocity = agent._bUpdateRotation && pScene != nullptr && speed > NavMeshStateInternal::kTurnSpeed;
        if ( bTurnToVelocity )
        {
            float3        rotation = pScene->getLocalRotation();
            const float32 wantYaw  = OrientationUtil::computeYaw( state._velocity );
            const float32 delta    = MathUtil::wrapAngle( wantYaw - rotation._y );
            const float32 maxTurn  = agent._turnRate * deltaTime;
            rotation._y            = MathUtil::wrapAngle( rotation._y + MathUtil::clamp( delta, -maxTurn, maxTurn ) );
            if ( bBatched )
                write.setValue( SceneTransformPage::LocalValueBit::Rotation, rotation );
            else
                pScene->setLocalRotation( rotation );
        }
        if ( pScene != nullptr && write.getValueMask() != SceneTransformPage::LocalValueBit::None ) // 모은 쓰기는 씬 컴포넌트가 있을 때만 생긴다
            write._handle = pScene->getHandle();
        return result;
    }

    void NavMeshState::finishAgentResult( NavMeshAgentComponent& agent, const NavAgentWriteResult& result )
    {
        if ( result._bEnteredLink )
        {
            const NavMeshLinkComponent* pLink = agent._pSceneNavigation != nullptr ? agent._pSceneNavigation->findLink( agent._linkTraversal._linkID ) : nullptr;
            agent._linkType                   = pLink != nullptr ? pLink->getLinkType() : hashed_string{};
        }
        if ( result._bArrived )
            _pCrowd->resetMoveTarget( agent._crowdAgentID );
    }

    void NavMeshState::warnGeometryOutside( const NavMeshGeometry& geometry ) const
    {
        const AABB wanted   = NavGeometryCollector::computeBakeBounds( NavGeometryCollector::findSurfaceBounds( _pSurface, geometry.getWorldOrigin() ), geometry );
        const bool bInsideX = _bounds._min._x <= wanted._min._x && wanted._max._x <= _bounds._max._x;
        const bool bInsideZ = _bounds._min._z <= wanted._min._z && wanted._max._z <= _bounds._max._z;
        const bool bInside  = geometry.isEmpty() || ( bInsideX && bInsideZ );
        if ( bInside == false )
            SW_LOG_WARNING_ID( "NavMeshState.GeometryOutside", "내비메시 '%#': 지금 기하(데이터 레이어 · 하위 레벨 · 셀)가 경계 밖이라 들지 않는다 - 표면에 경계 상자를 준다", _agentType.c_str() );
    }

    void NavMeshState::collectChangedTiles()
    {
        if ( _tileBaker.collectChangedTiles() )
            warnGeometryOutside( *_tileBaker.findGeometry() ); // 경계는 줄에 선 입력을 푼 뒤에야 안다
    }

    void NavMeshState::launchTileBakes( const uint32 maxConcurrent )
    {
        collectChangedTiles();
        _tileBaker.launch( maxConcurrent );
    }

    bool NavMeshState::tryMakeCookedEntry( NavMeshAssetEntry& outEntry ) const
    {
        outEntry                         = NavMeshAssetEntry{};
        const NavMeshGeometry* pGeometry = _tileBaker.findGeometry();
        // 런타임은 못 구운 타일을 비운 채 쓰지만 쿠킹본은 배포본이 그대로 읽는다(타일 수는 `NavMeshAsset::bakeAllTiles` 가 남겼다).
        if ( pGeometry == nullptr || _tileBaker.getStats()._failedTileCount > 0 )
            return false;
        outEntry._agentType    = _agentType;
        outEntry._settingsHash = NavMeshSettings::computeAgentTypeHash( _pNavMesh->getAgentType() );
        outEntry._inputHash    = pGeometry->computeHash();
        outEntry._bounds       = _bounds;
        _pNavMesh->collectTiles( outEntry._listTile );
        // 타일마다 그 베이크 영역의 입력 해시 — 스트리밍 씬이 타일을 올릴 때 런타임 기하와 견주어 다른 타일만 다시 굽는다.
        outEntry._listTileInputHash.reserve( outEntry._listTile.size() );
        for ( const NavTileData& tile : outEntry._listTile )
        {
            outEntry._listTileInputHash.push_back( pGeometry->computeRegionHash( _pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ ) ) );
        }
        // 모든 타일이 끼워진 지금의 대략 그래프 — 스트리밍 씬이 오르지 않은 구역을 지나는 먼 경로를 이것으로 정한다(`StreamTileSet`).
        return _pNavMesh->collectClusterGraph( outEntry._clusterGraph );
    }

    void NavMeshState::updateCrowd() const
    {
        _pCrowd->update( _crowdDeltaTime );
    }

    void NavMeshState::refreshAgentRoute( NavMeshAgentComponent& agent, const float3& currentPosition ) const
    {
        const bool bDestinationKept = agent._bHasDestination != SW_FALSE && agent._bDestinationDirty != SW_TRUE;
        if ( _streamTiles.usesRoutes() == false || bDestinationKept == false )
            return;
        const uint32 revision         = _pNavMesh->getRevision();
        const bool   bRevisionChanged = revision != agent._routeRevision;
        if ( agent._bVirtualMove == SW_TRUE )
        {
            // 지나는 자리의 타일이 새로 올랐거나(판이 바뀌었거나) 오른 타일에 막 들었으면, 세밀 이동으로 돌아갈 수 있는지 다시 본다.
            const bool bLoaded        = _streamTiles.isPositionLoaded( agent.getWorldOrigin().toAbsolute( currentPosition ) );
            const bool bJustEntered   = bLoaded && agent._bVirtualOverLoaded == SW_FALSE;
            agent._bVirtualOverLoaded = bLoaded ? SW_TRUE : SW_FALSE;
            const bool bTileChanged   = bRevisionChanged || bJustEntered;
            if ( bLoaded && bTileChanged )
                agent._bDestinationDirty = SW_TRUE;
            agent._routeRevision = revision;
            return;
        }
        if ( agent._bRouteIntermediate == SW_TRUE && bRevisionChanged )
            agent._bDestinationDirty = SW_TRUE;
    }

    void NavMeshState::requestAgentRoute( NavMeshAgentComponent& agent, const float3& currentPosition )
    {
        using Internal = NavMeshStateInternal;
        // 계획 · 군중은 절대, 에이전트가 드는 자리(`_routeTarget` · `_listRoutePoint`)는 로컬이다.
        INavCrowd&         crowd  = *_pCrowd;
        const WorldOrigin& origin = agent.getWorldOrigin();
        const float3       start  = origin.toAbsolute( currentPosition );
        const float3       end    = origin.toAbsolute( agent._destination );
        if ( _streamTiles.usesRoutes() == false )
        {
            agent._moveStatus = crowd.requestMoveTarget( agent._crowdAgentID, end ) ? NavMoveStatus::Moving : NavMoveStatus::Failed;
            return;
        }
        agent._routeRevision = _pNavMesh->getRevision();
        StreamTileSet::RoutePlan route;
        if ( _streamTiles.tryPlanRoute( start, end, route ) == false || route.isLoadedToGoal() )
        {
            // 대략 그래프 밖이거나 다 올라 있다 — 세밀 경로 하나다(내려간 목적지면 군중이 `Failed` 로 알린다).
            const bool bWasVirtual = agent._bVirtualMove == SW_TRUE;
            agent.clearRoute();
            Internal::restoreOnNavMesh( crowd, agent._crowdAgentID, bWasVirtual, start );
            agent._moveStatus = crowd.requestMoveTarget( agent._crowdAgentID, end ) ? NavMoveStatus::Moving : NavMoveStatus::Failed;
            return;
        }
        const bool bCanVirtualMove = agent._driveMode != NavAgentDriveMode::SteerOnly;
        if ( route._bStartLoaded == false )
        {
            if ( bCanVirtualMove )
            {
                enterVirtualMove( agent, route, 1, currentPosition );
                return;
            }
            agent._moveStatus = NavMoveStatus::Moving; // 폰 이동이 자리를 정한다 — 발밑 타일이 오를 때까지 기다린다
            return;
        }
        if ( agent._bVirtualMove == SW_TRUE && route._frontier == 0 )
            return; // 오른 타일 하나를 지나는 중이다 — 그 너머가 이어질 때까지 가상 이동을 잇는다
        Internal::restoreOnNavMesh( crowd, agent._crowdAgentID, agent._bVirtualMove == SW_TRUE, start );
        agent._bVirtualMove = SW_FALSE;
        const float3 target = _streamTiles.computeFrontierTarget( route, end, _searchExtent, _filter );
        if ( route._frontier == 0 && float3::getHorizontalDistance( start, target ) <= agent.computeRouteArrivalRadius() )
        {
            // 앞선 가장자리에 닿았는데 그 너머가 아직 내려가 있다.
            if ( bCanVirtualMove )
                enterVirtualMove( agent, route, 1, currentPosition );
            else
                agent._moveStatus = NavMoveStatus::Moving;
            return;
        }
        const float3 localTarget  = origin.toLocal( target );
        const bool   bSameTarget  = agent._bRouteIntermediate == SW_TRUE && float3::getDistance( localTarget, agent._routeTarget ) < Internal::kSameTargetDistance;
        agent._routeTarget        = localTarget;
        agent._bRouteIntermediate = SW_TRUE;
        collectAgentRoutePoints( agent, route, route._frontier + 1 );
        if ( bSameTarget )
            return;
        ++agent._routeReplanCount;
        ++_routeReplanCount;
        if ( crowd.requestMoveTarget( agent._crowdAgentID, target ) )
        {
            agent._moveStatus = NavMoveStatus::Moving;
            return;
        }
        // 가장자리 점이 붙을 곳이 없다(좁은 덩어리) — 가상 이동으로 넘긴다.
        if ( bCanVirtualMove )
            enterVirtualMove( agent, route, route._frontier + 1, currentPosition );
        else
            agent._moveStatus = NavMoveStatus::Failed;
    }

    void NavMeshState::collectAgentRoutePoints( NavMeshAgentComponent& agent, const StreamTileSet::RoutePlan& route, uint32 firstIndex ) const
    {
        const WorldOrigin& origin = agent.getWorldOrigin();
        _streamTiles.collectCoarsePoints( route, firstIndex, origin.toAbsolute( agent._destination ), agent._listRoutePoint );
        for ( float3& point : agent._listRoutePoint )
        {
            point = origin.toLocal( point );
        }
    }

    void NavMeshState::enterVirtualMove( NavMeshAgentComponent& agent, const StreamTileSet::RoutePlan& route, uint32 firstIndex, const float3& currentPosition )
    {
        if ( agent._bVirtualMove == SW_FALSE )
        {
            ++agent._routeReplanCount;
            ++_routeReplanCount;
        }
        collectAgentRoutePoints( agent, route, firstIndex );
        // 군중 쪽 몸은 내려간 구역(첫 대략 점)으로 보낸다 — 붙을 폴리곤이 없어 걷지 않고(`INVALID`), 앞선 가장자리에 남아 다른 에이전트를 막지 않는다.
        const WorldOrigin& origin = agent.getWorldOrigin();
        _pCrowd->teleportAgent( agent._crowdAgentID, origin.toAbsolute( agent._listRoutePoint.front() ) );
        agent._agentPosition      = currentPosition;
        agent._bVirtualMove       = SW_TRUE;
        agent._bRouteIntermediate = SW_FALSE;
        agent._bVirtualOverLoaded = _streamTiles.isPositionLoaded( origin.toAbsolute( currentPosition ) ) ? SW_TRUE : SW_FALSE;
        agent._moveStatus         = NavMoveStatus::Moving;
    }

    void NavMeshState::writeVirtualResult( NavMeshAgentComponent& agent, float32 deltaTime, SceneTransformWrite& inoutWrite )
    {
        const float3 previous = agent._agentPosition;
        float3       position = previous;
        float32      step     = agent._maxSpeed * deltaTime;
        size_t       reached  = 0;
        while ( step > 0.0f && reached < agent._listRoutePoint.size() )
        {
            const float3& next     = agent._listRoutePoint[reached];
            const float32 distance = float3::getDistance( position, next );
            if ( distance <= step )
            {
                position = next;
                step -= distance;
                ++reached;
                continue;
            }
            position = position + ( next - position ) * ( step / distance );
            step     = 0.0f;
        }
        agent._listRoutePoint.erase( agent._listRoutePoint.begin(), agent._listRoutePoint.begin() + static_cast<ptrdiff_t>( reached ) );
        const float3 velocity  = deltaTime > 0.0f ? ( position - previous ) * ( 1.0f / deltaTime ) : float3{};
        agent._agentPosition   = position;
        agent._velocity        = velocity;
        agent._desiredVelocity = velocity;
        agent._nextCorner      = agent._listRoutePoint.empty() ? position : agent._listRoutePoint.front();
        agent._bOnNavMesh      = SW_FALSE;
        agent._bOnOffMeshLink  = SW_FALSE;
        if ( agent._listRoutePoint.empty() )
        {
            // 내려간 구역 안의 목적지에 대략 그래프로 닿았다. 군중 쪽 몸도 여기로 옮긴다 — 다음 갱신부터 쓰는 군중 자리가 첫 대략 점으로 되돌아가지 않게.
            _pCrowd->teleportAgent( agent._crowdAgentID, agent.getWorldOrigin().toAbsolute( position ) );
            agent.clearRoute();
            agent._moveStatus = NavMoveStatus::Arrived;
        }
        agent.writePosition( position, inoutWrite );
    }
} // namespace sw
