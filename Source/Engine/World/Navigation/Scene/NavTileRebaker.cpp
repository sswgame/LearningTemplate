#include "pch.h"

#include "Engine/World/Navigation/Scene/NavTileRebaker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"

namespace sw
{
    namespace
    {
        struct NavTileRebakerInternal
        {
            /** @brief 장애물 회전이 이보다 바뀌면 다시 뚫습니다(라디안). */
            static constexpr float32 kObstacleTurnThreshold = 0.1f;
        };
    } // namespace

    NavTileRebaker::NavTileRebaker()
        : _dirtyAreas{}
        , _obstacleAreas{}
        , _rebakedTileCount{}
        , _dirtyLock{}
        , _bGeometryDirty{ false }
        , _bObstacleVolumeDirty{ SW_FALSE }
    {
    }

    void NavTileRebaker::clear()
    {
        _dirtyLock.lock();
        _dirtyAreas.clear();
        _bGeometryDirty = false;
        _dirtyLock.unlock();
        _obstacleAreas.clear();
        _bObstacleVolumeDirty = SW_FALSE;
    }

    void NavTileRebaker::invalidateArea( const AABB& bounds, bool bGeometryChanged )
    {
        if ( bounds.isValid() == false )
            return;
        _dirtyLock.lock();
        _dirtyAreas.push_back( bounds );
        _bGeometryDirty = _bGeometryDirty || bGeometryChanged;
        _dirtyLock.unlock();
    }

    uint32 NavTileRebaker::getPendingAreaCount() const
    {
        _dirtyLock.lock();
        const uint32 count = static_cast<uint32>( _dirtyAreas.size() );
        _dirtyLock.unlock();
        return count;
    }

    void NavTileRebaker::collectObstacleVolumes( const vector<NavMeshObstacleComponent*>& obstacles, vector<NavConvexVolume>& outVolumes )
    {
        // 뚫린 장애물의 부피는 `updateObstacles` 가 만들어 둔 것이다(컴포넌트의 `_volume`). 베이크 워커가 읽는 사본이라 베낀다.
        outVolumes.clear();
        for ( const NavMeshObstacleComponent* pObstacle : obstacles )
        {
            if ( pObstacle->_bCarved == SW_TRUE && pObstacle->_volume._points.empty() == false )
                outVolumes.push_back( pObstacle->_volume );
        }
    }

    void NavTileRebaker::invalidateObstacleArea( const AABB& bounds )
    {
        if ( bounds.isValid() )
            _obstacleAreas.push_back( bounds );
    }

    void NavTileRebaker::untrackObstacle( NavMeshObstacleComponent& obstacle, const vector<unique_ptr<NavMeshState>>& runtimes )
    {
        if ( obstacle._bCarved == SW_TRUE )
        {
            invalidateObstacleArea( obstacle._carvedBounds );
            _bObstacleVolumeDirty = SW_TRUE;
        }
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            if ( pRuntime->usesObstacleCache() )
                pRuntime->removeCacheObstacle( &obstacle );
        }
        obstacle._bCarved = SW_FALSE;
    }

    void NavTileRebaker::updateObstacleCaches( const vector<unique_ptr<NavMeshState>>& runtimes, float32 deltaSeconds, const NavMeshWriteAccess& /*access*/ )
    {
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            if ( pRuntime->usesObstacleCache() )
                (void)pRuntime->_pNavMesh->updateCacheObstacles( deltaSeconds ); // 다시 지었으면 내비메시 번호가 오른다 — 경로 캐시가 그것을 본다
        }
    }

    void NavTileRebaker::finishObstacleCaches( const vector<unique_ptr<NavMeshState>>& runtimes, const NavMeshWriteAccess& /*access*/ )
    {
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            if ( pRuntime->usesObstacleCache() == false )
                continue;
            // Detour 는 갱신마다 타일 하나를 짓고 줄이 빌 때까지 새 요청을 받지 않는다. 그래서 쌓인 타일 한 바퀴, 그동안 기다린 요청 한 바퀴로 끝나고 한 바퀴는 타일 자리 × 층 수를 넘지 않는다.
            const int32 maxBuildCount = pRuntime->_pNavMesh->getTileGrid().getTileCount() * static_cast<int32>( NavigationConstant::kMaxCacheLayerCount ) * 2 + 1;
            int32       buildCount    = 0;
            while ( buildCount < maxBuildCount && pRuntime->_pNavMesh->updateCacheObstacles( 0.0f ) )
            {
                ++buildCount;
            }
        }
    }

    void NavTileRebaker::addCarvedObstaclesToCache( NavMeshState& runtime, const vector<NavMeshObstacleComponent*>& obstacles )
    {
        for ( const NavMeshObstacleComponent* pObstacle : obstacles )
        {
            NavCacheObstacleDesc desc;
            if ( pObstacle->_bCarved == SW_FALSE || pObstacle->tryMakeCacheObstacle( desc ) == false )
                continue;
            runtime.addCacheObstacle( pObstacle, desc );
        }
    }

    void NavTileRebaker::updateObstacles( const vector<unique_ptr<NavMeshState>>& runtimes, const vector<NavMeshObstacleComponent*>& obstacles, float32 moveThreshold )
    {
        using Internal = NavTileRebakerInternal;
        for ( NavMeshObstacleComponent* pObstacle : obstacles )
        {
            if ( NavMeshState::isLive( *pObstacle ) == false )
            {
                if ( pObstacle->_bCarved == SW_TRUE )
                    untrackObstacle( *pObstacle, runtimes );
                continue;
            }
            // 따르는 트랜스폼(칸의 변경 번호)도 모양도 그대로인 뚫린 장애물은 부피를 다시 만들지 않고 건너뛴다 — 정수 비교 하나다.
            const bool bVolumeChanged = pObstacle->refreshVolume();
            if ( bVolumeChanged == false && pObstacle->_bCarved == SW_TRUE )
                continue;
            const NavConvexVolume& volume = pObstacle->_volume;
            if ( volume._points.size() < 2 )
                continue;
            const AABB    bounds   = volume.computeBounds();
            const float3  center   = ( bounds._min + bounds._max ) * 0.5f;
            const float3& first    = volume._points[0];
            const float3& second   = volume._points[1];
            const float32 yaw      = OrientationUtil::computeYaw( second - first );
            const bool    bMoved   = ( center - pObstacle->_carvedPosition ).getLength() > moveThreshold;
            const bool    bTurned  = MathUtil::abs( MathUtil::wrapAngle( yaw - pObstacle->_carvedYaw ) ) > Internal::kObstacleTurnThreshold;
            const bool    bChanged = pObstacle->_bCarved == SW_FALSE || pObstacle->_bShapeDirty == SW_TRUE || bMoved || bTurned;
            if ( bChanged == false )
                continue;
            if ( pObstacle->_bCarved == SW_TRUE )
                invalidateObstacleArea( pObstacle->_carvedBounds );
            invalidateObstacleArea( bounds );
            pObstacle->_carvedBounds   = bounds;
            pObstacle->_carvedPosition = center;
            pObstacle->_carvedYaw      = yaw;
            pObstacle->_bCarved        = SW_TRUE;
            pObstacle->_bShapeDirty    = SW_FALSE;
            _bObstacleVolumeDirty      = SW_TRUE;
            // 캐시 종류 — 옛 장애물을 빼고 새 자세로 넣는다(타일은 다음 `updateObstacleCaches` 가 층에서 다시 짓는다).
            NavCacheObstacleDesc desc;
            const bool           bHasDesc = pObstacle->tryMakeCacheObstacle( desc );
            for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
            {
                if ( pRuntime->usesObstacleCache() == false )
                    continue;
                pRuntime->removeCacheObstacle( pObstacle );
                if ( bHasDesc )
                    pRuntime->addCacheObstacle( pObstacle, desc );
            }
        }
    }

    void NavTileRebaker::processDirtyAreas( const vector<unique_ptr<NavMeshState>>& runtimes, const vector<NavMeshObstacleComponent*>& obstacles,
                                            GameObjectManager& manager, const NavMeshSettings& settings, const vector<INavGeometrySource*>& sources,
                                            NavPendingMeshPolicy arrival )
    {
        vector<AABB> areas;
        _dirtyLock.lock();
        areas.swap( _dirtyAreas );
        const bool bGeometryDirty = _bGeometryDirty;
        _bGeometryDirty           = false;
        _dirtyLock.unlock();
        vector<AABB> obstacleAreas;
        obstacleAreas.swap( _obstacleAreas );
        if ( runtimes.empty() )
        {
            _bObstacleVolumeDirty = SW_FALSE;
            return;
        }
        const bool bNothingChanged = areas.empty() && obstacleAreas.empty() && _bObstacleVolumeDirty == false;
        if ( bNothingChanged )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.invalidate" );
        if ( _bObstacleVolumeDirty )
        {
            // 덧칠 부피는 다시 베이크 종류만 든다 — 캐시 종류는 장애물을 캐시로 받고 덧칠 부피를 받지 않는다(`INavMesh::bakeTile`).
            shared_ptr<vector<NavConvexVolume>> pVolume = make_shared<vector<NavConvexVolume>>();
            collectObstacleVolumes( obstacles, *pVolume );
            for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
            {
                if ( pRuntime->usesObstacleCache() == false )
                    pRuntime->_pVolume = pVolume;
            }
            _bObstacleVolumeDirty = SW_FALSE;
        }
        if ( bGeometryDirty )
        {
            // 정적 기하가 바뀌었다(파괴 · 수정자) — 새 사본을 모은다. 베이크하는 중인 일은 옛 사본을 끝까지 읽는다.
            vector<shared_ptr<NavMeshGeometry>> geometries;
            geometries.reserve( runtimes.size() );
            uint32 pendingMeshCount{ 0 };
            for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
            {
                geometries.push_back( make_shared<NavMeshGeometry>() );
                pendingMeshCount += NavGeometryCollector::collectGeometry( SceneIterationKey{}, manager, pRuntime->_pSurface, settings, sources, arrival, *geometries.back() );
            }
            if ( pendingMeshCount > 0 )
            {
                // 새로 놓인 메시를 아직 읽는 중이다 — 덜 모인 기하로 굽지 않는다. 옛 기하 · 타일을 그대로 두고 알린 것을 모두 다음 갱신으로 넘긴다.
                _dirtyLock.lock();
                _dirtyAreas.insert( _dirtyAreas.end(), areas.begin(), areas.end() );
                _bGeometryDirty = true;
                _dirtyLock.unlock();
                _obstacleAreas.insert( _obstacleAreas.end(), obstacleAreas.begin(), obstacleAreas.end() );
                return;
            }
            for ( size_t runtimeIndex = 0; runtimeIndex < runtimes.size(); ++runtimeIndex )
            {
                NavMeshState& runtime = *runtimes[runtimeIndex];
                geometries[runtimeIndex]->rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( runtime._pNavMesh->getTileGrid()._tileWorldSize ) );
                runtime._pGeometry = std::move( geometries[runtimeIndex] );
            }
        }
        vector<int2> tiles;
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            const bool bObstacleAreasApply = pRuntime->usesObstacleCache() == false;
            for ( const vector<AABB>* pAreas : { &areas, &obstacleAreas } )
            {
                if ( pAreas == &obstacleAreas && bObstacleAreasApply == false )
                    continue;
                for ( const AABB& area : *pAreas )
                {
                    pRuntime->addDirtyTilesOverlapping( area, tiles );
                }
            }
        }
    }

    void NavTileRebaker::applyFinishedBakes( const vector<unique_ptr<NavMeshState>>& runtimes, const NavMeshWriteAccess& /*access*/ )
    {
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            vector<unique_ptr<NavTileBakeJob>>& jobs = pRuntime->_jobs;
            for ( size_t jobIndex = 0; jobIndex < jobs.size(); )
            {
                NavTileBakeJob& job = *jobs[jobIndex];
                if ( job._task.isCompleted() == false )
                {
                    ++jobIndex;
                    continue;
                }
                // 내린 구역의 타일은 되살리지 않는다 — 다시 올릴 때 쿠킹본 타일을 끼우고 그 자리의 장애물로 다시 베이크한다.
                const bool bStreamedOut = pRuntime->isTileStreamedOut( int2{ job._tileX, job._tileZ } );
                const bool bCanReplace  = bStreamedOut == false && job._bSucceeded;
                if ( bCanReplace && pRuntime->_pNavMesh->replaceTile( job._result ) )
                    _rebakedTileCount.add();
                else if ( bStreamedOut == false )
                    SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshTileFailedRebake", "Navmesh '%#' tile (%#, %#) failed to rebake", pRuntime->_agentType.c_str(), job._tileX, job._tileZ );
                VectorUtil::removeAtSwap( jobs, jobIndex );
            }
        }
    }

    void NavTileRebaker::launchTileBakes( const vector<unique_ptr<NavMeshState>>& runtimes, uint32 maxConcurrent )
    {
        const uint32 jobLimit = MathUtil::max( 1u, maxConcurrent );
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            // 넘긴 타일을 빼며 남는 타일을 앞으로 당긴다(차례 유지) — 원소마다 지우면 뒤 원소를 매번 당긴다.
            vector<int2>& dirtyList = pRuntime->_dirtyTiles;
            size_t        keptCount = 0;
            for ( size_t dirtyIndex = 0; dirtyIndex < dirtyList.size(); ++dirtyIndex )
            {
                const int2 tile    = dirtyList[dirtyIndex];
                const bool bLaunch = pRuntime->_jobs.size() < jobLimit && pRuntime->isTileInFlight( tile ) == false;
                if ( bLaunch == false )
                {
                    dirtyList[keptCount] = tile;
                    ++keptCount;
                    continue;
                }
                (void)pRuntime->_dirtyTileSet.erase( NavMeshState::makeTileKey( tile ) );
                unique_ptr<NavTileBakeJob> pJob = make_unique<NavTileBakeJob>();
                pJob->_pNavMesh                 = pRuntime->_pNavMesh.get();
                pJob->_pGeometry                = pRuntime->_pGeometry;
                pJob->_pVolume                  = pRuntime->_pVolume;
                pJob->_tileX                    = tile._x;
                pJob->_tileZ                    = tile._y;
                NavTileBakeJob* pRaw            = pJob.get();
                pRuntime->_jobs.push_back( std::move( pJob ) );
                // 워커가 없으면(테스트 · 도구) 지금 베이크한다 — 끼우기는 그래도 다음 갱신이다.
                if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
                {
                    TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
                    pRaw->_task                = taskManager.emplaceTask( "NavTileBake", SW_DELEGATE_METHOD( TaskDelegate, &NavTileBakeJob::run, pRaw ) );
                    taskManager.addToTaskGroup( pRuntime->_bakeTaskGroup, pRaw->_task, "NavTileBake" );
                    pRaw->_task.submit();
                }
                else
                {
                    pRaw->run();
                }
            }
            dirtyList.erase( dirtyList.begin() + static_cast<ptrdiff_t>( keptCount ), dirtyList.end() );
        }
    }

    void NavTileRebaker::waitForAllBakes( const vector<unique_ptr<NavMeshState>>& runtimes )
    {
        for ( const unique_ptr<NavMeshState>& pRuntime : runtimes )
        {
            pRuntime->waitBakes();
        }
    }
} // namespace sw
