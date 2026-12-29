/**
 * @file NavAgent.h
 * @brief 길을 따라 걷는 행위자를 정의합니다. 공통 이동 인터페이스(`INavMover`)로 감싼 어댑터(`NavGridMover`)도 둡니다.
 * @details 경로점 따라가기, 흐름장 따라가기, 도착 감속, 이웃과 떨어지기(분리), 막힌 셀을 따라 미끄러지기, 끼임 감지를 한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Navigation/INavMover.h"

#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class FlowField;
    class NavGrid;

    /** @brief 행위자의 몸과 움직임 설정입니다. */
    struct NavAgentSettings
    {
        float32  _radius{ 0.4f };
        float32  _maxSpeed{ 4.0f };
        float32  _maxAcceleration{ 24.0f };
        float32  _arriveDistance{ 0.2f };                ///< 이 안이면 도착
        float32  _slowDistance{ 1.2f };                  ///< 이 안에서부터 줄여 멈춘다
        float32  _waypointDistance{ 0.5f };              ///< 중간 경로점은 이 안이면 다음으로
        float32  _separationWeight{ 1.6f };              ///< 이웃과 떨어지려는 힘(0 이면 끔)
        Duration _stuck{ Duration::fromSeconds( 1.5 ) }; ///< 이만큼 거의 못 움직이면 끼었다
    };

    /** @brief 행위자의 상태입니다. */
    ENUM()
    enum class NavAgentState : uint8
    {
        Idle = 0, ///< 갈 곳 없음
        FollowingPath,
        FollowingFlow,
        Arrived,
        Stuck, ///< 오래 못 움직였다. 게임이 다시 경로를 구하거나 포기한다
    };

    /**
     * @struct Steering
     * @brief 조향 기본기(Reynolds)입니다. 모두 원하는 속도(XZ)를 반환하며, 합치는 것은 부르는 쪽의 일입니다.
     */
    struct SW_GAME_API Steering
    {
        /** @brief 목표 쪽으로 최고 속도로 가는 속도를 반환합니다. */
        static float3 seek( const float3& position, const float3& target, float32 maxSpeed );
        /** @brief 목표 쪽으로 가되 @p slowDistance 안에서는 거리에 비례해 속도를 줄입니다. */
        static float3 arrive( const float3& position, const float3& target, float32 maxSpeed, float32 slowDistance );
        /**
         * @brief 이웃과 겹치지 않게 미는 속도를 반환합니다. 가까울수록 세며, 두 반지름 합 안에서만 밀어냅니다.
         * @param listNeighbor 이웃 위치이다. 자기 자신은 빼고 넘겨야 하며, 같은 위치는 무시한다.
         */
        static float3 separate( const float3& position, float32 radius, const vector<float3>& listNeighbor, float32 neighborRadius );
        /** @brief 속도를 원하는 속도로 바꿉니다. 가속 한계 안에서만 바꿉니다. */
        static float3 accelerate( const float3& velocity, const float3& desiredVelocity, float32 maxAcceleration, float32 deltaTime );
    };

    /**
     * @class NavAgent
     * @brief 한 행위자입니다. 경로(A*)나 흐름장을 받아 매 틱 조향합니다.
     * @details 언리얼의 `UPathFollowingComponent` 와 `UCrowdFollowingComponent` 의 격자 버전이다.
     *          이웃 목록은 부르는 쪽이 넘긴다. 보통 `SpatialHashGrid2D::queryCircle` 로 구한다.
     *          움직인 위치가 막힌 셀이면 X 와 Z 를 따로 시도해 벽을 따라 미끄러지고, 그것도 막히면 제자리에 선다.
     *          흐름장은 빌려 쓰므로 행위자보다 오래 살아야 한다.
     */
    class SW_GAME_API NavAgent
    {
    public:
        NavAgent();

        void setSettings( const NavAgentSettings& settings ) { _settings = settings; }
        /** @brief 위치를 옮기고 멈춥니다. 소환과 순간이동에 씁니다. */
        void setPosition( const float3& position );
        /**
         * @brief A* 로 @p target 까지의 경로를 구해 따라갑니다. 닿지 못하면 가장 가까운 곳까지 가며, 갈 수 없으면 false 입니다.
         * @details 그 자리에서 구하는 동기 길이다 — 한 번 묻는 이동(`NavGridMover` · 이벤트 하나)이 쓴다. 대상 수만큼 매 걸음 다시 구하는 곳은
         *          요청 줄(`PathRequestQueue<GridPathSolver>`)에 세우고 결과를 `followPath` 로 넘긴다(RTS 유닛).
         */
        [[nodiscard]] bool moveTo( const NavGrid& grid, GridPathfinder& pathfinder, const float3& target );
        /**
         * @brief @p from 에서 @p target 까지 행위자가 따라갈 월드 경로를 @p outListPoint 에 만듭니다(A*, 다듬기). 상태가 없어 워커에서 불러도 됩니다(탐색기는 스레드마다 하나).
         * @details 첫 점(지금 칸 가운데)은 빼고, 닿았으면 끝점은 칸 가운데가 아니라 실제 목표다. 갈 수 없으면(`NoPath` · `InvalidStart`) @p outListPoint 는 비어 있다.
         */
        static GridPathResult planPath( const NavGrid& grid, GridPathfinder& pathfinder, const float3& from, const float3& target, vector<float3>& outListPoint );
        /** @brief 이미 구한 월드 경로를 따라갑니다. 오른값은 옮겨 받아 점 목록을 다시 할당하지 않습니다. */
        void followPath( const vector<float3>& listPoint );
        void followPath( vector<float3>&& listPoint );
        /** @brief 흐름장을 따라 @p target(흐름장의 목적지 근처)까지 갑니다. */
        void followFlowField( const FlowField* pFlowField, const float3& target );
        void stop();

        /** @brief 한 틱을 돌립니다. 원하는 속도, 분리, 가속, 막힌 셀 미끄러지기, 도착과 끼임 판정 순으로 처리합니다. */
        void update( const NavGrid& grid, const vector<float3>& listNeighbor, float32 deltaTime );

        const float3&           getPosition() const { return _position; }
        const float3&           getVelocity() const { return _velocity; }
        NavAgentState           getState() const { return _state; }
        bool                    isMoving() const { return _state == NavAgentState::FollowingPath || _state == NavAgentState::FollowingFlow; }
        const float3&           getTarget() const { return _target; }
        const vector<float3>&   getPath() const { return _listPathPoint; }
        size_t                  getWaypointIndex() const { return _waypointIndex; }
        const NavAgentSettings& getSettings() const { return _settings; }

    private:
        /** @brief 가까이 간 중간 경로점을 넘깁니다. `computeDesiredVelocity` 앞에 부릅니다. */
        void advanceWaypointIndex();
        /** @brief `_listPathPoint` 를 채운 뒤 그 경로를 따르는 상태로 바꿉니다. */
        void   beginFollowingPath();
        float3 computeDesiredVelocity( const NavGrid& grid ) const;
        void   moveWithCollision( const NavGrid& grid, const float3& delta );

    private:
        NavAgentSettings _settings;
        vector<float3>   _listPathPoint;
        const FlowField* _pFlowField;
        float3           _position;
        float3           _velocity;
        float3           _target;
        size_t           _waypointIndex;
        float32          _stuckTimer;
        NavAgentState    _state;
    };

    /**
     * @class NavGridMover
     * @brief AI(행동 트리의 이동, 감독)가 격자 게임과 내비메시 게임에서 같은 코드로 걷게 하는 어댑터입니다. 격자, 길찾기, 행위자는 빌려 쓰며 이것보다 오래 살아야 합니다.
     * @details 상태는 행위자의 것을 옮깁니다. 경로나 흐름장을 따르는 중이면 `Moving`, 도착이면 `Arrived`, 끼였거나 경로를 못 구했으면 `Failed`.
     */
    class SW_GAME_API NavGridMover final : public INavMover
    {
    public:
        NavGridMover( NavAgent& agent, const NavGrid& grid, GridPathfinder& pathfinder );

        [[nodiscard]] bool moveTo( const float3& destination ) override;
        void               stopMoving() override;
        NavMoveStatus      getMoveStatus() const override;
        float3             getMoveVelocity() const override;
        float3             getMovePosition() const override;

    private:
        NavAgent&       _agent;
        const NavGrid&  _grid;
        GridPathfinder& _pathfinder;
        uint8           _bFailed : 1;
    };
} // namespace sw
