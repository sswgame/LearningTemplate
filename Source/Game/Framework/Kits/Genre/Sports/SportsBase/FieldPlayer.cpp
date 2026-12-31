#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        constexpr float32 kTurnSpeed = 0.2f; ///< 이보다 느리면 바라보는 쪽을 바꾸지 않는다(m/s). 멈추는 순간 떨리지 않게 한다
    } // namespace

    bool FieldBounds::contains( const float3& position ) const
    {
        const bool bInsideX = _min._x <= position._x && position._x <= _max._x;
        const bool bInsideZ = _min._y <= position._z && position._z <= _max._y;
        return bInsideX && bInsideZ;
    }

    float3 FieldBounds::clampInside( const float3& position, float32 margin ) const
    {
        return float3{ MathUtil::clamp( position._x, _min._x + margin, _max._x - margin ), position._y, MathUtil::clamp( position._z, _min._y + margin, _max._y - margin ) };
    }

    void FieldPlayer::step( const float3& move, float32 maxSpeed, const FieldPlayerRules& rules, const FieldBounds& bounds, StepSeconds stepTime )
    {
        const float32 seconds = stepTime.count();
        const float3  wanted  = move.getHorizontal().clampedToLength( 1.0f ) * maxSpeed;
        _velocity             = float3::moveToward( _velocity, wanted, rules._acceleration * seconds );
        _facing               = _velocity.normalizedOr( _facing, kTurnSpeed );
        const float3 moved    = _position + _velocity * seconds;
        _position             = bounds.clampInside( moved, rules._bodyRadius );
        // 경계에 막힌 축은 속도도 멈춘다. 남겨 두면 돌아설 때 막힌 만큼 늦게 떨어진다.
        if ( MathUtil::isNearlyEqual( moved._x, _position._x ) == false )
            _velocity._x = 0.0f;
        if ( MathUtil::isNearlyEqual( moved._z, _position._z ) == false )
            _velocity._z = 0.0f;
    }

    void FieldPlayer::resolveOverlap( FieldPlayer& inoutFirst, FieldPlayer& inoutSecond, const FieldPlayerRules& rules )
    {
        const float3  offset  = ( inoutSecond._position - inoutFirst._position ).getHorizontal();
        const float32 overlap = rules._bodyRadius * 2.0f - offset.getLength();
        if ( overlap <= 0.0f )
            return;
        const float3 push     = offset.normalizedOr( float3::UnitX, MathUtil::kEpsilon ) * ( overlap * 0.5f );
        inoutFirst._position  = inoutFirst._position - push;
        inoutSecond._position = inoutSecond._position + push;
    }
} // namespace sw
