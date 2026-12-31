/**
 * @file NavMeshState.h
 * @brief 씬 내비게이션이 에이전트 종류마다 갖는 내비메시 하나의 상태와 규칙입니다 — 타일 굽기(`TileBaker`) · 스트리밍 타일과 먼 경로(`StreamTileSet`) · 장애물 캐시(`ObstacleCache`) · 군중과 에이전트 사이.
 * @details `SceneNavigationSubsystem` 이 `NavMeshStateTable` 에 담아 들고 갱신 순서만 정합니다. 공개 헤더 `SceneNavigationSubsystem.h` 는 앞 선언만 쓰므로 이 헤더를 퍼뜨리지 않습니다.
 *
 *          에이전트. 요청(목적지 · 멈춤 · 순간이동)과 자리를 군중에 넣고(`syncAgent`), 군중 결과를 오브젝트 · 캐릭터 컨트롤러에 씁니다(`writeAgentResult`). 부모 없는 오브젝트의
 *          자리 · 회전은 쓰기 목록으로 모아 부른 쪽이 `GameObjectManager::applyTransformBatch` 한 번에 적용한다(물리 `ScenePhysicsSubsystem::PoseWriteBatch` 와 같은 길).
 *
 *          먼 경로(계층 경로). 스트리밍 월드에서 시작 · 목적지 자리의 클러스터를 찾아 대략 그래프(`NavClusterGraph`)에서 A* 로 클러스터 열을 구한다. 시작부터 타일이 이어 오른
 *          마지막 클러스터가 "앞선(frontier)" 이다. 목적지까지 다 올라 있으면 세밀 경로 그대로(군중에 목적지를 건다). 아니면 앞선 클러스터에서 다음 클러스터 쪽 타일 가장자리
 *          점(중간 목표)을 군중에 걸고, 그 너머는 클러스터 중심과 목적지를 잇는 대략 점들로 둔다. 타일이 오르거나(내비메시 판 번호) 중간 목표에 닿으면 다시 계획한다 — 언리얼
 *          계층 경로 · 유니티 대형 월드의 "다가가며 다시 계획" 과 같다.
 *
 *          내려간 구역 위 이동(가상 이동). 에이전트가 선 타일이 오르지 않았거나, 앞선 클러스터 가장자리에 닿았는데 다음이 아직 내려가 있으면 군중 대신 대략 점들을 따라 최대
 *          속도로 시간을 진행한다(충돌 · 회피 없음 — 언리얼 Mass 의 낮은 LOD 이동 자리). 지나는 자리의 타일이 오르고 그 너머가 이어지면 군중으로 순간이동해 세밀 이동으로
 *          돌아온다. 오브젝트는 `Transform` 이면 자리를, `CharacterController` 면 컨트롤러 자리를 옮긴다(내려간 셀에는 땅 충돌이 없다 — 물리로 걷지 않는다). `SteerOnly` 는 폰
 *          이동이 자리를 정하므로 가상 이동하지 않고 앞선 가장자리에서 기다린다.
 *
 *          대략 그래프가 없는 내비메시(스트리밍하지 않는 씬 · 런타임 베이크)는 먼 경로를 타지 않는다 — 모든 타일이 늘 끼워져 있다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/World/Navigation/NavClusterGraph.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Navigation/PathRequestQueue.h"
#include "Engine/World/Navigation/Scene/NavPathSolver.h"
#include "Engine/World/Object/Component/SceneTransformWrite.h"

namespace sw
{
    struct NavAgentTypeDef;
    struct NavConvexVolume;
    struct NavMeshSettings;
    struct StreamingCellBounds;
    struct WorldOrigin;

    class FrameJob;
    class INavCrowd;
    class INavMesh;
    class NavMeshAgentComponent;
    class NavMeshGeometry;
    class NavMeshObstacleComponent;
    class NavMeshSurfaceComponent;
    class SceneStreamingSubsystem;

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

    /** @brief 에이전트 하나의 `NavMeshState::writeAgentResult` 가 남긴 것입니다 — 오브젝트에 쓸 트랜스폼과, 게임 스레드가 이어서 할 일(`NavMeshState::finishAgentResult`)입니다. */
    struct NavAgentWriteResult
    {
        SceneTransformWrite _write;                     ///< 부모 없는 트랜스폼의 자리 · 회전(값 마스크 0 이면 쓸 것이 없다)
        bool                _bWritten{ false };         ///< 결과를 썼다 — 군중에 에이전트 상태가 없으면 false
        bool                _bArrived{ false };         ///< 이번에 닿았다 — 군중의 목표를 푼다
        bool                _bEnteredLink{ false };     ///< 이번에 링크에 올랐다 — 링크 종류를 찾는다
        bool                _bNeedsGameThread{ false }; ///< 워커가 쓸 수 없는 에이전트다(`NavMeshState::canWriteOnWorker`)
    };

    /** @class NavMeshState @brief 파일 머리말 참고. 자리는 내비메시와 같은 절대 자리이고, 에이전트 컴포넌트와 주고받는 자리만 로컬입니다. */
    class SW_API NavMeshState
    {
    public:
        class StreamTileSet;

        /**
         * @class TileBaker
         * @brief 타일 베이크의 입력(기하 · 덧칠 부피)과 재베이크 줄 · 워커 일입니다. 레벨 일부가 바뀌면 닿은 타일만 줄에 넣어 워커가 다시 굽고, 끝난 타일을 끼웁니다.
         * @details 입력은 공유 사본이라 새 입력으로 바꿔도 굽는 중인 일은 옛 것을 끝까지 읽는다. 게임 스레드에서 부르고, 내비메시를 마련하는 동안(`SceneNavigationSubsystem::MeshPreparation`)만 그 일을 맡은 워커 하나가 부른다.
         */
        class SW_API TileBaker
        {
        public:
            explicit TileBaker( INavMesh& navMesh );
            /** @brief 굽는 중인 일을 기다립니다 — 일이 내비메시와 입력을 읽고 있다. */
            ~TileBaker();

            TileBaker( const TileBaker& )            = delete;
            TileBaker& operator=( const TileBaker& ) = delete;

            /**
             * @brief 베이크 기하를 바꿉니다. 타일은 줄에 넣지 않습니다.
             * @details 줄에 선 입력(`NavMeshGeometry::queueMesh` · `queueInput`)은 워커가 풀고 공간 색인을 지으며, 이 기하로 굽는 일이 그 뒤에 돈다. 기하를 읽는 함수
             *          (`findGeometry` · `getTileInputHash`)는 스스로 기다린다 — 기다리지 않으려면 `isGeometryBusy` 를 먼저 본다. 넘긴 뒤에는 넘긴 쪽이 기하를 바로 읽지 않고 `findGeometry` 로 읽는다.
             *          앞서 넘긴 기하의 일이 아직 돌면 그 끝을 기다린다.
             */
            void setGeometry( shared_ptr<NavMeshGeometry> pGeometry );
            /** @brief `setGeometry` 와 같고, 옛 기하와 영역 해시가 다른 타일을 워커가 찾습니다. 찾은 타일은 `collectChangedTiles` 가 줄에 넣습니다. */
            void replaceGeometry( shared_ptr<NavMeshGeometry> pGeometry );
            /** @brief `replaceGeometry` 의 견주기가 끝났으면 바뀐 타일을 줄에 넣고 true 입니다. 견주기가 없거나 아직 돌면 false 입니다. */
            bool collectChangedTiles();
            /** @brief 넘긴 기하를 워커가 아직 풀고 있거나 견준 결과를 거두지 않았으면 true 입니다. 이때 새 기하를 넘기거나 해시를 읽으면 부른 스레드가 기다린다. */
            bool isGeometryBusy() const;
            /** @brief 이 뒤에 넘기는 기하마다 타일 입력 해시를 워커가 함께 잽니다(`getTileInputHash` — 쿠킹본 타일을 올리고 내리는 내비메시). */
            void enableTileInputHashes() { _bHashesTiles = SW_TRUE; }
            /** @brief 덧칠 부피(다시 베이크 방식의 장애물)를 바꿉니다. */
            void setVolumes( shared_ptr<const vector<NavConvexVolume>> pVolume ) { _pVolume = std::move( pVolume ); }

            /** @brief 타일을 줄에 넣습니다. 이미 줄에 있으면 넣지 않습니다. */
            void addTile( const int2& tile );
            /** @brief 상자 @p area 에 걸친 타일을 모두 줄에 넣습니다. */
            void addTilesOverlapping( const AABB& area );
            /** @brief 쿠킹 타일의 입력 해시와 지금 기하가 다른 타일을 줄에 넣습니다. 쿠킹본에 없는 타일은 그때 입력이 비었다. */
            void addTilesWithOtherInput( const NavMeshAssetEntry& entry );
            /** @brief 덧칠 부피가 타일에 닿으면 줄에 넣습니다(쿠킹본에는 장애물이 없다). */
            void addTileIfVolumeOverlaps( const int2& tile );

            /** @brief 구워 둔 타일을 모두 끼우고 통계를 적습니다. 하나라도 끼우지 못하면 false 입니다. */
            [[nodiscard]] bool installTiles( const vector<NavTileData>& listTile );
            /**
             * @brief 모든 타일을 지금 @p pGeometry 와 덧칠 부피로 굽고 통계를 적습니다. @p pOutListTile 이 있으면 구운 타일을 베껴 줍니다.
             * @return 못 구운 타일이 있으면 false 입니다. 그 자리만 비운다(통계의 `_failedTileCount`).
             */
            [[nodiscard]] bool bakeAllTiles( shared_ptr<NavMeshGeometry> pGeometry, vector<NavTileData>* pOutListTile );

            /** @brief 줄의 타일을 워커에 넘깁니다. 동시에 @p maxConcurrent 개(최소 1)까지, 같은 타일은 하나씩입니다. */
            void launch( uint32 maxConcurrent );
            /**
             * @brief 끝난 일의 타일을 내비메시에 끼웁니다(질의가 없는 구간에서만). @p streamTiles 에서 내려간 타일은 끼우지 않습니다.
             * @param inoutInstallBudget 이번 갱신에 더 끼워도 되는 타일 수. 끼울 때마다 줄고 0 이면 남은 것은 다음 갱신이 끼운다
             * @return 끼운 타일 수입니다.
             */
            uint32 applyFinished( const StreamTileSet& streamTiles, const NavMeshWriteAccess& access, uint32& inoutInstallBudget );
            /** @brief 넘긴 베이크와 `replaceGeometry` 의 견주기가 모두 끝날 때까지 기다립니다. 남은 일이 있을 때만 매니저를 부른다 — 인라인 경로 · 엔진 종료(`waitAll`) 뒤에는 매니저가 없어도 된다. */
            void wait() const;

            /** @brief 지금 기하에서 타일 @p tile 영역의 입력 해시(`NavMeshGeometry::computeRegionHash`)입니다. `enableTileInputHashes` 를 부른 내비메시만 묻습니다. 기하가 없으면 0 입니다. */
            uint64 getTileInputHash( const int2& tile ) const;
            /** @brief 지금 베이크 기하입니다. 아직 받지 않았으면 nullptr 입니다. */
            const NavMeshGeometry* findGeometry() const;
            /** @brief 마지막으로 모든 타일을 끼우거나 구운 때의 통계입니다. */
            const NavMeshBakeStats& getStats() const { return _bakeStats; }
            /** @brief 줄에 섰거나 굽는 중인 타일 수입니다. 거두지 않은 견주기는 바뀐 타일 수를 모르므로 하나로 셉니다. */
            uint32 getPendingCount() const;

        private:
            struct Job;
            struct IndexJob;

            /** @brief 기하를 바꾸고 색인 일(`IndexJob`)을 워커에 냅니다. @p bCompareTiles 면 옛 기하와 입력이 다른 타일도 찾습니다. */
            void launchIndex( shared_ptr<NavMeshGeometry> pGeometry, bool bCompareTiles );
            bool isTileInFlight( const int2& tile ) const;
            /** @brief `_pGeometry` 의 색인이 지어질 때까지 기다립니다. 남은 일이 있을 때만 매니저를 부른다(`wait` 과 같다). */
            void waitForIndex() const;

        private:
            INavMesh*                                 _pNavMesh;
            shared_ptr<const NavMeshGeometry>         _pGeometry; ///< 게임 스레드가 색인을 읽기 전에 `waitForIndex` 를 부른다
            unique_ptr<IndexJob>                      _pIndexJob; ///< `_pGeometry` 의 색인 짓기. 모든 타일을 그 자리에서 구웠으면 없다
            shared_ptr<const vector<NavConvexVolume>> _pVolume;
            vector<int2>                              _listDirtyTile;   ///< 다시 베이크할 타일(알린 차례)
            unordered_set<uint64>                     _uniqueDirtyTile; ///< `_listDirtyTile` 에 든 타일 — 중복 검사가 줄 길이에 비례하지 않게
            vector<int2>                              _listTileScratch; ///< `addTilesOverlapping` 이 되풀이해 쓰는 칸
            vector<unique_ptr<Job>>                   _listJob;
            TaskGroupHandle                           _indexTaskGroup; ///< 색인 짓기. 굽기와 갈라 두어 색인만 기다린다
            TaskGroupHandle                           _bakeTaskGroup;  ///< 이 줄이 낸 베이크 태스크 전부(일마다 태스크 그룹을 따로 만들지 않는다 — 언리얼 FGraphEventArray 처럼 주인 하나가 묶는다)
            NavMeshBakeStats                          _bakeStats;
            uint8                                     _bHashesTiles : 1; ///< 기하마다 타일 입력 해시를 잰다(`enableTileInputHashes`)
        };

        /**
         * @class StreamTileSet
         * @brief 스트리밍 씬에서 쿠킹본 타일들의 자리 · 구간 · 단계와, 오르지 않은 구역을 지나는 먼 경로입니다. 씬 셀과 같은 원점 · 반경으로 올리고 내립니다. 비면 모든 타일이 늘 끼워져 있다.
         * @details 질의(`findPath` · 계획)는 워커에서 불러도 된다 — 타일 단계는 질의를 수확한 뒤(쓰기 증표)에만 바뀐다.
         */
        class SW_API StreamTileSet
        {
        public:
            /** @brief 계획 하나 — 지나갈 클러스터 열과 앞선 자리입니다. */
            struct RoutePlan
            {
                vector<uint32> _listCluster;   ///< 시작 클러스터 … 목적지 클러스터
                uint32         _frontier{ 0 }; ///< 시작부터 타일이 이어 오른 마지막 자리(`_listCluster` 안). `_bStartLoaded` 가 false 면 뜻이 없다
                bool           _bStartLoaded{ false };

                /** @brief 목적지 클러스터까지 이어 올라 있으면 true 입니다(세밀 경로 하나로 간다). */
                bool isLoadedToGoal() const { return _bStartLoaded && _listCluster.empty() == false && _frontier + 1 == _listCluster.size(); }
            };

            explicit StreamTileSet( INavMesh& navMesh );
            ~StreamTileSet();

            StreamTileSet( const StreamTileSet& )            = delete;
            StreamTileSet& operator=( const StreamTileSet& ) = delete;

            /** @brief 쿠킹본 항목 @p entry(@p pAsset 의 것)에서 걸을 곳이 있는 타일의 자리와 대략 그래프를 둡니다. 타일은 다음 갱신부터 원점 둘레로 오릅니다. */
            void install( shared_ptr<const NavMeshAsset> pAsset, const NavMeshAssetEntry& entry, string_view assetPath );
            /**
             * @brief 타일을 씬 셀과 같은 원점 · 반경(@p streaming)으로 올리고 내립니다 — Recast/Detour 의 타일 단위 `addTile` · `removeTile`(`INavMesh::replaceTile`).
             * @details 멀어진 타일은 빼고(군중 · 경로 질의는 빠진 타일을 기존 "경로 없음" 으로 받는다), 다가온 타일은 구간을 비동기로 읽어 다음 갱신 이후에 끼운다. 입력이 쿠킹 때와
             *          다르거나 끼운 타일에 장애물이 닿으면 @p tileBaker 의 줄에 넣는다. 결정적 실행은 읽기를 그 자리에서 기다린다. `addChangedBounds` 로 받은 구역의 타일은 입력 해시를 다시 견준다.
             *          타일 입력 해시를 읽으므로 기다리지 않으려면 `TileBaker::isGeometryBusy` 가 false 일 때 부른다.
             * @param inoutInstallBudget 이번 갱신에 더 끼워도 되는 타일 수(`TileBaker::applyFinished` 와 함께 쓴다)
             */
            void update( const SceneStreamingSubsystem& streaming, const WorldOrigin& worldOrigin, TileBaker& tileBaker, const NavMeshWriteAccess& access, uint32& inoutInstallBudget );
            /** @brief 오르내린 셀을 넣은 기하를 `TileBaker` 에 넘겼습니다 — 그 셀들의 구역을 다음 `update` 까지 쌓아 둡니다. */
            void addChangedBounds( span<const StreamingCellBounds> listChangedBounds );
            /** @brief 기하는 넘겼지만 타일이 아직 새 입력과 견주지 않은 구역이 있으면 true 입니다. */
            bool hasPendingBounds() const;

            /**
             * @brief 계층 경로 — 동기 질의(`SceneNavigationSubsystem::findStreamingPath` · 경로 감시 값)와 비동기 요청(`NavPathSolver`)이 함께 지나는 하나뿐인 길입니다.
             * @details 목적지까지 타일이 이어 올라 있거나 대략 그래프가 없으면 세밀 경로 그대로다. 아니면 @p outPath 는 앞선 타일 가장자리까지의 세밀 경로이고
             *          그 너머는 `NavPath::_listCoarsePoint` 이며 결과는 `Partial` 이다(시작 타일이 내려가 있으면 세밀 경로는 시작 한 점). @p searchExtent · @p filter 는 세밀 경로의
             *          것이다(요청자의 거름 사본).
             */
            NavPathStatus findPath( const float3& start, const float3& end, const float3& searchExtent, const NavQueryFilter& filter, NavPath& outPath ) const;
            /** @brief @p start 에서 @p end 까지의 클러스터 열과 앞선 자리를 정합니다. 대략 그래프가 없거나 두 끝의 클러스터가 없거나 이어지지 않으면 false 입니다. */
            [[nodiscard]] bool tryPlanRoute( const float3& start, const float3& end, RoutePlan& outPlan ) const;
            /** @brief 앞선 클러스터에서 다음 클러스터 쪽 타일 가장자리의 내비메시 위 점입니다(목적지까지 이어졌으면 @p end). 붙이기는 @p searchExtent · @p filter 로 한다(워커는 요청의 사본을 넘긴다 — 종류의 거름은 게임 스레드가 바꾼다). */
            float3 computeFrontierTarget( const RoutePlan& route, const float3& end, const float3& searchExtent, const NavQueryFilter& filter ) const;
            /** @brief 앞선 자리 너머의 대략 점(클러스터 중심들 · 마지막은 @p end)을 @p outListPoint 에 채웁니다. @p firstIndex 부터입니다. */
            void collectCoarsePoints( const RoutePlan& route, uint32 firstIndex, const float3& end, vector<float3>& outListPoint ) const;

            /** @brief 스트리밍하는 타일이 없으면(모든 타일이 늘 끼워져 있으면) true 입니다. */
            bool isEmpty() const;
            /** @brief 대략 그래프로 먼 경로를 푸는 내비메시(스트리밍 쿠킹본)면 true 입니다. */
            bool usesRoutes() const { return isEmpty() == false && _clusterGraph.isEmpty() == false; }
            /** @brief @p position 의 타일이 끼워져 있으면 true 입니다(스트리밍하지 않는 내비메시는 늘 true). */
            bool isPositionLoaded( const float3& position ) const;
            /** @brief 타일의 스트리밍 단계입니다. 걸을 곳이 없는 자리 · 스트리밍하지 않으면 빈 값입니다. */
            [[nodiscard]] optional<AsyncLoadState> findTileState( int32 tileX, int32 tileZ ) const;
            /** @brief 걸을 곳 있는 타일 수입니다. */
            uint32 getTileCount() const;
            /** @brief 단계가 @p state 인 타일 수입니다(진단). */
            uint32 countTiles( AsyncLoadState state ) const;
            /** @brief 쿠킹본의 대략 그래프입니다. */
            const NavClusterGraph& getClusterGraph() const { return _clusterGraph; }

        private:
            struct Tile;

            bool isTileLoaded( int32 tileX, int32 tileZ ) const;
            /** @brief 자리의 클러스터 — 제 타일에 없으면(걸을 곳 밖 · 덩어리 경계) 여덟 이웃 타일에서 중심이 가장 가까운 것입니다. */
            uint32 findNearbyCluster( const float3& position ) const;
            /** @brief 쿠킹본 타일을 구간으로 읽기 시작합니다 — 메모리 쿠킹본이면 그 자리에서 결과를 채운다. */
            [[nodiscard]] bool startRead( Tile& inoutTile, Priority priority ) const;
            /** @brief 타일의 입력이 쿠킹 때와 같으면 쿠킹본 타일을 읽고, 다르면 그 타일만 지금 기하로 다시 굽게 합니다(이웃 타일은 쿠킹본 그대로). */
            void resolveInput( Tile& inoutTile, uint64 inputHash, Priority priority, TileBaker& tileBaker ) const;
            /** @brief 읽기가 끝났고 @p inoutInstallBudget 이 남았으면 타일을 끼웁니다. 읽는 동안 입력이 바뀌었거나 장애물이 닿으면 @p tileBaker 의 줄에 넣습니다. */
            void installRead( Tile& inoutTile, TileBaker& tileBaker, uint32& inoutInstallBudget ) const;
            /** @brief 타일을 내비메시에서 빼고 `Idle` 로 돌립니다. */
            void unload( Tile& inoutTile ) const;

        private:
            INavMesh*                      _pNavMesh;
            vector<Tile>                   _listTile;          ///< (Z, X) 순
            vector<StreamingCellBounds>    _listPendingBounds; ///< 기하는 넘겼지만 타일이 아직 견주지 않은 구역(`addChangedBounds`)
            NavClusterGraph                _clusterGraph;      ///< 오르지 않은 구역을 지나는 먼 경로를 정한다
            shared_ptr<const NavMeshAsset> _pAsset;            ///< 타일 자리 · 구간을 준 쿠킹본(메모리 쿠킹본이면 타일 바이트도 여기 있다)
            string                         _assetPath;         ///< 타일을 구간으로 읽는 쿠킹본의 에셋 id
        };

        /** @class ObstacleCache @brief 장애물 캐시(`NavObstacleMode::TileCache`)에 넣은 장애물들입니다. 다시 베이크 방식의 내비메시에서는 아무 일도 하지 않습니다(그 장애물은 `TileBaker` 의 덧칠 부피다). */
        class SW_API ObstacleCache
        {
        public:
            explicit ObstacleCache( INavMesh& navMesh )
                : _pNavMesh{ &navMesh }
                , _listEntry{}
            {
            }

            ObstacleCache( const ObstacleCache& )            = delete;
            ObstacleCache& operator=( const ObstacleCache& ) = delete;

            /** @brief 장애물을 장애물 캐시로 다루면 true 입니다(덧칠 부피 없이 베이크한다). */
            bool isUsed() const;
            /** @brief 장애물을 지금 자세로 넣습니다. 타일은 다음 `update` 가 층에서 다시 짓습니다. */
            void add( const NavMeshObstacleComponent& obstacle );
            /** @brief 장애물을 뺍니다(든 적 없으면 할 일이 없다). */
            void remove( const NavMeshObstacleComponent& obstacle );
            /** @brief 쌓인 장애물 요청을 처리합니다(끝난 베이크 끼우기와 같은 자리 — 질의가 없는 동안). */
            void update( float32 deltaSeconds, const NavMeshWriteAccess& access );
            /** @brief 쌓인 요청과 다시 지을 타일을 할 일이 없을 때까지 처리합니다. 그 자리에서 끝내는 길(`flushTileBakes`)과 리플레이 키를 뜨거나 입힌 뒤 첫 갱신이 씁니다. */
            void finish( const NavMeshWriteAccess& access );

        private:
            struct Entry
            {
                const NavMeshObstacleComponent* _pObstacle{ nullptr };
                NavObstacleRef                  _ref{ 0 };
            };

            INavMesh*     _pNavMesh;
            vector<Entry> _listEntry;
        };

        /** @param pSurface 이 종류를 맡는 표면. 없으면 nullptr 이고 기본 규칙으로 기하를 모은다 */
        NavMeshState( const NavAgentTypeDef& agentType, const NavMeshSurfaceComponent* pSurface, const NavQueryFilter& filter );
        ~NavMeshState();

        NavMeshState( const NavMeshState& )            = delete;
        NavMeshState& operator=( const NavMeshState& ) = delete;

        /** @brief 빈 타일 격자를 @p bounds 위에 깝니다. */
        [[nodiscard]] bool initializeGrid( const NavAgentTypeDef& agentType, const NavMeshSettings& settings, const AABB& bounds );
        /** @brief 쿠킹본 항목 @p entry(@p pAsset 의 것)로 격자를 깔고 타일을 모두 끼우거나, @p bStreamTiles 면 원점 둘레로 올릴 자리만 둡니다. */
        [[nodiscard]] bool installCooked( const NavAgentTypeDef& agentType, const NavMeshSettings& settings, shared_ptr<const NavMeshAsset> pAsset, const NavMeshAssetEntry& entry, string_view assetPath, bool bStreamTiles );
        /** @brief 이 내비메시 위의 군중을 답니다. */
        void setCrowd( unique_ptr<INavCrowd> pCrowd );
        /** @brief 질의 · 군중의 거름을 바꿉니다. 이미 넘긴 경로 요청은 넘길 때의 사본으로 끝난다(`NavPathSolver::Job::_filter`). 군중 진행이 끝난 뒤에 부릅니다. */
        void setFilter( const NavQueryFilter& filter );
        /** @brief 표면이 사라졌으면(@p surface 가 이 종류의 표면이면) 참조를 끊습니다. */
        void clearSurface( const NavMeshSurfaceComponent& surface );

        /** @brief 에이전트를 군중에 넣거나(처음) 요청 · 자리를 맞춥니다(게임 스레드). */
        void syncAgent( NavMeshAgentComponent& agent );
        /** @brief 에이전트를 군중에서 뺍니다(군중 진행이 끝난 뒤). */
        void removeAgent( NavMeshAgentComponent& agent );
        /** @brief 에이전트가 있으면 군중을 @p deltaTime 만큼 진행하는 일을 @p job 에 넘깁니다. 그 일이 끝날 때까지 게임 스레드는 이 군중을 만지지 않는다. */
        void launchCrowdUpdate( FrameJob& job, float32 deltaTime );
        /**
         * @brief `writeAgentResult` 를 워커에서 불러도 되는 에이전트면 true 입니다 — 자기 칸 · 자기 결과 · 자기 컨트롤러의 잠근 입력 칸만 쓴다.
         * @details 가상 이동(군중을 옮긴다) · 부모 있는 트랜스폼(세터) · 링크를 건너는 컨트롤러 방식(컨트롤러를 군중의 자리로 옮긴다)은 게임 스레드 몫이다.
         *          링크 위인지는 진행이 끝난 군중의 지금 상태로 본다 — 지난 갱신의 칸(`isOnOffMeshLink`)으로 보면 이번에 오른 에이전트를 놓친다.
         */
        [[nodiscard]] bool canWriteOnWorker( const NavMeshAgentComponent& agent ) const;
        /**
         * @brief 군중이 낸 자리 · 속도 · 상태를 에이전트에 쓰고, 방식에 따라 오브젝트를 옮기거나 컨트롤러에 속도를 넘깁니다. 이어서 `finishAgentResult` 를 불러야 합니다.
         * @details 오브젝트의 자리(`Transform` 방식) · 몸 돌리기는 부모 없는 트랜스폼이면 결과의 `_write` 에 싣는다(월드가 곧 로컬) — 부모가 있으면
         *          세터로 바로 쓴다(월드를 부모 기준으로 풀어야 한다). 쓰기를 적용한 뒤 에이전트의 `recordWrittenTransform` 을 불러야 다음 갱신이 자기 쓰기를 바깥 이동으로 보지 않는다.
         */
        [[nodiscard]] NavAgentWriteResult writeAgentResult( NavMeshAgentComponent& agent, float32 deltaTime );
        /** @brief `writeAgentResult` 가 남긴 게임 스레드 일(군중 목표 풀기 · 링크 종류 찾기)을 합니다. */
        void finishAgentResult( NavMeshAgentComponent& agent, const NavAgentWriteResult& result );

        /** @brief 기하를 바꾼 뒤 워커가 찾은 바뀐 타일을 재베이크 줄에 넣고(`TileBaker::collectChangedTiles`), 그 기하가 경계 밖이면 경고합니다. */
        void collectChangedTiles();
        /** @brief `collectChangedTiles` 뒤에 줄의 타일을 워커에 넘깁니다(`TileBaker::launch`). */
        void launchTileBakes( uint32 maxConcurrent );
        /** @brief 지금 기하가 내비메시 경계 밖이면 경고합니다 — 경계는 마련할 때 정해져 그 밖의 기하는 내비메시에 들지 못한다(표면에 경계 상자를 주면 지금 기하와 무관하게 선다). */
        void warnGeometryOutside( const NavMeshGeometry& geometry ) const;
        /** @brief 지금 내비메시로 쿠킹본 항목(해시 · 경계 · 타일 · 대략 그래프)을 채웁니다. 못 구운 타일이 있으면 false 입니다 — 구멍 난 쿠킹본을 쓰지 않는다. */
        [[nodiscard]] bool tryMakeCookedEntry( NavMeshAssetEntry& outEntry ) const;

        const hashed_string&           getAgentType() const { return _agentType; }
        const NavMeshSurfaceComponent* findSurface() const { return _pSurface; }
        INavMesh&                      getNavMesh() { return *_pNavMesh; }
        const INavMesh&                getNavMesh() const { return *_pNavMesh; }
        /** @brief 이 내비메시 위의 군중입니다. 만들지 못했으면 nullptr 입니다. */
        INavCrowd*            findCrowd() const { return _pCrowd.get(); }
        TileBaker&            getTileBaker() { return _tileBaker; }
        StreamTileSet&        getStreamTiles() { return _streamTiles; }
        const StreamTileSet&  getStreamTiles() const { return _streamTiles; }
        ObstacleCache&        getObstacleCache() { return _obstacleCache; }
        const NavQueryFilter& getFilter() const { return _filter; }
        /** @brief 질의가 자리를 내비메시에 붙이는 반 크기입니다(종류의 몸 크기로 정한다). */
        const float3& getSearchExtent() const { return _searchExtent; }
        /** @brief 쿠킹본에서 읽었으면 true 입니다. */
        bool isLoadedFromCooked() const { return _bFromCooked == SW_TRUE; }

    private:
        /** @brief 군중 진행 일의 본문(워커)입니다. 군중 자신과 내비메시(읽기)만 만진다. */
        void updateCrowd() const;

        /** @brief 먼 경로 — 판 번호가 바뀌었거나 가상 이동이 오른 타일에 들었으면 다시 계획하게 표시합니다(`_bDestinationDirty`). */
        void refreshAgentRoute( NavMeshAgentComponent& agent, const float3& currentPosition ) const;
        /** @brief 먼 경로 — 목적지 요청을 계획대로 군중(세밀) · 중간 목표 · 가상 이동 가운데 하나로 넣습니다. */
        void requestAgentRoute( NavMeshAgentComponent& agent, const float3& currentPosition );
        /** @brief 에이전트의 먼 경로 점(`_listRoutePoint`, 로컬)을 @p route 의 @p firstIndex 부터의 대략 점으로 채웁니다(마지막은 목적지). */
        void collectAgentRoutePoints( NavMeshAgentComponent& agent, const StreamTileSet::RoutePlan& route, uint32 firstIndex ) const;
        /** @brief 가상 이동으로 바꿉니다 — 군중 목표를 지우고 @p route 의 @p firstIndex 너머 대략 점을 따라간다. */
        void enterVirtualMove( NavMeshAgentComponent& agent, const StreamTileSet::RoutePlan& route, uint32 firstIndex, const float3& currentPosition );
        /** @brief 가상 이동을 @p deltaTime 만큼 진행하고 자리를 씁니다(부모 없는 트랜스폼은 @p inoutWrite 에 싣는다). 마지막 점에 닿으면 도착입니다. 군중을 옮기므로 게임 스레드만 부릅니다. */
        void writeVirtualResult( NavMeshAgentComponent& agent, float32 deltaTime, SceneTransformWrite& inoutWrite );

    private:
        hashed_string                  _agentType;
        const NavMeshSurfaceComponent* _pSurface;
        unique_ptr<INavMesh>           _pNavMesh; ///< 아래 조각들이 가리킨다 — 먼저 선언해 나중에 놓는다
        unique_ptr<INavCrowd>          _pCrowd;
        TileBaker                      _tileBaker;
        StreamTileSet                  _streamTiles;
        ObstacleCache                  _obstacleCache;
        NavQueryFilter                 _filter;
        AABB                           _bounds;
        float3                         _searchExtent;
        float32                        _crowdDeltaTime; ///< 워커에 넘긴 군중 진행의 시간
        uint8                          _bFromCooked : 1;
        uint64                         _routeReplanCount; ///< 먼 경로의 중간 목표 · 가상 이동을 새로 정한 수(누적, 진단 — 디버그 보기가 읽는다)
    };
} // namespace sw
