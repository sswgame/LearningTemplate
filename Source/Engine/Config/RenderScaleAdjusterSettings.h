/**
 * @file RenderScaleAdjusterSettings.h
 * @brief 자동 렌더 배율 조정기(`RenderScaleAdjuster`)의 설정입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_render._autoRenderScale`)에 있고 이 헤더는 모양만 둡니다.
 * @details 렌더러 헤더(`RenderScaleAdjuster.h`)가 엔진 설정 전체를 끌어오지 않게 섹션 형식만 따로 둔다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @struct RenderScaleThermalLimit
     * @brief 열 상태 한 단계에서 조정기가 쓰는 제한입니다(`RenderScaleAdjusterSettings::_thermal*`). 범위와 단계 사이 차례는 바깥 설정의 `validate` 가 본다.
     */
    REFLECT()
    struct SW_API RenderScaleThermalLimit
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "GPU budget multiplier in this thermal state, in (0, 1] - a smaller budget makes the adjuster step down earlier" )
        float32 _budgetRatio{ 0.0f };
        PROPERTY( Required, Tooltip = "Highest auto render scale in this thermal state, in [minScale, 1]" )
        float32 _maxScale{ 0.0f };
    };

    /**
     * @struct RenderScaleAdjusterSettings
     * @brief 조정기의 설정입니다(모든 칸이 필수). 맞지 않으면 엔진 설정 읽기가 실패한다(기본값으로 대신하지 않는다).
     */
    REFLECT()
    struct SW_API RenderScaleAdjusterSettings
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "GPU frame time budget in ms (> 0)", Units = ms )
        Duration _budgetMs{}; ///< 설정 글은 `Units`(ms)로 센 수다(`PropertySerializer::readKeyUnitDuration`)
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

        // 열 상태 단계마다의 제한(`ThermalStatus` 의 Light ~ Shutdown). Unknown · None 은 제한하지 않는다. 뜨거운 단계일수록 느슨해지지 않아야 한다.
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalLight{};
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalModerate{};
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalSevere{};
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalCritical{};
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalEmergency{};
        PROPERTY( Required )
        RenderScaleThermalLimit _thermalShutdown{};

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
            const RenderScaleThermalLimit* const arrThermal[] = { &_thermalLight, &_thermalModerate, &_thermalSevere, &_thermalCritical, &_thermalEmergency, &_thermalShutdown };
            const RenderScaleThermalLimit*       pPrevious    = nullptr;
            for ( const RenderScaleThermalLimit* pLimit : arrThermal )
            {
                const bool bBudgetOutOfRange = pLimit->_budgetRatio <= 0.0f || pLimit->_budgetRatio > 1.0f;
                const bool bScaleOutOfRange  = pLimit->_maxScale < _minScale || pLimit->_maxScale > 1.0f;
                if ( bBudgetOutOfRange || bScaleOutOfRange )
                {
                    context.addError( "RenderScaleAdjusterSettings.Invalid", "_thermal* needs _budgetRatio in (0, 1] and _maxScale in [_minScale, 1]" );
                    return;
                }
                const bool bAbovePrevious = pPrevious != nullptr && ( pLimit->_budgetRatio > pPrevious->_budgetRatio || pLimit->_maxScale > pPrevious->_maxScale );
                if ( bAbovePrevious )
                {
                    context.addError( "RenderScaleAdjusterSettings.Invalid", "_thermal* must not loosen as the thermal state gets hotter (Light -> Shutdown)" );
                    return;
                }
                pPrevious = pLimit;
            }
            return;
        }
    };
} // namespace sw
