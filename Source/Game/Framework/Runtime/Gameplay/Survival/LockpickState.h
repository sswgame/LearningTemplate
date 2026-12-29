/**
 * @file LockpickState.h
 * @brief 잠긴 문 · 상자를 따는 규칙입니다(스카이림 · 폴아웃: 맞는 각도에 가까울수록 자물쇠가 더 돌고, 틀리면 따개가 닳아 부러진다).
 * @details 협동 수집 키트의 따개는 산 물건이 있으면 문이 열리는 것뿐이라 따는 행동이 없다. 이것은 그 키트 밖에서 쓰는 행동이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    struct ItemDef;

    /** @brief 자물쇠 하나를 따는 상태입니다. 각도는 -90 ~ 90 도입니다. */
    REFLECT()
    struct SW_GAME_API LockpickState
    {
        REFLECT_BODY();

        static constexpr Radians kAngleLimit = Radians::fromDegrees( 90.0f );

        PROPERTY( RuntimeState )
        Radians _angle{}; ///< 지금 따개 각도
        PROPERTY( RuntimeState )
        Radians _step{ Radians::fromDegrees( 40.0f ) }; ///< 다음에 옮길 각
        PROPERTY( RuntimeState )
        float32 _direction{ 1.0f };
        PROPERTY( RuntimeState )
        float32 _lastRatio{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _wear{ 0 }; ///< 지금 따개가 버틴 횟수
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOpen{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRewarded{ SW_FALSE }; ///< 안에 든 보상을 내줬다

        /** @brief 각도 @p angle 에서 자물쇠가 도는 비율(0 ~ 1)입니다. 1 이면 열립니다. */
        [[nodiscard]] static float32 computeTurnRatio( Radians angle, Radians sweetAngle, Radians tolerance );

        /**
         * @brief 한 번 돌려 봅니다. 열리면 `_bOpen`, 아니면 따개가 닳고 다음 각도를 고릅니다(앞 시도보다 덜 돌았으면 방향을 바꾸고 걸음을 반으로).
         * @return 따개가 이번에 부러졌으면 true 입니다(`_wear` 는 0 으로 돌아간다).
         */
        bool attempt( Radians sweetAngle, Radians tolerance, int32 pickDurability );
    };
} // namespace sw
