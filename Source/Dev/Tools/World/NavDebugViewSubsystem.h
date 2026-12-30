/**
 * @file NavDebugViewSubsystem.h
 * @brief 내비게이션 디버그 보기입니다 — 폴리곤 테두리 · 경로 · 속도 · 장애물 · 대략 그래프를 선으로 내고, 걷는 면 · 경로 띠를 메시로 세우고, 스트리밍 길찾기 상태를 셉니다.
 * @details 디버그 HUD 범주(`navmesh` · `navagents` · `navobstacles` · `navstream` · `navsurface`)와 에디터 시각화, 감시 값이 읽는다. DevTools 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObjectManager;
    class INavMesh;
    class IPhysicsDebugRenderer;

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

    /**
     * @class NavDebugViewSubsystem
     * @brief 월드(씬)마다 하나 있는 내비게이션 디버그 보기입니다(`manager.getSubsystem<NavDebugViewSubsystem>()`). `SceneNavigationSubsystem` 의 상태를 읽기만 합니다.
     * @details 씬 서브시스템인 까닭: 걷는 면 메시는 씬 오브젝트이고 지은 때의 내비메시 판을 씬마다 기억한다(언리얼 `ARecastNavMesh` 의 `UNavMeshRenderingComponent` 자리).
     *          게임 스레드, 씬 틱 밖에서 부릅니다.
     */
    class SW_DEV_TOOLS_API NavDebugViewSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 디버그 그리기만 한다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "NavDebugViewSubsystem", MemoryTag::Navigation );

        explicit NavDebugViewSubsystem( GameObjectManager& manager );

        NavDebugViewSubsystem( const NavDebugViewSubsystem& )            = delete;
        NavDebugViewSubsystem& operator=( const NavDebugViewSubsystem& ) = delete;

        /** @brief 프레임마다 할 일이 없습니다(그리는 쪽이 부른다). */
        void update( GameSeconds deltaTime ) override;
        /** @brief 보기 오브젝트는 씬과 함께 사라졌습니다 — 지은 기록을 비웁니다. */
        void onSceneCleared() override;

        /** @brief @p flags 의 것(테두리 · 경로 · 속도 · 장애물 · 대략 그래프와 먼 경로)을 로컬 월드의 선으로 냅니다(내비메시 · 군중의 절대 자리는 월드 원점으로 옮긴다). */
        void drawLines( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags ) const;
        /**
         * @brief @p bShown 이고 내비메시가 있으면 걷는 면(영역 색 · 폴리곤마다 명암 — 내비메시 판이 바뀐 때만 다시 짓는다)과 에이전트 경로 띠를
         *        메시 하나씩으로 지어 씬의 오브젝트(`NavMeshDebugView` · `NavMeshDebugPathView` — 베이크에서 빠진다)에 걸고, 아니면 그 오브젝트를 지웁니다.
         */
        void updateSolidView( bool bShown );
        /** @brief 마련한 에이전트 종류마다 스트리밍 길찾기 상태를 @p outListStats 에 채웁니다(비우고 채운다). */
        void collectStreamStats( vector<NavStreamStats>& outListStats ) const;

    private:
        /** @brief 대략 그래프(클러스터 · 간선 — 타일 스트리밍 단계 색)와 에이전트의 먼 경로를 선으로 냅니다(`NavDebugDrawFlag::Cluster`). */
        void drawClusterGraph( IPhysicsDebugRenderer& renderer ) const;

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
        GameObjectManager*    _pManager;
        vector<BuiltRevision> _listSurfaceRevision; ///< 걷는 면을 지은 때의 판
        GameObjectHandle      _surfaceObject;       ///< 걷는 면 오브젝트
        GameObjectHandle      _pathObject;          ///< 경로 띠 오브젝트
    };
} // namespace sw
