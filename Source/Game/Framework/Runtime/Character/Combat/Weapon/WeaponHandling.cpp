#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponHandling.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"

namespace sw
{
    namespace
    {
        struct WeaponHandlingInternal
        {
            static constexpr float32 kBreathDrain        = 0.25f; ///< 초당 쓰는 숨(4 초)
            static constexpr float32 kBreathRecover      = 0.2f;  ///< 초당 차는 숨(5 초)
            static constexpr float32 kBreathResume       = 0.5f;  ///< 헐떡임이 끝나는 숨
            static constexpr float32 kHeldSwayScale      = 0.1f;
            static constexpr float32 kExhaustedSwayScale = 2.5f;
            static constexpr float32 kMovingSwayScale    = 2.0f;
            static constexpr float32 kSwayYawSpeed       = 1.7f; ///< rad/s. 두 축의 비가 정수가 아니라 8 자 모양이 되풀이되지 않아 보인다
            static constexpr float32 kSwayPitchSpeed     = 2.6f;
            static constexpr float32 kSwayPitchRatio     = 0.6f;
            static constexpr float32 kLeanSpeed          = 5.0f;   ///< 초당 기울기(0.2 초)
            static constexpr float32 kRestingHeartRate   = 60.0f;  ///< 분당
            static constexpr float32 kMovingHeartRate    = 110.0f; ///< 걷는 동안 오르는 목표
            static constexpr float32 kExhaustedHeartRate = 140.0f; ///< 숨이 다한 동안의 목표
            static constexpr float32 kHeartRise          = 25.0f;  ///< 초당 오르는 박동
            static constexpr float32 kHeartFall          = 10.0f;  ///< 초당 내리는 박동
            static constexpr float32 kHeartSwayPerBeat   = 0.01f;  ///< 안정 심박보다 1 많을 때마다 흔들림 1 % 더
        };
    } // namespace

    void WeaponHandling::update( GameSeconds frameTime, const WeaponDef& weapon, const WeaponHandlingInput& input )
    {
        using Internal          = WeaponHandlingInternal;
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        const float32 adsSeconds = weapon._adsTime.toSecondsFloat32();
        const float32 blendStep  = adsSeconds > 0.0f ? deltaTime / adsSeconds : 1.0f;
        _aimBlend                = MathUtil::clamp( _aimBlend + ( input._bAim ? blendStep : -blendStep ), 0.0f, 1.0f );

        _bMoving  = input._bMoving;
        _bHolding = input._bHoldBreath && input._bAim && _bExhausted == false && _breath > 0.0f;
        if ( _bHolding )
        {
            _breath = MathUtil::max( 0.0f, _breath - Internal::kBreathDrain * deltaTime );
            if ( _breath <= 0.0f )
                _bExhausted = true;
        }
        else
        {
            _breath = MathUtil::min( 1.0f, _breath + Internal::kBreathRecover * deltaTime );
            if ( _breath >= Internal::kBreathResume )
                _bExhausted = false;
        }
        _swayTime += deltaTime;
        _bRested = input._bRested && input._bAim;

        const float32 leanTarget = ( input._bLeanRight ? 1.0f : 0.0f ) - ( input._bLeanLeft ? 1.0f : 0.0f );
        const float32 leanStep   = Internal::kLeanSpeed * deltaTime;
        _leanBlend += MathUtil::clamp( leanTarget - _leanBlend, -leanStep, leanStep );

        float32 heartTarget = _bMoving ? Internal::kMovingHeartRate : Internal::kRestingHeartRate;
        if ( _bExhausted )
            heartTarget = Internal::kExhaustedHeartRate;
        _heartRate += MathUtil::clamp( heartTarget - _heartRate, -Internal::kHeartFall * deltaTime, Internal::kHeartRise * deltaTime );
    }

    float32 WeaponHandling::getSpreadScale( const WeaponDef& weapon ) const
    {
        return 1.0f + ( weapon._adsSpreadScale - 1.0f ) * _aimBlend;
    }

    float2 WeaponHandling::computeSway( const WeaponDef& weapon ) const
    {
        using Internal    = WeaponHandlingInternal;
        float32 amplitude = weapon._swayAngle.radians() * _aimBlend;
        if ( _bMoving )
            amplitude *= Internal::kMovingSwayScale;
        if ( _bHolding )
            amplitude *= Internal::kHeldSwayScale;
        else if ( _bExhausted )
            amplitude *= Internal::kExhaustedSwayScale;
        if ( _bRested )
            amplitude *= weapon._restedSwayScale;
        amplitude *= 1.0f + ( _heartRate - Internal::kRestingHeartRate ) * Internal::kHeartSwayPerBeat;
        return float2{ amplitude * MathUtil::sin( _swayTime * Internal::kSwayYawSpeed ),
                       amplitude * Internal::kSwayPitchRatio * MathUtil::sin( _swayTime * Internal::kSwayPitchSpeed ) };
    }
} // namespace sw
