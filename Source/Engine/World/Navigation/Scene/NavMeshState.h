/**
 * @file NavMeshState.h
 * @brief 씬 내비게이션이 에이전트 종류마다 갖는 상태와 조각들이 함께 쓰는 판정(`NavMeshState`), 타일 하나를 워커에서 다시 베이크하는 일(`NavMeshState::TileBakeJob`)입니다.
 * @details `SceneNavigationSubsystem` 과 그 조각(`NavTileRebaker` · `NavAgentCrowdSync` · `NavDebugView`)이 함께 읽는 내부 헤더입니다.
 *          공개 헤더 `SceneNavigationSubsystem.h` 는 앞 선언만 쓰므로 이 헤더를 퍼뜨리지 않습니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/File/ByteRange.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavClusterGraph.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Navigation/PathRequestQueue.h"
#include "Engine/World/Navigation/Scene/NavPathSolver.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"

namespace sw
{
    class NavMeshSurfaceComponent;

    /**
     * @class NavMeshWriteAccess
     * @brief "지금 내비메시를 읽는 워커가 없다" 는 증표입니다 — 비동기 경로 질의를 수확했고(경로 줄의 `Fence`) 군중 진행이 끝났다. `SceneNavigationSubsystem` 만 만듭니다.
     * @details 타일을 바꾸는 일(재베이크 결과 끼우기 · 장애물 캐시 짓기 · 링크 막기)이 이 증표를 인자로 받는다 — 진행 중 질의와 겹쳐 타일을 바꾸는 길은 컴파일되지 않는다.
     */
    class NavMeshWriteAccess
    {
        friend class SceneNavigationSubsystem;

    private:
        explicit NavMeshWriteAccess( const PathRequestQueue<NavPathSolver>::IdleToken& /*fence*/ ) {}
    };

    class NavMeshObstacleComponent;

    /** @brief 에이전트 종류 하나의 내비메시 · 군중 · 입력 · 재베이크 줄입니다. */
    struct NavMeshState
    {
        /** @brief 타일 하나를 워커에서 다시 베이크하는 일입니다. 입력은 공유 사본이라 그 사이 게임 스레드가 새 입력을 만들어도 이 일은 옛 것을 끝까지 읽는다. */
        struct TileBakeJob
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
         * @brief 스트리밍 씬에서 쿠킹본 타일 하나의 자리 · 구간 · 단계입니다(`SceneNavigationSubsystem::updateTileStreaming`). 씬 셀과 같은 원점 · 반경으로 올리고 내린다.
         * @details 읽기는 IO 스레드가 하고 결과(`Read`)는 완료 콜백이 쥔 사본과 나눈다 — 취소하면 이쪽만 놓는다. 요청 핸들은 결과와 따로 든다(완료 콜백이 결과를 쥐어 고리가 되지 않게).
         */
        struct StreamTile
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

        /** @brief 장애물 캐시(`NavObstacleMode::TileCache`)에 넣은 장애물 하나 — 어느 컴포넌트의 것인지와 캐시 번호입니다. */
        struct CacheObstacleEntry
        {
            const NavMeshObstacleComponent* _pObstacle{ nullptr };
            NavObstacleRef                  _ref{ 0 };
        };

        hashed_string                             _agentType{};
        const NavMeshSurfaceComponent*            _pSurface{ nullptr };
        unique_ptr<INavMesh>                      _pNavMesh;
        unique_ptr<INavCrowd>                     _pCrowd;
        shared_ptr<const NavMeshGeometry>         _pGeometry;
        shared_ptr<const vector<NavConvexVolume>> _pVolume;
        vector<int2>                              _listDirtyTile;   ///< 재베이크할 타일(알린 차례)
        unordered_set<uint64>                     _uniqueDirtyTile; ///< `_listDirtyTile` 에 든 타일 — 중복 검사가 줄 길이에 비례하지 않게
        vector<unique_ptr<TileBakeJob>>           _listJob;
        /** @brief 이 줄이 낸 베이크 태스크 전부입니다(일마다 태스크 그룹을 따로 만들지 않는다 — 언리얼 FGraphEventArray 처럼 주인 하나가 묶는다). 게임 스레드만 넣는다. */
        TaskGroupHandle                _bakeTaskGroup;
        vector<CacheObstacleEntry>     _listCacheObstacle; ///< 장애물 캐시에 든 장애물(캐시 모드에서만 — 다시 베이크 모드는 `_pVolume` 이다)
        NavQueryFilter                 _filter{};
        NavMeshBakeStats               _bakeStats{};
        AABB                           _bounds{};
        float3                         _searchExtent{ 1.0f, 2.0f, 1.0f };
        float32                        _crowdDeltaTime{ 0.0f }; ///< 워커에 넘긴 군중 진행의 시간(`SceneNavigationSubsystem::launchCrowdUpdates` 가 넘기기 전에 적는다)
        vector<StreamTile>             _listStreamTile;         ///< 스트리밍 씬에서 쿠킹본의 타일들((Z, X) 순 — `findStreamTile`). 비면 모든 타일이 늘 끼워져 있다
        NavClusterGraph                _clusterGraph;           ///< 스트리밍 씬의 대략 그래프(쿠킹본). 오르지 않은 구역을 지나는 먼 경로를 정한다(`NavStreamRoute`)
        uint64                         _routeReplanCount{ 0 };  ///< 먼 경로의 중간 목표 · 가상 이동을 새로 정한 수(누적, 진단)
        shared_ptr<const NavMeshAsset> _pStreamAsset;           ///< 타일 자리 · 구간을 준 쿠킹본(메모리 쿠킹본이면 타일 바이트도 여기 있다)
        string                         _streamPath;             ///< 타일을 구간으로 읽는 쿠킹본의 에셋 id
        uint8                          _bFromCooked : 1;

        NavMeshState()
            : _bFromCooked{ SW_FALSE }
        {
        }
        NavMeshState( const NavMeshState& )            = delete;
        NavMeshState& operator=( const NavMeshState& ) = delete;
        ~NavMeshState()
        {
            // 일이 이 내비메시 · 입력을 읽고 있다 — 끝날 때까지 놓지 않는다.
            waitBakes();
        }

        /** @brief 낸 베이크가 모두 끝날 때까지 기다립니다. 남은 일이 있을 때만 매니저를 부른다 — 인라인 경로 · 엔진 종료(`waitAll`) 뒤에는 매니저가 없어도 된다. */
        void waitBakes() const
        {
            for ( const unique_ptr<TileBakeJob>& pJob : _listJob )
            {
                if ( pJob->_task.isCompleted() )
                    continue;
                engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _bakeTaskGroup, "NavMeshState" );
                return;
            }
        }

        /**
         * @brief 군중을 `_crowdDeltaTime` 만큼 진행합니다 — 군중 진행 태스크의 본문(워커)입니다. 군중 자신과 내비메시(읽기)만 만진다.
         * @details 진행하는 동안 게임 스레드는 이 군중을 만지지 않는다 — 군중을 만지는 길은 모두 `SceneNavigationSubsystem::waitCrowdUpdates` 를 먼저 지난다.
         */
        void updateCrowd() const
        {
            _pCrowd->update( _crowdDeltaTime );
        }

        /** @brief 장애물을 장애물 캐시로 다루면 true 입니다(덧칠 부피 없이 베이크한다). */
        bool usesObstacleCache() const { return _pNavMesh != nullptr && _pNavMesh->getObstacleMode() == NavObstacleMode::TileCache; }

        /** @brief 장애물 하나의 캐시 장애물을 뺍니다(없으면 할 일이 없다). */
        void removeCacheObstacle( const NavMeshObstacleComponent* pObstacle )
        {
            const optional<size_t> index = VectorUtil::findIndexBy<&CacheObstacleEntry::_pObstacle>( _listCacheObstacle, pObstacle );
            if ( index.has_value() == false )
                return;
            _pNavMesh->removeCacheObstacle( _listCacheObstacle[*index]._ref );
            VectorUtil::removeAtSwap( _listCacheObstacle, *index );
        }
        /** @brief 장애물 하나를 캐시에 넣고, 내비 메시가 받았으면(0 이 아닌 참조) 뺄 때 쓰도록 적는다. */
        void addCacheObstacle( const NavMeshObstacleComponent* pObstacle, const NavCacheObstacleDesc& desc )
        {
            const NavObstacleRef ref = _pNavMesh->addCacheObstacle( desc );
            if ( ref != 0 )
                _listCacheObstacle.push_back( CacheObstacleEntry{ pObstacle, ref } );
        }

        /** @brief 스트리밍 타일 자리입니다(이분 찾기 — `_listStreamTile` 은 (Z, X) 순). 걸을 곳이 없는 자리 · 스트리밍하지 않으면 nullptr 입니다. */
        const StreamTile* findStreamTile( int32 tileX, int32 tileZ ) const
        {
            const auto found = std::lower_bound( _listStreamTile.begin(), _listStreamTile.end(), int2{ tileX, tileZ }, []( const StreamTile& tile, const int2& key )
            {
                return tile._tileZ != key._y ? tile._tileZ < key._y : tile._tileX < key._x;
            } );
            return found != _listStreamTile.end() && found->_tileX == tileX && found->_tileZ == tileZ ? &*found : nullptr;
        }
        /** @brief 타일을 원점 둘레로 올리고 내리는 중인데 이 타일이 지금 내려가 있으면 true 입니다 — 다시 베이크 결과를 끼우지 않는다(내린 구역에 타일이 되살아나지 않게). */
        bool isTileStreamedOut( const int2& tile ) const
        {
            const StreamTile* pTile = findStreamTile( tile._x, tile._y );
            return pTile != nullptr && pTile->_state != AsyncLoadState::Ready;
        }
        bool isTileInFlight( const int2& tile ) const
        {
            return ContainerUtil::containsIf( _listJob, [&tile]( const unique_ptr<TileBakeJob>& pJob )
            { return pJob->_tileX == tile._x && pJob->_tileZ == tile._y; } );
        }

        /** @brief 타일을 재베이크 줄에 넣습니다. 이미 줄에 있으면 넣지 않습니다. */
        void addDirtyTile( const int2& tile )
        {
            if ( _uniqueDirtyTile.insert( makeTileKey( tile ) ).second )
                _listDirtyTile.push_back( tile );
        }
        /** @brief `_uniqueDirtyTile` 의 키입니다. */
        static uint64 makeTileKey( const int2& tile ) { return ( static_cast<uint64>( static_cast<uint32>( tile._x ) ) << 32 ) | static_cast<uint32>( tile._y ); }
        /** @brief 상자 @p area 에 걸친 타일을 모두 재베이크 줄에 넣는다. @p listScratchTile 은 부르는 쪽이 되풀이해 쓰는 임시 목록이다. */
        void addDirtyTilesOverlapping( const AABB& area, vector<int2>& listScratchTile )
        {
            _pNavMesh->collectTilesOverlapping( area, listScratchTile );
            for ( const int2& tile : listScratchTile )
            {
                addDirtyTile( tile );
            }
        }

        // 씬 내비게이션 조각들이 같은 뜻으로 쓰는 작은 판정입니다.
        /** @brief 플레이를 시작했고 켜져 있으며 지워지는 중이 아니고 주인이 계층에서 켜진 컴포넌트면 true 입니다(갱신이 다루는 대상). */
        static bool isLive( const Component& component )
        {
            const GameObject& owner = component.getOwner();
            return component.hasBegunPlay() && component.isActiveInHierarchy() && component.isPendingDestroy() == false && owner.isActiveInHierarchy();
        }
    };
} // namespace sw
