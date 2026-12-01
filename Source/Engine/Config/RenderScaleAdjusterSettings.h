/**
 * @file RenderScaleAdjusterSettings.h
 * @brief 자동 렌더 배율 조정기(`RenderScaleAdjuster`)의 설정입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_render._autoRenderScale`)에 있고 이 헤더는 모양만 둡니다.
 * @details 렌더러 헤더(`RenderScaleAdjuster.h`)가 엔진 설정 전체를 끌어오지 않게 섹션 형식만 따로 둔다.
 */
#pragma once
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @struct RenderScaleAdjusterSettings
     * @brief 조정기의 설정입니다(모든 칸이 필수). 맞지 않으면 엔진 설정 읽기가 실패한다(기본값으로 대신하지 않는다).
     */
    REFLECT()
    struct SW_API RenderScaleAdjusterSettings
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "GPU frame time budget in ms (> 0)" )
        Duration _budgetMs{}; ///< 설정 글은 칸 이름의 단위(ms)로 센 수다(`PropertySerializer::readKeyUnitDuration`)
        PROPERTY( Required, Tooltip = "Lowest auto render scale, in (0, 1]" )
        float32 _minScale{ 0.0f };
        PROPERTY( Required, Tooltip = "Scale removed per step when the budget is broken (> 0)" )
        float32 _stepDown{ 0.0f };
        PROPERTY( Required, Tooltip = "Scale added per step while there is headroom (> 0, smaller than stepDown so the scale does not oscillate)" )
        float32 _stepUp{ 0.0f };
        PROPERTY( Required, Tooltip = "The budget is broken when GPU time exceeds budget times this (>= 1)" )
        float32 _overRatio{ 0.0f };
        PROPERTY( Required, Tooltip = "There is headroom when GPU time is under budget times this, in (0, 1)" )
        float32 _headroomRatio{ 0.0f };
        PROPERTY( Required, Tooltip = "Consecutive broken samples before stepping down (>= 1)" )
        uint32 _downFrames{ 0 };
        PROPERTY( Required, Tooltip = "Consecutive headroom samples before stepping up (>= 1)" )
        uint32 _upFrames{ 0 };
        PROPERTY( Required, Tooltip = "Samples ignored after a step - they were drawn at the old scale (readback ring + 1)" )
        uint32 _discardSamples{ 0 };

        /** @brief 칸의 범위와 칸 사이의 규칙을 봅니다(`EngineConfig::validate` · `RenderScaleAdjuster::configure` 가 부른다). */
        void validate( ValidationContext& context ) const
        {
            if ( _budgetMs <= Duration::zero() )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_budgetMs must be > 0" );
                return;
            }
            if ( _minScale <= 0.0f || _minScale > 1.0f )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_minScale must be in (0, 1]" );
                return;
            }
            if ( _stepDown <= 0.0f || _stepUp <= 0.0f )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_stepDown and _stepUp must be > 0" );
                return;
            }
            if ( _stepUp >= _stepDown )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_stepUp must be smaller than _stepDown (otherwise the scale oscillates)" );
                return;
            }
            if ( _overRatio < 1.0f )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_overRatio must be >= 1" );
                return;
            }
            if ( _headroomRatio <= 0.0f || _headroomRatio >= 1.0f )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_headroomRatio must be in (0, 1)" );
                return;
            }
            if ( _downFrames == 0 || _upFrames == 0 )
            {
                context.addError( "RenderScaleAdjusterSettings.Invalid", "_downFrames and _upFrames must be >= 1" );
                return;
            }
            return;
        }
    };
} // namespace sw
