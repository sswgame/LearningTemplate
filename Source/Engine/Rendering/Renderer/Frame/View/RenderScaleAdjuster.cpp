#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderScaleAdjuster.h"

#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    RenderScaleAdjuster::RenderScaleAdjuster()
        : _config{}
        , _scale{ 1.0f }
        , _overCount{ 0 }
        , _underCount{ 0 }
        , _lastSerial{ 0 }
        , _discardCount{ 0 }
        , _thermalStatus{ ThermalStatus::Unknown }
        , _bConfigured{ SW_FALSE }
    {
    }

    bool RenderScaleAdjuster::configure( const RenderScaleAdjusterSettings& config )
    {
        if ( ValidationContext::validateToExpected( config, {} ).has_value() == false )
            return false;
        _config      = config;
        _bConfigured = SW_TRUE;
        reset();
        return true;
    }

    void RenderScaleAdjuster::reset()
    {
        _scale        = getMaxScale();
        _overCount    = 0;
        _underCount   = 0;
        _discardCount = 0;
    }

    void RenderScaleAdjuster::setThermalStatus( ThermalStatus status )
    {
        if ( status == _thermalStatus )
            return;
        _thermalStatus         = status;
        const float32 maxScale = getMaxScale();
        if ( _scale <= maxScale )
            return; // 식으면 상한만 풀린다. 배율은 여유 표본을 모아 한 단계씩 오른다
        _scale        = maxScale;
        _overCount    = 0;
        _underCount   = 0;
        _discardCount = _config._discardSamples;
    }

    const RenderScaleThermalLimit* RenderScaleAdjuster::findThermalLimit() const
    {
        if ( _bConfigured == false )
            return nullptr;
        switch ( _thermalStatus )
        {
            case ThermalStatus::Unknown:
            case ThermalStatus::None:
                return nullptr;
            case ThermalStatus::Light:
                return &_config._thermalLight;
            case ThermalStatus::Moderate:
                return &_config._thermalModerate;
            case ThermalStatus::Severe:
                return &_config._thermalSevere;
            case ThermalStatus::Critical:
                return &_config._thermalCritical;
            case ThermalStatus::Emergency:
                return &_config._thermalEmergency;
            case ThermalStatus::Shutdown:
                return &_config._thermalShutdown;
        }
        return nullptr;
    }

    float32 RenderScaleAdjuster::getMaxScale() const
    {
        const RenderScaleThermalLimit* pLimit = findThermalLimit();
        return pLimit != nullptr ? pLimit->_maxScale : 1.0f;
    }

    bool RenderScaleAdjuster::applyClockState( GPUFrameClockState state )
    {
        if ( state != GPUFrameClockState::Unsupported )
            return true;
        reset();
        return false;
    }

    float32 RenderScaleAdjuster::update( const GPUFrameSample& sample )
    {
        if ( _bConfigured == false )
            return 1.0f;
        // 표본은 몇 프레임 늦고 같은 것이 여러 프레임 이어진다 — 순번이 바뀐 것만 센다.
        if ( sample._serial == 0 || sample._serial == _lastSerial )
            return _scale;
        _lastSerial = sample._serial;
        // 단계를 바꾼 직후의 표본은 옛 배율로 그린 프레임이다.
        if ( _discardCount > 0 )
        {
            --_discardCount;
            return _scale;
        }
        const RenderScaleThermalLimit* pLimit      = findThermalLimit();
        const float32                  budgetRatio = pLimit != nullptr ? pLimit->_budgetRatio : 1.0f;
        const float32                  frameMs     = sample._gpuMs;
        const float32                  budgetMs    = budgetRatio * static_cast<float32>( _config._budget.toNanoseconds() ) / static_cast<float32>( constant::time::kNanosecondsPerMillisecond ); // GPU 표본이 ms 실수라 예산도 같은 단위로 견준다
        const bool                     bOver       = frameMs > budgetMs * _config._overRatio;
        const bool                     bUnder      = frameMs < budgetMs * _config._headroomRatio;
        _overCount                                 = bOver ? _overCount + 1 : 0;
        _underCount                                = bUnder ? _underCount + 1 : 0;
        if ( _overCount >= _config._downFrames )
        {
            _scale        = MathUtil::max( _config._minScale, _scale - _config._stepDown );
            _overCount    = 0;
            _underCount   = 0;
            _discardCount = _config._discardSamples;
        }
        else if ( _underCount >= _config._upFrames )
        {
            _scale        = MathUtil::min( getMaxScale(), _scale + _config._stepUp );
            _overCount    = 0;
            _underCount   = 0;
            _discardCount = _config._discardSamples;
        }
        return _scale;
    }
} // namespace sw
