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
        struct NavAgentInternal
        {
            static float3 flatten( const float3& value ) { return float3{ value._x, 0.0f, value._z }; }

            static float32 getFlatDistance( const float3& lhs, const float3& rhs ) { return flatten( lhs - rhs ).getLength(); }

            static float3 clampLength( const float3& value, float32 maxLength )
            {
                const float32 length = value.getLength();
                return length > maxLength && length > MathUtil::kEpsilon ? value * ( maxLength / length ) : value;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // Steering
    // ------------------------------------------------------------------------------
    float3 Steering::seek( const float3& position, const float3& target, float32 maxSpeed )
    {
        const float3  toTarget = NavAgentInternal::flatten( target - position );
        const float32 distance = toTarget.getLength();
        return distance > MathUtil::kEpsilon ? toTarget * ( maxSpeed / distance ) : float3{ 0.0f, 0.0f, 0.0f };
    }

    float3 Steering::arrive( const float3& position, const float3& target, float32 maxSpeed, float32 slowDistance )
    {
        const float3  toTarget = NavAgentInternal::flatten( target - position );
        const float32 distance = toTarget.getLength();
        if ( distance < MathUtil::kEpsilon )
            return float3{ 0.0f, 0.0f, 0.0f };
        const float32 speed = slowDistance > 0.0f ? maxSpeed * MathUtil::min( 1.0f, distance / slowDistance ) : maxSpeed;
        return toTarget * ( speed / distance );
    }

    float3 Steering::separate( const float3& position, float32 radius, const vector<float3>& listNeighbor, float32 neighborRadius )
    {
        float3        push{ 0.0f, 0.0f, 0.0f };
        const float32 reach = radius + neighborRadius;
        for ( const float3& neighbor : listNeighbor )
        {
            const float3  away     = NavAgentInternal::flatten( position - neighbor );
            const float32 distance = away.getLength();
            if ( distance < MathUtil::kLooseEpsilon || distance >= reach )
                continue;
            push = push + away * ( ( reach - distance ) / ( reach * distance ) ); // 겹칠수록 1 에 가까운 세기 × 방향
        }
        return push;
    }

    float3 Steering::accelerate( const float3& velocity, const float3& desiredVelocity, float32 maxAcceleration, float32 deltaTime )
    {
        const float3 change = NavAgentInternal::clampLength( desiredVelocity - velocity, maxAcceleration * deltaTime );
        return velocity + change;
    }

    // ------------------------------------------------------------------------------
    // NavAgent
    // ------------------------------------------------------------------------------
    NavAgent::NavAgent()
        : _settings{}
        , _listPathPoint{}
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
        vector<float3>       listPoint;
        const GridPathResult result = planPath( grid, pathfinder, _position, target, listPoint );
        if ( result != GridPathResult::Found && result != GridPathResult::Partial )
            return false;
        followPath( listPoint );
        return true;
    }

    GridPathResult NavAgent::planPath( const NavGrid& grid, GridPathfinder& pathfinder, const float3& from, const float3& target, vector<float3>& outListPoint )
    {
        outListPoint.clear();
        GridPathQuery query;
        query._start = grid.computeCell( from );
        query._goal  = grid.computeCell( target );
        vector<int2>         listCell;
        const GridPathResult result = pathfinder.findPath( grid, query, listCell );
        if ( result != GridPathResult::Found && result != GridPathResult::Partial )
            return result;
        GridPathfinder::makeWorldPath( grid, listCell, outListPoint );
        // 첫 점은 지금 칸 가운데 — 이미 그 칸 안이니 건너뛰고, 엔드포인트는 칸 가운데가 아니라 실제 목표(닿은 경우).
        if ( outListPoint.empty() == false )
            outListPoint.erase( outListPoint.begin() );
        if ( result == GridPathResult::Found )
        {
            if ( outListPoint.empty() )
                outListPoint.push_back( target );
            else
                outListPoint.back() = float3{ target._x, outListPoint.back()._y, target._z };
        }
        if ( outListPoint.empty() )
            outListPoint.push_back( from );
        return result;
    }

    void NavAgent::followPath( const vector<float3>& listPoint )
    {
        _listPathPoint = listPoint;
        _pFlowField    = nullptr;
        _waypointIndex = 0;
        _stuckTimer    = 0.0f;
        _target        = listPoint.empty() ? _position : listPoint.back();
        _state         = listPoint.empty() ? NavAgentState::Idle : NavAgentState::FollowingPath;
    }

    void NavAgent::followFlowField( const FlowField* pFlowField, const float3& target )
    {
        _listPathPoint.clear();
        _pFlowField    = pFlowField;
        _waypointIndex = 0;
        _stuckTimer    = 0.0f;
        _target        = target;
        _state         = pFlowField != nullptr ? NavAgentState::FollowingFlow : NavAgentState::Idle;
    }

    void NavAgent::stop()
    {
        _listPathPoint.clear();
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
        while ( _waypointIndex + 1 < _listPathPoint.size() && NavAgentInternal::getFlatDistance( _position, _listPathPoint[_waypointIndex] ) < _settings._waypointDistance )
        {
            ++_waypointIndex;
        }
    }

    float3 NavAgent::computeDesiredVelocity( const NavGrid& grid ) const
    {
        if ( _state == NavAgentState::FollowingPath )
        {
            const float3& waypoint = _listPathPoint[_waypointIndex];
            const bool    bLast    = _waypointIndex + 1 == _listPathPoint.size();
            return bLast ? Steering::arrive( _position, waypoint, _settings._maxSpeed, _settings._slowDistance )
                         : Steering::seek( _position, waypoint, _settings._maxSpeed );
        }
        if ( _state == NavAgentState::FollowingFlow && _pFlowField != nullptr )
        {
            // 목표 칸 근처면 흐름장 대신 목표로 바로 — 흐름장은 목적지 칸 안에서 방향이 없다.
            if ( NavAgentInternal::getFlatDistance( _position, _target ) < _settings._slowDistance + grid.getCellSize() )
                return Steering::arrive( _position, _target, _settings._maxSpeed, _settings._slowDistance );
            const float3 direction = _pFlowField->sampleDirection( grid, _position );
            if ( direction.getLengthSquared() < MathUtil::kEpsilon )
                return Steering::arrive( _position, _target, _settings._maxSpeed, _settings._slowDistance );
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

    void NavAgent::update( const NavGrid& grid, const vector<float3>& listNeighbor, float32 deltaTime )
    {
        if ( deltaTime <= 0.0f )
            return;
        advanceWaypointIndex();
        float3 desired = computeDesiredVelocity( grid );
        if ( _settings._separationWeight > 0.0f && listNeighbor.empty() == false )
            desired = desired + Steering::separate( _position, _settings._radius, listNeighbor, _settings._radius ) * ( _settings._separationWeight * _settings._maxSpeed );
        desired   = NavAgentInternal::clampLength( NavAgentInternal::flatten( desired ), _settings._maxSpeed );
        _velocity = Steering::accelerate( _velocity, desired, _settings._maxAcceleration, deltaTime );

        const float3 before = _position;
        moveWithCollision( grid, _velocity * deltaTime );

        if ( isMoving() == false )
            return;
        const bool bOnLastPoint = _state == NavAgentState::FollowingFlow || _waypointIndex + 1 >= _listPathPoint.size();
        if ( NavAgentInternal::getFlatDistance( _position, _target ) <= _settings._arriveDistance && bOnLastPoint )
        {
            _state    = NavAgentState::Arrived;
            _velocity = float3{ 0.0f, 0.0f, 0.0f };
            return;
        }
        // 끼임 — 바라는 만큼의 1/10 도 못 움직이는 틱이 쌓이면.
        const float32 moved = NavAgentInternal::getFlatDistance( before, _position );
        _stuckTimer         = moved < _settings._maxSpeed * deltaTime * 0.1f ? _stuckTimer + deltaTime : 0.0f;
        if ( _stuckTimer >= _settings._stuckSeconds.toSecondsFloat32() ) // 누적기(`_stuckTimer`)와 같은 float 로 견준다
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
