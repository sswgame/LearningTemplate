#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/Registry/CameraShakeChannel.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kShakeVerticalFrequencyScale = 1.3f; ///< 세로 흔들림은 가로와 다른 주기로 돈다
        constexpr float32 kShakeVerticalAmplitudeScale = 0.75f;
        constexpr float32 kShakeFieldOfViewMargin      = 0.01f;
    } // namespace

    float32 CameraImpulseListener::Impulse::computeEnvelope() const
    {
        const float32 duration = _def._duration.toSecondsFloat32();
        if ( duration <= 0.0f || _elapsed >= duration )
            return 0.0f;
        // 남은 비율이 끝에서 정확히 0 을 보장하고, 감쇠 시간이 있으면 처음이 더 세다.
        const float32 remaining    = MathUtil::saturate( 1.0f - _elapsed / duration );
        const float32 decaySeconds = _def._decay.toSecondsFloat32(); // 누적기(`_elapsed`)와 같은 float 로 견준다
        const float32 decay        = decaySeconds > 0.0f ? MathUtil::exp( -_elapsed / decaySeconds ) : 1.0f;
        return remaining * decay;
    }

    CameraShakeOffset CameraImpulseListener::Impulse::computeOffset( const float3& listenerPosition ) const
    {
        CameraShakeOffset offset{};
        float32           falloff = 1.0f;
        if ( _def._falloffRadius > 0.0f )
            falloff = MathUtil::saturate( 1.0f - ( listenerPosition - _origin ).getLength() / _def._falloffRadius );
        const float32 amplitude = _def._amplitude * computeEnvelope() * falloff;
        if ( amplitude <= 0.0f )
            return offset;
        // 위상은 흐른 시간으로 간다. 두 축의 진동수를 어긋나게 해 한 직선 위를 오가지 않게 한다.
        const float32 horizontal = MathUtil::sin( _elapsed * _def._frequency ) * amplitude;
        const float32 vertical   = MathUtil::cos( _elapsed * ( _def._frequency * kShakeVerticalFrequencyScale ) ) * ( amplitude * kShakeVerticalAmplitudeScale );
        offset._position         = float3{ horizontal, vertical, 0.0f };
        offset._rotation         = float3{ vertical * _def._rotationScale, horizontal * _def._rotationScale, 0.0f };
        return offset;
    }

    CameraImpulseListener::CameraImpulseListener()
        : _listImpulse{}
    {
    }

    void CameraImpulseListener::addImpulse( const CameraImpulseDef& def, const float3& origin )
    { addImpulse( def, origin, 0 ); }

    void CameraImpulseListener::addImpulse( const CameraImpulseDef& def, const float3& origin, uint32 playID )
    {
        if ( def._duration <= Duration::zero() || def._amplitude <= 0.0f )
            return;
        Impulse impulse;
        impulse._def    = def;
        impulse._origin = origin;
        impulse._playID = playID;
        _listImpulse.push_back( impulse );
    }

    void CameraImpulseListener::addRequest( const CameraShakeRequest& request )
    {
        if ( request._bStop )
        {
            VectorUtil::removeIf( _listImpulse, [&request]( const Impulse& impulse )
            { return impulse._playID == request._playID; } );
            return;
        }
        CameraImpulseDef def;
        def._amplitude     = request._amplitude;
        def._duration      = request._duration;
        def._frequency     = request._frequency;
        def._falloffRadius = request._falloffRadius;
        addImpulse( def, request._origin, request._playID );
    }

    void CameraImpulseListener::applyWorldOffset( const float3& delta )
    {
        for ( Impulse& impulse : _listImpulse )
        {
            impulse._origin += delta;
        }
    }

    void CameraImpulseListener::step( float32 deltaTime )
    {
        const float32 elapsed = MathUtil::max( 0.0f, deltaTime );
        for ( Impulse& impulse : _listImpulse )
        {
            impulse._elapsed += elapsed;
        }
        VectorUtil::removeIf( _listImpulse, []( const Impulse& impulse )
        { return impulse.isFinished(); } );
    }

    CameraShakeOffset CameraImpulseListener::computeOffset( const float3& listenerPosition ) const
    {
        CameraShakeOffset sum{};
        for ( const Impulse& impulse : _listImpulse )
        {
            sum += impulse.computeOffset( listenerPosition );
        }
        return sum;
    }

    float32 CameraFieldOfViewKickListener::Kick::computeEnvelope() const
    {
        // 오르내림은 블렌드 곡선(SmoothStep)과 같은 함수다 — 끝 속도가 0 이라 툭 끊기지 않는다.
        const BlendCurveDef smooth{};
        if ( _elapsed < 0.0f || isFinished() )
            return 0.0f;
        // 누적기(`_elapsed`)와 같은 float 로 견준다.
        const float32 attack  = _def._attack.toSecondsFloat32();
        const float32 hold    = _def._holdTime.toSecondsFloat32();
        const float32 release = _def._release.toSecondsFloat32();
        if ( _elapsed < attack )
            return smooth.evaluateWeight( _elapsed / attack );
        const float32 released = _elapsed - attack - hold;
        if ( released <= 0.0f )
            return 1.0f;
        return release > 0.0f ? 1.0f - smooth.evaluateWeight( released / release ) : 0.0f;
    }

    CameraFieldOfViewKickListener::CameraFieldOfViewKickListener()
        : _listKick{}
    {
    }

    void CameraFieldOfViewKickListener::addKick( const CameraFieldOfViewKickDef& def )
    {
        const Duration length = def._attack + def._holdTime + def._release;
        if ( length <= Duration::zero() || def._amount == 0.0f )
            return;
        Kick kick;
        kick._def = def;
        _listKick.push_back( kick );
    }

    void CameraFieldOfViewKickListener::step( float32 deltaTime )
    {
        const float32 elapsed = MathUtil::max( 0.0f, deltaTime );
        for ( Kick& kick : _listKick )
        {
            kick._elapsed += elapsed;
        }
        VectorUtil::removeIf( _listKick, []( const Kick& kick )
        { return kick.isFinished(); } );
    }

    float32 CameraFieldOfViewKickListener::computeScale() const
    {
        float32 scale = 1.0f;
        for ( const Kick& kick : _listKick )
        {
            scale += kick._def._amount * kick.computeEnvelope();
        }
        return MathUtil::max( kMinScale, scale );
    }

    CameraPose CameraFieldOfViewKickListener::applyToPose( const CameraPose& pose ) const
    {
        const float32 scale  = computeScale();
        CameraPose    kicked = pose;
        kicked._fieldOfViewY = MathUtil::min( pose._fieldOfViewY * scale, MathUtil::kPi - kShakeFieldOfViewMargin );
        kicked._orthoHeight  = pose._orthoHeight * scale;
        return kicked;
    }
} // namespace sw
