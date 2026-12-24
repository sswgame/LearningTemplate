/**
 * @file WeaponHandling.h
 * @brief 총을 든 사람의 조작 상태입니다. 정조준 섞임, 숨 참기, 조준 흔들림을 담습니다.
 * @details 총마다가 아니라 사람마다 하나입니다. 값(시간, 흔들림 폭, 퍼짐 배율)은 든 총의 `WeaponDef` 가 정합니다(스나이퍼 엘리트의 빈 폐 호흡, 배틀필드의 숨 참기).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WeaponDef;

    /** @brief 이번 걸음의 조작입니다. */
    struct WeaponHandlingInput
    {
        bool _bAim{ false };        ///< 정조준 버튼
        bool _bHoldBreath{ false }; ///< 숨 참기 버튼
        bool _bMoving{ false };     ///< 걷고 있다(흔들림이 커진다)
    };

    /**
     * @class WeaponHandling
     * @brief 정조준 섞임 · 숨 · 흔들림의 상태입니다. 시간은 `update` 로만 흐르고 난수가 없어 같은 입력이면 같은 흔들림입니다.
     */
    REFLECT()
    class SW_GAME_API WeaponHandling
    {
    public:
        REFLECT_BODY();

        /** @brief 시간을 흘립니다. 숨은 참는 동안 4 초에 다 쓰고 5 초에 다 찬다. 다 쓰면 절반이 찰 때까지 헐떡인다. */
        void update( GameSeconds frameTime, const WeaponDef& weapon, const WeaponHandlingInput& input );

        float32 getAimBlend() const { return _aimBlend; }
        float32 getBreath() const { return _breath; }
        bool    isExhausted() const { return _bExhausted; }
        /** @brief 지금 정조준 정도의 퍼짐 배율입니다. */
        float32 getSpreadScale( const WeaponDef& weapon ) const;
        /** @brief 조준선이 흔들린 각(라디안, x 오른쪽 · y 위)입니다. 정조준하지 않으면 0 입니다. */
        float2 computeSway( const WeaponDef& weapon ) const;

    private:
        PROPERTY( RuntimeState, Min = 0 )
        float32 _aimBlend{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _breath{ 1.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _swayTime{ 0.0f };
        PROPERTY( RuntimeState )
        bool _bExhausted{ false };
        PROPERTY( RuntimeState )
        bool _bHolding{ false };
        PROPERTY( RuntimeState )
        bool _bMoving{ false };
    };
} // namespace sw
