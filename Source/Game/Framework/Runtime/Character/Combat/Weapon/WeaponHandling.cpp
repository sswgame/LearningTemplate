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
        return float2{ amplitude * MathUtil::sin( _swayTime * Internal::kSwayYawSpeed ),
                       amplitude * Internal::kSwayPitchRatio * MathUtil::sin( _swayTime * Internal::kSwayPitchSpeed ) };
    }
} // namespace sw
