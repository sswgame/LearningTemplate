/**
 * @file ScreenEffectDef.h
 * @brief 화면을 덮고 드러내는 효과 하나의 저작 데이터입니다(종류 · 색 · 길이 · 곡선).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Curve/BlendCurve.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 화면을 덮는 방식입니다. */
    ENUM()
    enum class ScreenEffectType : uint8
    {
        Fade = 0, ///< 화면 전체가 함께 짙어진다
        Wipe,     ///< 판이 왼쪽에서 오른쪽으로 덮고, 드러낼 때 같은 방향으로 걷힌다
    };

    /**
     * @brief 화면을 덮거나 드러내는 효과 하나입니다. `<Effect type="Wipe" color="0,0,0,1" duration="0.35" curve="Linear"/>` 꼴로 적습니다.
     * @details 언리얼 `APlayerCameraManager::StartCameraFade` 의 색 · 길이에 종류와 곡선을 더한 것이다. 그리는 쪽은 로딩 화면 서브시스템이 연 판 하나다(`LoadingScreenSubsystem`).
     */
    REFLECT()
    struct SW_GAME_API ScreenEffectDef
    {
        REFLECT_BODY();

        PROPERTY( Color, Tooltip = "Color of the cover" )
        float4 _color{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Length of the cover or the reveal; 0 finishes on the next frame", Units = s )
        Duration _duration{ Duration::fromMilliseconds( 350 ) };
        PROPERTY( Tooltip = "Fade darkens the whole screen, Wipe slides the cover from left to right" )
        ScreenEffectType _type{ ScreenEffectType::Fade };
        PROPERTY( Tooltip = "Progress curve" )
        BlendCurve _curve{ BlendCurve::Linear };

        /** @brief 진행 @p normalizedTime(0..1)의 비율(0..1)입니다. */
        [[nodiscard]] float32 evaluateProgress( float32 normalizedTime ) const
        {
            BlendCurveDef curve{};
            curve._duration = _duration;
            curve._curve    = _curve;
            return curve.evaluateWeight( normalizedTime );
        }
    };
} // namespace sw
