/**
 * @file SceneNavigationSubsystem.h
 * @brief 씬 하나의 내비게이션 — 에이전트 종류마다 내비메시 · 군중, 기하 모으기, 베이크(쿠킹본 · 런타임), 장애물 · 파괴의 타일 재베이크, 에이전트 갱신입니다.
 * @details 씬 서브시스템(`ISceneSubsystem`)입니다. 이 .cpp 의 `SW_SCENE_SUBSYSTEM` 줄로 매니저마다 하나 생기고, 매니저는 `Navigation` 단계(PrePhysics ·
 *          DuringPhysics 틱 결과 적용 뒤, 애니메이션 · 물리 앞 — 에이전트가 캐릭터 컨트롤러에 넘긴 속도가 이번 물리에 든다)에서 `update` 만 부릅니다.
 *          얻기는 `manager.getSubsystem<SceneNavigationSubsystem>()` 입니다. 언리얼 `UNavigationSystemV1` + `ARecastNavMesh` + `UCrowdManager` 를 씬 단위로 묶은 자리입니다.
 *
 *          갱신 한 번(게임 스레드, `Navigation` 단계): ⓪ 지난 프레임에 넘긴 비동기 경로 질의를 수확한다(결과가 칸에 든다 — 이것이 내비메시 쓰기 증표
 *          `NavMeshWriteAccess` 를 낸다) ① 플레이 중이면 표면 · 에이전트가 쓰는 에이전트 종류의 내비메시를 마련한다(표면이 맡는 종류만 — 소스 · 쿠킹 실행이 같다.
 *          쿠킹본이 맞으면 읽고, 아니면 모든 타일을 워커로 베이크하고 못 구운 타일은 비운다) ② 장애물이 움직였으면 옛 · 새 자리를, 파괴 · 수정자가 알린 자리를(`invalidateArea`) 타일로 바꿔 재베이크 줄에 넣는다 ③ 끝난 재베이크
 *          결과를 끼우고(증표가 있어야 한다), 줄의 타일을 워커에 넘긴다(동시에 `_maxConcurrentTileBakeCount` 개까지, 같은 타일은 하나씩) ④ 에이전트 요청(목적지 · 멈춤 ·
 *          순간이동)과 자리(컨트롤러가 옮긴 자리)를 군중에 넣고, 이번 프레임까지 쌓인 경로 요청을 워커에 넘긴다 ⑤ 군중 진행을 종류마다 워커 일로 넘긴다.
 *          ⑥ 결과를 오브젝트 · 컨트롤러에 쓰는 것은 `FlushPostAnimation` 단계 본문 앞의 `completeFrameJob` 이다(⑤ 를 기다린 뒤) — 그 사이 `Animation` 단계가
 *          군중과 겹쳐 돈다. 군중 일이 읽고 쓰는 것은 군중 자신과 내비메시(읽기)뿐이다(등록 줄의 접근 `Navigation` 쓰기). 군중 결과는 일 하나가 종류 하나를
 *          통째로 진행해 스레드 · 일의 수와 상관없이 같다(결정적).
 *
 *          질의: 대상 수에 비례해 도는 경로는 `requestPath` 로 줄에 세우고 다음 갱신 뒤에 `takePathResult` 로 받는다(⓪ 이 수확한다 — 요청한 틱이 PrePhysics 면 다음
 *          프레임, PostPhysics 면 그다음 프레임의 PostPhysics 틱부터 보인다). 한 번 묻는 질의(`findPath` · `tryGetNearestPoint` · `raycast` — 감시 값 · 도구 · 이벤트 하나)는
 *          동기로 어느 틱에서든 부를 수 있다(스레드마다 질의 객체, 타일 교체는 ③ 에서만 하므로 틱과 겹치지 않는다). 아직 베이크하지 않은 종류면 실패한다. 베이크는 갱신이
 *          한다(`ensureNavMesh` 는 게임 스레드에서 지금 베이크한다). 에이전트(`NavMeshAgentComponent`)의 경로는 군중이 자기 경로 줄(Detour `dtPathQueue`)로 ⑤ 안에서
 *          구한다 — 군중 진행이 워커로 가면서 그 경로 찾기도 게임 스레드를 떠났다.
 *
 *          이 클래스는 알린 영역 · 종류별 내비메시 마련(쿠킹본 · 전체 베이크) · 질의 · 갱신 순서만 갖습니다. 내비메시 하나의 상태와 규칙(타일 굽기 · 스트리밍 타일과 먼 경로 ·
 *          장애물 캐시 · 군중과 에이전트 사이)은 `NavMeshState`, 기하 모으기는 `NavGeometryCollector`, 디버그 그리기는 `NavDebugView`(값 멤버)입니다. 모두 비가상 직접 호출입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Navigation/PathRequestQueue.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/NavMeshStateTable.h"
#include "Engine/World/Navigation/Scene/NavPathSolver.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NavAgentWriteResult;
    struct SceneTransformWrite;
    struct WorldOrigin;

    class ComponentRegistry;
    class GameObject;
    class GameObjectManager;
    class INavCrowd;
    class INavGeometrySource;
    class INavMesh;
    class IPhysicsDebugRenderer;
    class NavMeshAgentComponent;
    class NavMeshGeometry;
    class NavMeshLinkComponent;
    class NavMeshObstacleComponent;
    class NavMeshState;
    class NavMeshSurfaceComponent;
    class NavMeshWriteAccess;
    class Subscription;

    /** @brief 디버그 그리기에서 무엇을 그릴지입니다(디버그 HUD 범주 `navmesh` · `navagents` · `navobstacles` · `navstream` 이 고른다). */
    ENUM( Flags )
    enum class NavDebugDrawFlag : uint32
    {
        None     = 0,
        Mesh     = 1u << 0, ///< 폴리곤 테두리
        Path     = 1u << 1, ///< 에이전트 경로(모퉁이)
        Velocity = 1u << 2, ///< 에이전트 실제 · 원한 속도
        Obstacle = 1u << 3, ///< 장애물 발자국
        /** @brief 스트리밍 월드의 대략 그래프(클러스터 · 간선, 타일이 오른 클러스터는 초록 · 읽는 중 노랑 · 내려감 회색)와 에이전트의 먼 경로(중간 목표 · 대략 점). */
        Cluster = 1u << 4,
    };

    /**
     * @class NavDebugView
     * @brief 내비게이션 디버그 그리기 — 폴리곤 테두리 · 경로 · 속도 · 장애물을 선으로 내고, 걷는 면 · 경로 띠를 씬 오브젝트(`NavMeshDebugView`)의 메시로 짓습니다.
     * @details `SceneNavigationSubsystem` 의 값 멤버입니다. 무엇을 그릴지는 `NavDebugDrawFlag`가 정한다(디버그 HUD 범주). 게임 스레드, 씬 틱 밖에서 부릅니다(`DebugHUDSubsystem::drawSections`).
     */
    class SW_API NavDebugView
    {
    public:
        NavDebugView() = default;

        /** @brief @p flags(`NavDebugDrawFlag`)의 선(테두리 · 경로 · 속도 · 장애물 · 대략 그래프와 먼 경로)을 로컬 월드로 냅니다(내비메시 · 군중의 절대 자리는 @p origin 으로 옮긴다). */
        static void drawLines( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listState,
                               const ComponentRegistry& registry );
        /**
         * @brief @p bShown 이고 내비메시가 있으면 걷는 면(영역 색 · 폴리곤마다 명암 — 내비메시 판이 바뀐 때만 다시 짓는다)과 에이전트 경로 띠를
         *        메시 하나씩으로 지어 씬의 오브젝트(베이크에서 빠진다)에 걸고, 아니면 그 오브젝트를 지웁니다.
         */
        void updateSolidView( GameObjectManager& manager, bool bShown, const vector<unique_ptr<NavMeshState>>& listState );

    private:
        /** @brief 대략 그래프(클러스터 · 간선 — 타일 스트리밍 단계 색)와 에이전트의 먼 경로를 선으로 냅니다(`NavDebugDrawFlag::Cluster`). */
        static void drawClusterGraph( IPhysicsDebugRenderer& renderer, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listState,
                                      const ComponentRegistry& registry );

    private:
        /** @brief 걷는 면 메시를 지은 내비메시와 그 판(`INavMesh::getRevision`)입니다. */
        struct BuiltRevision
        {
            const INavMesh* _pNavMesh;
            uint32          _revision;

            bool operator!=( const BuiltRevision& other ) const { return _pNavMesh != other._pNavMesh || _revision != other._revision; }
            bool operator==( const BuiltRevision& other ) const { return ( *this != other ) == false; }
        };

    private:
        vector<BuiltRevision> _listSurfaceRevision; ///< 걷는 면을 지은 때의 판
        GameObjectHandle      _surfaceObject;       ///< 걷는 면 오브젝트
        GameObjectHandle      _pathObject;          ///< 경로 띠 오브젝트
    };

    /** @class SceneNavigationSubsystem @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    class SW_API SceneNavigationSubsystem : public ISceneSubsystem
    {
    public:
        /** @brief 에이전트 종류 하나의 스트리밍 길찾기 상태입니다(디버그 HUD `navstream` · 감시 값). */
        struct NavStreamStats
        {
            hashed_string _agentType{};
            uint32        _clusterCount{ 0 }; ///< 대략 그래프의 클러스터 수(0 이면 먼 경로를 쓰지 않는다)
            uint32        _clusterEdgeCount{ 0 };
            uint32        _streamTileCount{ 0 }; ///< 쿠킹본의 걸을 곳 있는 타일 수(내비 데이터 청크)
            uint32        _loadedTileCount{ 0 };
            uint32        _loadingTileCount{ 0 };
            uint32        _failedTileCount{ 0 };
            uint32        _coarseRouteAgentCount{ 0 }; ///< 중간 목표로 가는 에이전트 수
            uint32        _virtualAgentCount{ 0 };     ///< 내려간 타일 위를 가상 이동하는 에이전트 수
            uint64        _replanCount{ 0 };           ///< 먼 경로를 새로 정한 수(누적)
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 0 );
        /** @brief 서브시스템 이름입니다(씬 범위의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "SceneNavigationSubsystem", MemoryTag::Navigation );

        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();

        /** @brief @p manager 의 기하를 모으는 내비게이션을 만듭니다(레지스트리가 매니저마다 부른다). */
        explicit SceneNavigationSubsystem( GameObjectManager& manager );
        ~SceneNavigationSubsystem() override;

        SceneNavigationSubsystem( const SceneNavigationSubsystem& )            = delete;
        SceneNavigationSubsystem& operator=( const SceneNavigationSubsystem& ) = delete;

        /** @brief 베이크하던 일을 기다리고 내비메시 · 군중을 모두 놓고, 컴포넌트가 든 군중 · 장애물 상태를 처음으로 돌립니다. */
        void      onSceneCleared() override;
        FrameJob* findFrameJob() override { return &_crowdJob; }

        /** @brief 쿠킹본을 직접 줍니다(테스트 · 도구). 주면 에셋(`<씬>.navmesh`)을 찾지 않고 이것을 씁니다. */
        void setCookedAsset( shared_ptr<const NavMeshAsset> pAsset ) { _pCookedAsset = std::move( pAsset ); }
        /** @brief 설정 표를 덮습니다(테스트 · 게임). 정하지 않으면 처음 쓸 때 엔진 기본 표(`NavMeshSettings::getLoaded`)를 복사합니다. 이미 베이크한 내비메시는 버린다. */
        void setSettings( const NavMeshSettings& settings );
        /** @brief 설정 표입니다(덮지 않았으면 엔진 기본 표). */
        const NavMeshSettings& getSettings() const;

        /** @brief 갱신 한 번 — 파일 머리말의 순서(⓪ ~ ⑤)입니다. 게임 스레드에서 매니저가 부릅니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 워커에 넘긴 군중 진행을 기다리고 결과(⑥)를 오브젝트 · 컨트롤러에 씁니다(`FlushPostAnimation` 단계 본문 앞, 게임 스레드). 넘긴 것이 없으면 할 일이 없습니다. */
        void completeFrameJob() override;
        /**
         * @brief 리플레이 키가 싣는 내비게이션 상태를 씁니다 — 에이전트마다 주인 오브젝트 id 와 이동 결과 칸 · 군중 상태(`NavMeshAgentComponent::SimulationState`), 주인 id 차례.
         * @details 씬 스냅숏은 목적지만 싣는다. 군중의 통로 · 속도 · 목표 요청이 빠지면 되돌린 에이전트가 경로를 처음부터 찾고 속도 0 에서 출발해 기록과 갈린다.
         *          군중 진행을 워커에 넘긴 채(⑤ 뒤 ⑥ 앞)면 컴포넌트 칸과 군중이 다른 틱이라 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool writeSimulationState( vector<uint8>& outBytes ) const;
        /**
         * @brief `writeSimulationState` 의 짝입니다. 씬 스냅숏 복원(오브젝트와 감독이 다시 세운 파생 오브젝트) 뒤에 불린다. 군중 상태는 다음 갱신이 에이전트를 군중에 넣을 때 입힌다.
         * @details 문맥의 id 표에 없는 오브젝트는 스냅숏이 싣지 않아 다시 서지 않은 것이라 건너뛴다.
         * @return 짝지은 오브젝트에 에이전트가 없거나 바이트가 깨졌으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context );
        /** @brief 씬 원본 경로를 받아 쿠킹한 내비메시(`<씬>.navmesh`)를 찾는 이름으로 둡니다(`setSourcePath`). */
        void onSceneLoading( string_view sourcePath ) override { setSourcePath( sourcePath ); }
        /**
         * @brief 월드 원점이 옮겨졌습니다 — 에이전트가 든 자리와 링크가 알린 영역(모두 로컬)을 같은 만큼 옮긴다.
         * @details 내비메시 타일 · 군중 · 장애물 부피 · 대략 그래프는 절대 자리(쿠킹 · 베이크한 자리)라 옮기지 않는다 — 이 클래스의 질의 · 영역 · 요청이 로컬 자리를 받아 안에서 절대로 옮기고
         *          결과를 로컬로 돌려준다(`WorldOrigin`). Detour 의 타일 원점은 옮길 수 없고(언리얼은 엔진 사본의 `dtNavMesh::applyWorldOffset`), 스트리밍으로 오르는 쿠킹 타일도 절대라 이 길이 하나다.
         */
        void onWorldOriginShifted( const float3& delta ) override;

        // 에이전트 · 표면 · 장애물 · 링크는 컴포넌트 레지스트리(`SW_REGISTERED_COMPONENT`, 등록 순서)에서 찾는다. 아래 알림은 목록 밖에 상태가 있는 것만이고
        // 컴포넌트의 `onRegister` · `onUnregister` 가 부른다.
        /** @brief 에이전트가 들어왔습니다. 복원한 슬롯을 든 채 다시 든 것이면 다음 갱신이 먼저 군중에 넣습니다. */
        void onAgentRegistered( const NavMeshAgentComponent& agent );
        /** @brief 에이전트를 군중에서 뺍니다(컴포넌트가 남으면 플레이를 다시 시작할 때 다시 든다). */
        void releaseAgent( NavMeshAgentComponent* pAgent );
        /** @brief 표면이 들어왔습니다. 표면이 없어 실패로 둔 종류 가운데 이 표면이 맡는 것을 다시 마련합니다. */
        void onSurfaceRegistered( const NavMeshSurfaceComponent& surface );
        /** @brief 표면이 빠졌습니다. 그 표면으로 마련한 내비메시의 참조를 끊습니다. */
        void onSurfaceUnregistered( const NavMeshSurfaceComponent& surface );
        /** @brief 장애물을 내비메시에서 뺍니다(다시 베이크 방식은 그 자리를 알리고, 캐시 방식은 캐시 장애물을 뺀다). */
        void releaseObstacle( NavMeshObstacleComponent& obstacle );
        /** @brief 기하 소스를 올리고 그 구독을 돌려줍니다. 구독이 사라지면 빠집니다. nullptr 이거나 이미 올라 있으면 빈 구독입니다. */
        [[nodiscard]] Subscription registerGeometrySource( INavGeometrySource* pSource );
        /** @brief 지금 자세의 번호가 @p linkID 인 링크 컴포넌트입니다(에이전트가 건너는 링크의 종류 찾기). 없으면 nullptr 입니다. 링크는 씬당 수십 ~ 수백이라 선형으로 훑습니다(수천이 되면 id 색인). */
        const NavMeshLinkComponent* findLink( uint32 linkID ) const;

        /**
         * @brief 월드 상자 자리의 타일을 다시 베이크하게 합니다(다음 갱신에 워커로). 아무 스레드에서 불러도 됩니다.
         * @param bGeometryChanged 정적 기하가 바뀌었으면(파괴 · 수정자) true — 다시 모은다. 장애물만 바뀐 것이면 false.
         */
        void invalidateArea( const AABB& bounds, bool bGeometryChanged );

        /**
         * @brief 마련한 내비메시를 모두 버리고, 표면이 맡은 에이전트 종류(이미 마련했던 종류 포함)를 지금 다시 베이크합니다. 쿠킹본은 쓰지 않습니다. 게임 스레드에서만 부릅니다.
         * @details 편집기의 베이크 버튼(`navigation.bake`)이 레벨을 고친 뒤 부르는 함수입니다 — 플레이 전에도 됩니다. 군중에 있던 에이전트는 다음 갱신에 다시 들어갑니다.
         *          보기는 `updateDebugView` · `drawDebug`, 쿠킹본으로 쓰기는 `tryMakeCookedEntry` 입니다.
         * @return 다시 마련한 내비메시 수입니다.
         */
        uint32 rebakeAllNavMeshes();
        /** @brief 지금 마련한 에이전트 종류를 @p outListAgentType 에 채웁니다(편집기 보기 목록). */
        void collectBakedAgentTypes( vector<hashed_string>& outListAgentType ) const;
        /**
         * @brief 켜진 표면이 맡는 에이전트 종류를 @p outListAgentType 에 채웁니다(비우고 채움, 목록이 빈 표면은 빈 이름 = 기본 종류). 중복은 거르지 않는다.
         * @details 쿠커(`SceneNavigationCooker::cookScene`) · 다시 굽기 · 갱신이 이 판정 하나를 쓴다. 쿠킹 실행이 쿠킹본을 기대하는 범위(`installCooked`)도 켜진 표면이다.
         */
        void collectSurfaceAgentTypes( vector<hashed_string>& outListAgentType ) const;
        /** @brief 이미 마련한 내비메시입니다(자리는 절대 — 로컬 자리로 묻는 길은 이 클래스의 질의다). 없으면 nullptr 입니다. */
        const INavMesh* findNavMesh( const hashed_string& agentType ) const;
        /**
         * @brief 에이전트 종류의 내비메시를 마련하고(`ensureNavMesh`) 쿠킹본 항목(해시 · 경계 · 타일)을 채웁니다. 게임 스레드에서만 — 쿠킹(`SceneNavigationCooker`)이 씁니다.
         * @return 마련하지 못했으면 false 입니다.
         */
        [[nodiscard]] bool tryMakeCookedEntry( const hashed_string& agentType, NavMeshAssetEntry& outEntry );

        /**
         * @brief 비동기 경로 요청 — 에이전트 종류의 거름(넘길 때의 영역 비용)으로 @p start 에서 @p end 까지를 줄에 세웁니다. 아무 스레드(병렬 틱)에서 부릅니다.
         * @details 경로는 계층 경로다(`findStreamingPath` 와 같은 `NavMeshState::StreamTileSet::findPath`) — 오르지 않은 타일 너머 끝은 `Partial` 과 대략 점(`NavPath::_listCoarsePoint`)이다.
         *          다음 갱신이 워커에 넘기고 그다음 갱신(⓪)이 수확한다. 요청자는 이동 전용 표를 쥐고 `takePathResult` 로 받는다 — 표가 사라지거나 `cancel` 하면
         *          버린다(언리얼 `AbortAsyncFindPathRequest`). 한 갱신은 설정의 `_maxPathRequestsPerUpdate` 까지 넘긴다. 씬을 비우면 모든 요청이 사라진다(남은 표는 `Unknown`). 아직 베이크하지 않은 종류면 결과는 `Failed` 경로다.
         */
        [[nodiscard]] NavPathHandle requestPath( const hashed_string& agentType, const float3& start, const float3& end );
        /** @brief 결과가 있으면 @p outPath 로 옮기고 표를 비웁니다(`Ready`). 아직이면 `Pending`, 빈 표 · 비운 씬의 표면 `Unknown` 입니다(아무 스레드). 버리려면 표의 `cancel`. */
        [[nodiscard]] AsyncLoadState takePathResult( NavPathHandle& inoutTicket, NavPath& outPath );
        /** @brief 줄에 선 · 구하는 중인 경로 요청 수입니다(게임 스레드 — 진단 · 감시 값). */
        uint32 getPendingPathRequestCount() const { return _pathQueue.getPendingCount(); }
        /** @brief 수확한 경로 요청 수(누적, 진단)입니다. */
        uint64 getCompletedPathRequestCount() const { return _pathQueue.getCompletedCount(); }

        /** @brief 경로: 에이전트 종류의 기본 거름(표의 영역 비용)입니다. 찾는 범위는 종류의 몸 크기입니다. 동기 질의라 대상 수만큼 매 프레임 묻는 곳은 `requestPath` 를 쓴다. */
        NavPathStatus findPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const;
        /**
         * @brief 계층 경로 — 스트리밍 씬에서 목적지 쪽 타일이 아직 오르지 않았어도 대략 그래프(`NavClusterGraph`)로 지나갈 길을 정합니다(`NavMeshState::StreamTileSet::findPath`).
         * @details 목적지까지 타일이 이어 올라 있으면 `findPath` 와 같다. 아니면 @p outPath 는 앞선 타일 가장자리까지의 세밀 경로이고 그 너머는 `NavPath::_listCoarsePoint`
         *          (클러스터 중심들 · 마지막은 @p end)이며 결과는 `Partial` 이다. 대략 그래프가 없거나(스트리밍하지 않는 씬) 이어지지 않으면 `findPath` 와 같다. 동기 질의다 —
         *          비동기 요청(`requestPath`)과 경로 감시 값도 같은 함수를 지난다.
         */
        NavPathStatus findStreamingPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const;
        /** @brief 마련한 에이전트 종류마다 스트리밍 길찾기 상태를 @p outListStats 에 채웁니다(비우고 채운다, 진단). */
        void               collectStreamStats( vector<NavStreamStats>& outListStats ) const;
        [[nodiscard]] bool tryGetNearestPoint( const hashed_string& agentType, const float3& position, NavLocation& outLocation ) const;
        [[nodiscard]] bool raycast( const hashed_string& agentType, const float3& start, const float3& end, NavRaycastHit& outHit ) const;
        /**
         * @brief 에이전트 종류 @p agentType 이 영역 @p areaName 을 지나는 비용 배율 @p cost 와 통행(@p bAllowed)을 정합니다(Recast 영역 비용 · 제외 비트).
         * @details 지역 프로필의 내비 비용 모듈(GameFramework `NavArea`)이 부른다 — 일반 NPC 는 용암을 돌아가고 화염 정령은 지난다(행위자 종류 = 에이전트 종류).
         *          이미 마련한 내비메시의 거름 · 군중에 바로 들고, 씬을 비울 때까지 기억해 그 뒤 마련하는 내비메시에도 든다. 같은 종류 · 영역을 다시 정하면 나중 값이다.
         *          언리얼 `UNavArea` 의 기본 비용과 `FNavigationQueryFilter` 의 영역 제외 · 유니티 `NavMesh.SetAreaCost` 의 자리다(기억).
         * @return 모르는 종류 · 영역이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool setAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32 cost, bool bAllowed );
        /** @brief 에이전트 종류의 영역 비용 · 통행입니다(`setAgentAreaCost` 를 반영한 값, 진단 · 감시 값). 설정을 아직 읽지 않았거나 모르는 종류 · 영역이면 false 입니다. */
        [[nodiscard]] bool tryGetAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32& outCost, bool& outbAllowed ) const;

        /**
         * @brief 기하의 메시를 아직 읽는 중이라 내비메시 마련을 미룬 메시 수입니다(0 이면 기다리는 마련이 없다).
         * @details 자동화의 "에셋 일 0"(`CaptureReadiness::countPendingSceneJobs`)이 센다 — 메시가 도착한 뒤 내비메시가 서고 에이전트가 움직이기 전에 찍지 않게.
         */
        uint32 getWaitingMeshCount() const { return _waitingMeshCount; }
        /** @brief 베이크하는 중 · 줄에 선 타일을 모두 지금 베이크하고 끼웁니다(게임 스레드 — 테스트 · 쿠킹). */
        void flushTileBakes();
        /** @brief 지금 등록된 에이전트 수입니다. */
        uint32 getAgentCount() const;

        /** @brief @p flags(`NavDebugDrawFlag`)의 것을 선으로 냅니다. */
        void drawDebug( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags ) const;
        /**
         * @brief @p bShown 이면 걷는 면(영역 색 · 폴리곤마다 명암)과 에이전트 경로 띠를 메시로 지어 씬의 오브젝트(`NavMeshDebugView` · `NavMeshDebugPathView` — 베이크에서 빠진다)에 걸고,
         *        아니면 그 오브젝트를 지웁니다. 게임 스레드, 씬 틱 밖에서 부릅니다(디버그 HUD 범주 `navsurface`).
         */
        void updateDebugView( bool bShown );

    private:
        /** @brief 영역 비용 덮어쓰기 하나입니다(`setAgentAreaCost`). */
        struct AreaCostOverride
        {
            hashed_string _agentType{};
            uint8         _areaIndex{ 0 };
            uint8         _bAllowed{ SW_TRUE };
            float32       _cost{ 1.0f };
        };

        /** @class DirtyAreaSet @brief 바뀌었다고 알린 영역입니다 — 다음 갱신이 타일로 바꿉니다. `add` 만 아무 스레드에서 부르고(스핀 잠금), 나머지는 게임 스레드에서 부릅니다. */
        class DirtyAreaSet
        {
        public:
            /** @brief 갱신 하나가 처리할 영역입니다(`take`). */
            struct Batch
            {
                vector<AABB> _listArea;
                vector<AABB> _listObstacleArea; ///< 장애물이 바꾼 자리 — 다시 베이크 방식의 내비메시에만 닿는다(캐시 방식은 캐시 장애물로 받는다)
                bool         _bGeometryDirty{ false };
                bool         _bObstacleVolumeDirty{ false };
            };

            DirtyAreaSet();

            /** @brief 유효하지 않은 상자는 버립니다. @p bGeometryChanged 면 처리할 때 기하를 다시 모읍니다. */
            void add( const AABB& bounds, bool bGeometryChanged );
            /** @brief 장애물이 바꾼 자리입니다. 처리할 때 덧칠 부피를 다시 모읍니다. */
            void addObstacleArea( const AABB& bounds );
            /** @brief 알린 것을 모두 꺼내고 비웁니다. */
            Batch take();
            /** @brief 지금 처리할 수 없는 영역과 기하 표시를 되돌려 놓습니다(메시를 아직 읽는 중). 덧칠 부피는 이미 바꿨으므로 되돌리지 않습니다. */
            void restore( const Batch& batch );
            /** @brief 아직 타일로 바꾸지 않은 영역 수입니다(장애물 자리는 세지 않는다). */
            uint32 getPendingCount() const;

        private:
            vector<AABB>      _listArea;         ///< `_areaLock` 아래
            vector<AABB>      _listObstacleArea; ///< 게임 스레드만
            mutable spin_lock _areaLock;
            bool              _bGeometryDirty; // NOLINT(sw-bool-flag): `_areaLock` 아래 칸 — 잠금 밖에서 쓰는 비트 깃발과 바이트를 나누면 쓰기가 사라진다
            uint8             _bObstacleVolumeDirty : 1;
        };

        /** @brief 덮어쓰기를 거름 @p inoutFilter 에 얹습니다(종류 @p agentType 의 것만). */
        void applyAreaCostOverrides( const hashed_string& agentType, NavQueryFilter& inoutFilter ) const;
        /** @brief 매니저에 놓인 표면 중 @p agentType 을 맡는 첫 표면입니다. */
        const NavMeshSurfaceComponent* findSurface( const hashed_string& agentType ) const;
        /** @brief 경로의 점을 절대에서 로컬로 옮깁니다(질의 결과를 돌려주기 직전). */
        void makePathLocal( NavPath& inoutPath ) const;
        /** @brief 모든 군중이 다음 갱신에 경로 탐색을 빈 줄에서 다시 세우게 합니다(`INavCrowd::restartPathSearches`). 리플레이 키를 뜨고 입힐 때 부른다. */
        void restartCrowdPathSearches() const;
        /**
         * @brief 종류의 내비메시를 돌려주고, 아직 없으면 마련합니다(쿠킹본 또는 베이크). 모르는 종류 · 마련 실패면 nullptr 입니다.
         * @details @p arrival 이 `Defer` 이고 기하의 메시를 아직 읽는 중이면 마련하지 않고 nullptr 을 돌려준다 — `_waitingMeshCount` 가 그 수를 들고, 다음 갱신이 다시 마련한다.
         */
        NavMeshState* ensureState( const hashed_string& agentType, NavPendingMeshPolicy arrival );
        /** @brief 표면의 규칙으로 베이크 기하를 모읍니다. 메시를 아직 읽는 중이면(@p arrival 이 `Defer`) nullptr 이고 @p outPendingMeshCount 가 그 수입니다 — 덜 모인 기하로 굽거나 견주지 않는다. */
        shared_ptr<NavMeshGeometry> tryCollectGeometry( const NavMeshSurfaceComponent* pSurface, NavPendingMeshPolicy arrival, uint32& outPendingMeshCount ) const;
        /** @brief 뚫고 있는 장애물의 덧칠 부피를 모읍니다. */
        shared_ptr<const vector<NavConvexVolume>> collectObstacleVolumes() const;
        const NavAgentTypeDef*                    resolveAgentType( const hashed_string& agentType );
        /** @brief `installCooked` 의 결과입니다. */
        ENUM()
        enum class CookedInstall : uint8
        {
            Installed, ///< 쿠킹본으로 채웠다
            Bake,      ///< 쿠킹본이 없거나(소스 실행이면) 맞지 않는다 — 런타임에 굽는다
            Refused,   ///< 쿠킹본만 읽는 실행(`ContentSource::Cooked`)인데 쿠킹본이 없거나 맞지 않는다 — 굽지 않고 오류로 멈춘다
        };
        /**
         * @brief 쿠킹본이 맞으면 그것으로 채웁니다. 낡은 쿠킹본을 받아 굽는 것은 소스 실행뿐이다 — 배포가 매 기동 조용히 느려지지 않게.
         * @details @p pGeometry 의 전체 입력 해시는 견줄 항목(스트리밍이 아닌 씬 · 설정이 맞는 항목)이 있을 때만 잰다. 쿠킹본만 읽는 실행에서 전체 해시가 다르면
         *          타일 입력 해시가 있는 쿠킹본은 끼운 뒤 다른 타일만 재베이크 줄에 넣는다. 채웠으면 @p pGeometry 가 그 내비메시의 베이크 기하가 된다.
         */
        CookedInstall installCooked( NavMeshState& state, const NavAgentTypeDef& agentType, const shared_ptr<NavMeshGeometry>& pGeometry );
        /**
         * @brief 장애물마다 생기거나 사라졌거나 `_obstacleMoveThreshold` 넘게 움직였거나 돌았으면 내비메시에 알립니다.
         * @details 다시 베이크 방식에는 옛 · 새 자리를 장애물 영역으로 알리고, 장애물 캐시 방식에는 캐시 장애물을 빼고 새 자세로 다시 넣는다(`NavObstacleMode` — 종류마다 다를 수 있다).
         */
        void updateObstacles();
        /**
         * @brief 알린 영역을 각 종류의 타일로 바꿔 재베이크 줄에 넣습니다. 장애물이 바뀌었으면 부피 목록을, 정적 기하가 바뀌었으면 기하를 새 사본으로 바꿉니다.
         * @details 기하를 다시 모을 때 메시를 아직 읽는 중이면 옛 기하를 그대로 두고 알린 것을 다음 갱신으로 넘긴다. 갱신은 `Defer`, 그 자리에서 끝내는 `flushTileBakes` 는 `Wait` 다.
         */
        void processDirtyAreas( NavPendingMeshPolicy arrival );
        /** @brief 재베이크 줄의 타일을 모두 지금 베이크해 끼우고 장애물 캐시 줄도 비웁니다. @p arrival 이 `Defer` 면 메시를 읽는 중인 영역은 남는다(`flushTileBakes` 는 `Wait`). */
        void finishTileJobs( const NavMeshWriteAccess& access, NavPendingMeshPolicy arrival );
        /** @brief 모든 종류의 재베이크 줄에 섰거나 굽는 중인 타일 수입니다(아직 타일로 바꾸지 않은 영역은 세지 않는다). */
        uint32 countBakingTiles() const;
        /**
         * @brief 스트리밍 씬의 쿠킹본 타일을 씬 셀과 같은 원점 · 반경(`SceneStreamingSubsystem`)으로 올리고 내립니다(`NavMeshState::StreamTileSet::update`).
         * @details 셀이나 하위 레벨이 오르내렸으면 그 종류의 기하를 먼저 다시 모은다. 메시를 아직 읽는 중이면 번호를 따라가지 않고 다음 갱신이 다시 모은다.
         */
        void updateTileStreaming( const NavMeshWriteAccess& access );
        /**
         * @brief 씬에 놓인 것이 오르내렸으면(데이터 레이어 묶음 `SceneDataLayerSubsystem::getGroupSerial` · 하위 레벨 `SceneSubLevelSubsystem::getContentSerial` · 셀
         *        `SceneStreamingSubsystem::getChangeSerial`) 기하를 다시 모으고, 입력이 바뀐 타일만 재베이크 줄에 넣습니다.
         * @details 끈 레이어에 든 벽 · 다리는 표면이 늘 켜져 있어도 내비메시에 없다. 레이어를 켜면 그 자리가 막히거나 이어져야 한다(언리얼의 동적 내비 생성이 레벨 · 데이터 레이어가 오른 자리를 다시 짓는 것과 같다).
         *          타일마다 옛 · 새 기하의 영역 해시(`NavMeshGeometry::computeRegionHash`)를 견줘 다른 타일만 굽는다. 오른 것의 메시를 아직 읽는 중이면 번호를 따라가지 않고 다음 갱신이 다시 모은다.
         *          쿠킹본 타일을 원점 둘레로 올리는 종류(`NavMeshState::StreamTileSet`)는 `updateTileStreaming` 이 맡는다.
         */
        void refreshSceneContentGeometry();
        /** @brief 내비메시를 읽는 워커가 없게 합니다 — 군중 진행을 기다리고 경로 질의를 수확한다(결과가 칸에 든다). 그 증표로 타일을 바꾼다. 게임 스레드에서만 부릅니다. */
        [[nodiscard]] NavMeshWriteAccess completeNavMeshReads();
        /** @brief ④ — 에이전트 요청 · 자리를 군중에 넣습니다(게임 스레드). */
        void syncAgentsIntoCrowds();
        /** @brief ④ — 경로 요청을 설정의 상한(`_maxPathRequestsPerUpdate`)까지 워커에 넘깁니다(게임 스레드). */
        void launchPathRequests();
        /** @brief ⑤ — 에이전트가 있는 군중마다 진행을 워커 일로 넘깁니다(워커가 없으면 이 자리에서 진행한다). */
        void launchCrowdUpdates( GameSeconds deltaTime );
        /** @brief 넘긴 군중 진행이 끝날 때까지 기다립니다(군중을 만지는 모든 게임 스레드 일의 앞 — 수확 · 놓기 · 거름 바꾸기). */
        void waitCrowdUpdates();
        /** @brief 막기 · 풀기가 바뀐 링크를 모든 내비메시에 넣습니다(타일 교체와 같은 시점 — 질의가 없는 동안). */
        void applyLinkStates( const NavMeshWriteAccess& access );
        /** @brief 내비메시를 읽고 쓰는 일을 기다리고 내비메시 · 군중 · 요청을 놓습니다. 컴포넌트는 만지지 않습니다(소멸자도 지난다). */
        void releaseNavMeshes();
        /** @brief 기하 소스를 순서를 지키며 뺍니다(구독이 풀렸을 때). */
        void releaseGeometrySource( INavGeometrySource* pSource );
        /** @brief 이미 마련한 군중입니다(자리는 절대). 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        INavCrowd* findCrowd( const hashed_string& agentType ) const;
        /** @brief 쿠킹본에서 읽었으면 true 입니다. */
        FUNCTION( TestCallable )
        bool isLoadedFromCooked( const hashed_string& agentType ) const;
        /** @brief 베이크하는 중이거나 줄에 선 타일 수입니다. */
        FUNCTION( TestCallable )
        uint32 getPendingTileCount() const;
        /** @brief 씬 소스 경로 — 쿠킹본(`<씬>.navmesh`)을 찾는 데 씁니다(`Scene::instantiate`). */
        FUNCTION( TestCallable )
        void setSourcePath( string_view path ) { _sourcePath = string{ path }; }
        /**
         * @brief 에이전트 종류의 내비메시를 지금 마련합니다(쿠킹본 또는 베이크). 게임 스레드에서만 부릅니다. 모르는 종류 · 기하 없음이면 nullptr 입니다.
         * @details 갱신이 플레이 시작에 부르는 것과 같습니다 — 테스트 · 도구가 갱신을 기다리지 않을 때 씁니다.
         */
        FUNCTION( TestCallable )
        const INavMesh* ensureNavMesh( const hashed_string& agentType );

    private:
        mutable NavMeshSettings        _settings;
        string                         _sourcePath;
        shared_ptr<const NavMeshAsset> _pCookedAsset;
        NavMeshStateTable              _stateTable;                  ///< 마련한 내비메시(`_settings` 의 기본 종류로 찾는다)
        vector<hashed_string>          _listSurfaceAgentTypeScratch; ///< 갱신이 `collectSurfaceAgentTypes` 로 채우는 칸(프레임마다 할당하지 않게 둔다)

        uint64                               _streamingChangeSerial{ 0 };   ///< 셀이 오르내린 번호(`SceneStreamingSubsystem::getChangeSerial`)를 스트리밍 타일이 어디까지 반영했는가
        uint64                               _streamingSubLevelSerial{ 0 }; ///< 하위 레벨이 오르내린 번호(`SceneSubLevelSubsystem::getContentSerial`)를 스트리밍 타일이 어디까지 반영했는가
        uint64                               _contentSerial{ 0 };           ///< 데이터 레이어 · 하위 레벨 · 셀 번호의 합을 나머지 내비메시가 어디까지 반영했는가(`refreshSceneContentGeometry`)
        RegistrationList<INavGeometrySource> _listGeometrySource;           ///< 구독으로 올린다. 등록 순서(빼도 순서 유지) — 한 주인을 여러 소스가 맡으면 먼저 등록한 것이 이긴다. 순서가 뜻이라 순서를 버리는 `unordered_set` 으로 바꾸지 않는다(소스가 수천이 되면 순서 보존 색인이 필요하다)
        vector<hashed_string>                _listFailedAgentType;          ///< 마련하지 못한 종류(모름 · 표면 없음 · 쿠킹본 거절) — 로그를 한 번만. 그 종류를 맡는 표면이 들어오면 뺀다
        vector<AreaCostOverride>             _listAreaCostOverride;         ///< 에이전트 종류별 영역 비용 · 통행 덮어쓰기(씬을 비울 때까지)
        DirtyAreaSet                         _dirtyAreas;
        PROPERTY( NoSave )
        DevCounter                      _rebakedTileCount; ///< 재베이크로 끼운 타일 수(누적, 진단 — getter 없이 반사로 읽는다)
        NavDebugView                    _debugView;
        NavPathSolver                   _pathSolver;              ///< `_pathQueue` 의 풀이(`_stateTable` 을 읽는다) — 줄보다 먼저 선언한다
        PathRequestQueue<NavPathSolver> _pathQueue;               ///< 비동기 경로 요청(⓪ 수확 · ④ 넘기기)
        vector<SceneTransformWrite>     _listAgentTransformWrite; ///< ⑥ 에서 모은 부모 없는 에이전트의 자리 · 회전 쓰기(`applyTransformBatch` 한 번 — 할당을 재사용한다)
        vector<NavMeshAgentComponent*>  _listWrittenAgent;        ///< ⑥ 에서 결과를 쓴 에이전트(쓰기를 펼친 뒤 쓴 번호를 적는다)
        vector<NavAgentWriteResult>     _listAgentWriteResult;    ///< ⑥ 의 에이전트 등록 순서와 같은 순서의 결과. 워커는 자기 칸에만 쓴다
        GameObjectManager*              _pManager;
        uint32                          _waitingMeshCount; ///< 이번 갱신에 마련을 미룬(`NavPendingMeshPolicy::Defer`) 모으기들이 센, 아직 읽는 중인 메시 수. 갱신 첫머리에 0 으로 돌린다
        float32                         _crowdDeltaTime;   ///< ⑤ 에서 넘긴 진행의 시간 — ⑥ 의 몸 돌리기가 같은 값을 쓴다
        mutable uint8                   _bSettingsLoaded : 1;
        uint8                           _bIgnoreCooked   : 1; ///< 다시 베이크하는 동안 쿠킹본 · 앞서 구운 타일을 읽지 않는다(`rebakeAllNavMeshes`)
        uint8                           _bHasRestoreSlot : 1; ///< 키 복원 슬롯(`_pendingCrowdSlot`)을 기다리는 에이전트가 있을 수 있다
        /// 다음 갱신이 재베이크 줄과 장애물 캐시 줄을 그 자리에서 비운다(`finishTileJobs`). 두 줄의 진행(워커 베이크 · Detour 의 다시 지을 타일)은 키에 실을 수 없어,
        /// 키를 뜨는 쪽과 입히는 쪽이 다 지은 같은 내비메시에서 잇는다. 마련이 밀린 동안은 남는다. 키를 뜨는 const 길도 세우므로 mutable 이다.
        mutable uint8 _bFinishTileJobs : 1;
        FrameJob      _crowdJob; ///< ⑤ 에서 넘긴 군중 진행 일 전부(`completeFrameJob` · `waitCrowdUpdates` 가 기다린다). 결과가 남아 있으면 ⑥ 이 아직 쓰지 않았다
    };
} // namespace sw
