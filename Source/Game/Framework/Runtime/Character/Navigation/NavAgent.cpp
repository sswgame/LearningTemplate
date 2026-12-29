#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Navigation/FlowField.h"
#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

namespace sw
{
    namespace
    {
        constexpr float32 kNavStuckSpeedRatio = 0.1f; ///< 낼 수 있는 속도의 이 비율보다 덜 움직이면 막힌 것으로 센다

        /** @struct NavAgentInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct NavAgentInternal
        {
            /** @brief 목표 쪽으로 최고 속도로 가는 속도를 반환합니다. */
            // ------------------------------------------------------------------------------
            // Steering
            // ------------------------------------------------------------------------------
            static float3 seek( const float3& position, const float3& target, float32 maxSpeed )
            {
                const float3  toTarget = ( target - position ).getHorizontal();
                const float32 distance = toTarget.getLength();
                return distance > MathUtil::kEpsilon ? toTarget * ( maxSpeed / distance ) : float3{ 0.0f, 0.0f, 0.0f };
            }

            /** @brief 목표 쪽으로 가되 @p slowDistance 안에서는 거리에 비례해 속도를 줄입니다. */
            static float3 arrive( const float3& position, const float3& target, float32 maxSpeed, float32 slowDistance )
            {
                const float3  toTarget = ( target - position ).getHorizontal();
                const float32 distance = toTarget.getLength();
                if ( distance < MathUtil::kEpsilon )
                    return float3{ 0.0f, 0.0f, 0.0f };
                const float32 speed = slowDistance > 0.0f ? maxSpeed * MathUtil::min( 1.0f, distance / slowDistance ) : maxSpeed;
                return toTarget * ( speed / distance );
            }

            /**
             * @brief 이웃과 겹치지 않게 미는 속도를 반환합니다. 가까울수록 세며, 두 반지름 합 안에서만 밀어냅니다.
             * @param neighbors 이웃 위치이다. 자기 자신은 빼고 넘겨야 하며, 같은 위치는 무시한다.
             */
            static float3 separate( const float3& position, float32 radius, const vector<float3>& neighbors, float32 neighborRadius )
            {
                float3        push{ 0.0f, 0.0f, 0.0f };
                const float32 reach = radius + neighborRadius;
                for ( const float3& neighbor : neighbors )
                {
                    const float3  away     = ( position - neighbor ).getHorizontal();
                    const float32 distance = away.getLength();
                    if ( distance < MathUtil::kLooseEpsilon || distance >= reach )
                        continue;
                    push = push + away * ( ( reach - distance ) / ( reach * distance ) ); // 겹칠수록 1 에 가까운 세기 × 방향
                }
                return push;
            }

            /** @brief 속도를 원하는 속도로 바꿉니다. 가속 한계 안에서만 바꿉니다. */
            static float3 accelerate( const float3& velocity, const float3& desiredVelocity, float32 maxAcceleration, float32 deltaTime )
            {
                const float3 change = ( desiredVelocity - velocity ).clampedToLength( maxAcceleration * deltaTime );
                return velocity + change;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // Steering
    // ------------------------------------------------------------------------------

    // ------------------------------------------------------------------------------
    // NavAgent
    // ------------------------------------------------------------------------------
    NavAgent::NavAgent()
        : _settings{}
        , _pathPoints{}
        , _pFlowField{ nullptr }
        , _position{ 0.0f, 0.0f, 0.0f }
        , _velocity{ 0.0f, 0.0f, 0.0f }
        , _target{ 0.0f, 0.0f, 0.0f }
        , _waypointIndex{ 0 }
        , _stuckTimer{ 0.0f }
        , _state{ NavAgentState::Idle }
    {
    }

    void NavAgent::setPosition( const float3& position )
    {
        _position = position;
        stop();
    }

    bool NavAgent::moveTo( const NavGrid& grid, GridPathfinder& pathfinder, const float3& target )
    {
        vector<float3>       points;
        const GridPathResult result = planPath( grid, pathfinder, _position, target, points );
        if ( result != GridPathResult::Found && result != GridPathResult::Partial )
            return false;
        followPath( std::move( points ) );
        return true;
    }

    GridPathResult NavAgent::planPath( const NavGrid& grid, GridPathfinder& pathfinder, const float3& from, const float3& target, vector<float3>& outPoints )
    {
        outPoints.clear();
        GridPathQuery query;
        query._start = grid.computeCell( from );
        query._goal  = grid.computeCell( target );
        vector<int2>         cells;
        const GridPathResult result = pathfinder.buildPath( grid, query, cells );
        if ( result != GridPathResult::Found && result != GridPathResult::Partial )
            return result;
        GridPathfinder::makeWorldPath( grid, cells, outPoints );
        // 첫 점은 지금 칸 가운데 — 이미 그 칸 안이니 건너뛰고, 엔드포인트는 칸 가운데가 아니라 실제 목표(닿은 경우).
        if ( outPoints.empty() == false )
            outPoints.erase( outPoints.begin() );
        if ( result == GridPathResult::Found )
        {
            if ( outPoints.empty() )
                outPoints.push_back( target );
            else
                outPoints.back() = float3{ target._x, outPoints.back()._y, target._z };
        }
        if ( outPoints.empty() )
            outPoints.push_back( from );
        return result;
    }

    void NavAgent::followPath( const vector<float3>& points )
    {
        _pathPoints = points;
        beginFollowingPath();
    }

    void NavAgent::followPath( vector<float3>&& points )
    {
        _pathPoints = std::move( points );
        beginFollowingPath();
    }

    void NavAgent::beginFollowingPath()
    {
        _pFlowField    = nullptr;
        _waypointIndex = 0;
        _stuckTimer    = 0.0f;
        _target        = _pathPoints.empty() ? _position : _pathPoints.back();
        _state         = _pathPoints.empty() ? NavAgentState::Idle : NavAgentState::FollowingPath;
    }

    void NavAgent::followFlowField( const FlowField* pFlowField, const float3& target )
    {
        _pathPoints.clear();
        _pFlowField    = pFlowField;
        _waypointIndex = 0;
        _stuckTimer    = 0.0f;
        _target        = target;
        _state         = pFlowField != nullptr ? NavAgentState::FollowingFlow : NavAgentState::Idle;
    }

    void NavAgent::stop()
    {
        _pathPoints.clear();
        _pFlowField = nullptr;
        _velocity   = float3{ 0.0f, 0.0f, 0.0f };
        _stuckTimer = 0.0f;
        _state      = NavAgentState::Idle;
    }

    void NavAgent::advanceWaypointIndex()
    {
        if ( _state != NavAgentState::FollowingPath )
            return;
        // 중간 경로점은 가까이 가면 넘긴다. 마지막 점은 넘기지 않는다(도착 감속).
        while ( _waypointIndex + 1 < _pathPoints.size() && float3::getHorizontalDistance( _position, _pathPoints[_waypointIndex] ) < _settings._waypointDistance )
        {
            ++_waypointIndex;
        }
    }

    float3 NavAgent::computeDesiredVelocity( const NavGrid& grid ) const
    {
        if ( _state == NavAgentState::FollowingPath )
        {
            const float3& waypoint = _pathPoints[_waypointIndex];
            const bool    bLast    = _waypointIndex + 1 == _pathPoints.size();
            return bLast ? NavAgentInternal::arrive( _position, waypoint, _settings._maxSpeed, _settings._slowDistance )
                         : NavAgentInternal::seek( _position, waypoint, _settings._maxSpeed );
        }
        if ( _state == NavAgentState::FollowingFlow && _pFlowField != nullptr )
        {
            // 목표 칸 근처면 흐름장 대신 목표로 바로 — 흐름장은 목적지 칸 안에서 방향이 없다.
            if ( float3::getHorizontalDistance( _position, _target ) < _settings._slowDistance + grid.getCellSize() )
                return NavAgentInternal::arrive( _position, _target, _settings._maxSpeed, _settings._slowDistance );
            const float3 direction = _pFlowField->sampleDirection( grid, _position );
            if ( direction.getLengthSquared() < MathUtil::kEpsilon )
                return NavAgentInternal::arrive( _position, _target, _settings._maxSpeed, _settings._slowDistance );
            return direction * _settings._maxSpeed;
        }
        return float3{ 0.0f, 0.0f, 0.0f };
    }

    void NavAgent::moveWithCollision( const NavGrid& grid, const float3& delta )
    {
        const float3 full = _position + delta;
        if ( grid.isWalkable( grid.computeCell( full ) ) )
        {
            _position = full;
            return;
        }
        // 벽 따라 미끄러지기 — 한 축씩.
        const float3 alongX{ _position._x + delta._x, _position._y, _position._z };
        if ( grid.isWalkable( grid.computeCell( alongX ) ) )
        {
            _position    = alongX;
            _velocity._z = 0.0f;
            return;
        }
        const float3 alongZ{ _position._x, _position._y, _position._z + delta._z };
        if ( grid.isWalkable( grid.computeCell( alongZ ) ) )
        {
            _position    = alongZ;
            _velocity._x = 0.0f;
            return;
        }
        _velocity = float3{ 0.0f, 0.0f, 0.0f };
    }

    void NavAgent::update( const NavGrid& grid, const vector<float3>& neighbors, float32 deltaTime )
    {
        if ( deltaTime <= 0.0f )
            return;
        advanceWaypointIndex();
        float3 desired = computeDesiredVelocity( grid );
        if ( _settings._separationWeight > 0.0f && neighbors.empty() == false )
            desired = desired + NavAgentInternal::separate( _position, _settings._radius, neighbors, _settings._radius ) * ( _settings._separationWeight * _settings._maxSpeed );
        desired   = desired.getHorizontal().clampedToLength( _settings._maxSpeed );
        _velocity = NavAgentInternal::accelerate( _velocity, desired, _settings._maxAcceleration, deltaTime );

        const float3 before = _position;
        moveWithCollision( grid, _velocity * deltaTime );

        if ( isMoving() == false )
            return;
        const bool bOnLastPoint = _state == NavAgentState::FollowingFlow || _waypointIndex + 1 >= _pathPoints.size();
        if ( float3::getHorizontalDistance( _position, _target ) <= _settings._arriveDistance && bOnLastPoint )
        {
            _state    = NavAgentState::Arrived;
            _velocity = float3{ 0.0f, 0.0f, 0.0f };
            return;
        }
        // 끼임 — 바라는 만큼의 1/10 도 못 움직이는 틱이 쌓이면.
        const float32 moved = float3::getHorizontalDistance( before, _position );
        _stuckTimer         = moved < _settings._maxSpeed * deltaTime * kNavStuckSpeedRatio ? _stuckTimer + deltaTime : 0.0f;
        if ( _stuckTimer >= _settings._stuck.toSecondsFloat32() ) // 누적기(`_stuckTimer`)와 같은 float 로 견준다
        {
            _state    = NavAgentState::Stuck;
            _velocity = float3{ 0.0f, 0.0f, 0.0f };
        }
    }

    NavGridMover::NavGridMover( NavAgent& agent, const NavGrid& grid, GridPathfinder& pathfinder )
        : _agent{ agent }
        , _grid{ grid }
        , _pathfinder{ pathfinder }
        , _bFailed{ SW_FALSE }
    {
    }

    bool NavGridMover::moveTo( const float3& destination )
    {
        _bFailed = _agent.moveTo( _grid, _pathfinder, destination ) == false;
        return _bFailed == false;
    }

    void NavGridMover::stopMoving()
    {
        _agent.stop();
        _bFailed = SW_FALSE;
    }

    NavMoveStatus NavGridMover::getMoveStatus() const
    {
        if ( _bFailed )
            return NavMoveStatus::Failed;
        switch ( _agent.getState() )
        {
            case NavAgentState::Idle:
                return NavMoveStatus::Idle;
            case NavAgentState::FollowingPath:
            case NavAgentState::FollowingFlow:
                return NavMoveStatus::Moving;
            case NavAgentState::Arrived:
                return NavMoveStatus::Arrived;
            case NavAgentState::Stuck:
                return NavMoveStatus::Failed;
        }
        return NavMoveStatus::Idle;
    }

    float3 NavGridMover::getMoveVelocity() const
    {
        return _agent.getVelocity();
    }

    float3 NavGridMover::getMovePosition() const
    {
        return _agent.getPosition();
    }
} // namespace sw
