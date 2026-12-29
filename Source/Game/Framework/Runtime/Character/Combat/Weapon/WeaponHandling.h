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

    /**
     * @class WeaponHandling
     * @brief 정조준 섞임 · 숨 · 흔들림의 상태입니다. 시간은 `update` 로만 흐르고 난수가 없어 같은 입력이면 같은 흔들림입니다.
     */
    REFLECT()
    class SW_GAME_API WeaponHandling
    {
    public:
        /** @brief 이번 걸음의 조작입니다. */
        struct Input
        {
            bool _bAim{ false };        ///< 정조준 버튼
            bool _bHoldBreath{ false }; ///< 숨 참기 버튼
            bool _bMoving{ false };     ///< 걷고 있다(흔들림이 커진다)
            bool _bRested{ false };     ///< 총을 엄폐물이나 땅에 받쳤다(거치)
            bool _bLeanLeft{ false };   ///< 왼쪽 기울이기 버튼
            bool _bLeanRight{ false };  ///< 오른쪽 기울이기 버튼
        };

        REFLECT_BODY();

        /** @brief 시간을 흘립니다. 숨은 참는 동안 4 초에 다 쓰고 5 초에 다 찬다. 다 쓰면 절반이 찰 때까지 헐떡인다. */
        void update( GameSeconds frameTime, const WeaponDef& weapon, const Input& input );

        float32 getAimBlend() const { return _aimBlend; }
        float32 getBreath() const { return _breath; }
        /** @brief 지금 숨을 참아 조준선이 멎어 있으면 true 입니다. */
        bool isHoldingBreath() const { return _bHolding; }
        bool isExhausted() const { return _bExhausted; }
        bool isRested() const { return _bRested; }
        /** @brief 기울기입니다(-1 왼쪽 ~ 1 오른쪽). 0.2 초에 다 기운다(배틀그라운드 Q/E). */
        float32 getLeanBlend() const { return _leanBlend; }
        /** @brief 심박(분당)입니다. 걷거나 숨이 다하면 올라 천천히 내려오고, 높을수록 조준선이 더 흔들립니다(스나이퍼 엘리트). */
        float32 getHeartRate() const { return _heartRate; }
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
        PROPERTY( RuntimeState )
        bool _bRested{ false };
        PROPERTY( RuntimeState )
        float32 _leanBlend{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _heartRate{ 60.0f };
    };
} // namespace sw
