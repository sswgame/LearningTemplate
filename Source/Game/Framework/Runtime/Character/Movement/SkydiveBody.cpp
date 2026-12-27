#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/SkydiveBody.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    float3 SkydiveBody::computeVelocity( const SkydiveDef& settings, const float2& steer, SkydivePhase stage )
    {
        if ( stage == SkydivePhase::Landed )
            return float3{};
        const bool    bFreeFall  = stage == SkydivePhase::FreeFall;
        const float32 length     = steer.getLength();
        const float32 scale      = length > 1.0f ? 1.0f / length : 1.0f;
        const float32 horizontal = ( bFreeFall ? settings._freeFallHorizontalSpeed : settings._parachuteHorizontalSpeed ) * scale;
        const float32 vertical   = bFreeFall ? settings._freeFallSpeed : settings._parachuteSpeed;
        return float3{ steer._x * horizontal, -vertical, steer._y * horizontal };
    }

    SkydiveBody::SkydiveBody()
        : _settings{}
        , _position{}
        , _groundHeight{ 0.0f }
        , _stage{ SkydivePhase::Landed }
    {
    }

    void SkydiveBody::initialize( const SkydiveDef& settings, const float3& position, float32 groundHeight )
    {
        _settings     = settings;
        _position     = position;
        _groundHeight = groundHeight;
        _stage        = position._y > groundHeight ? SkydivePhase::FreeFall : SkydivePhase::Landed;
        if ( _stage == SkydivePhase::FreeFall && position._y - groundHeight <= settings._autoOpenHeight )
            _stage = SkydivePhase::Parachute;
    }

    bool SkydiveBody::tryOpenParachute()
    {
        if ( _stage != SkydivePhase::FreeFall )
            return false;
        _stage = SkydivePhase::Parachute;
        return true;
    }

    void SkydiveBody::serializeState( StateIO& io )
    {
        io.value( _position );
        io.value( _groundHeight );
        io.enumValue( _stage, SkydivePhase::Landed );
    }

    void SkydiveBody::update( float32 deltaTime, const float2& steer )
    {
        // 단계 경계(낙하산이 펴지는 높이, 땅)에서 걸음을 나눠, 예측과 같은 위치에 내리게 한다.
        while ( deltaTime > 0.0f && _stage != SkydivePhase::Landed )
        {
            const bool    bFreeFall   = _stage == SkydivePhase::FreeFall;
            const float3  velocity    = computeVelocity( _settings, steer, _stage );
            const float32 stageFloor  = bFreeFall ? _groundHeight + _settings._autoOpenHeight : _groundHeight;
            const float32 timeToFloor = MathUtil::max( 0.0f, ( _position._y - stageFloor ) / -velocity._y );
            const float32 used        = MathUtil::min( deltaTime, timeToFloor );
            _position += velocity * used;
            deltaTime -= used;
            if ( used < timeToFloor )
                break;
            _position._y = stageFloor;
            _stage       = bFreeFall ? SkydivePhase::Parachute : SkydivePhase::Landed;
        }
    }

    float3 SkydiveBody::predictLanding( const SkydiveDef& settings, const float3& position, float32 groundHeight, const float2& steer, SkydivePhase stage )
    {
        float3 landing = position;
        if ( stage == SkydivePhase::Landed )
            return landing;
        float32 height = MathUtil::max( 0.0f, position._y - groundHeight );
        if ( stage == SkydivePhase::FreeFall && height > settings._autoOpenHeight )
        {
            const float3  velocity = computeVelocity( settings, steer, SkydivePhase::FreeFall );
            const float32 time     = ( height - settings._autoOpenHeight ) / settings._freeFallSpeed;
            landing._x += velocity._x * time;
            landing._z += velocity._z * time;
            height = settings._autoOpenHeight;
        }
        const float3  velocity = computeVelocity( settings, steer, SkydivePhase::Parachute );
        const float32 time     = height / settings._parachuteSpeed;
        landing._x += velocity._x * time;
        landing._z += velocity._z * time;
        landing._y = groundHeight;
        return landing;
    }
} // namespace sw
