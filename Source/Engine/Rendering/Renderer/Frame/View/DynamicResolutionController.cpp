#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/DynamicResolutionController.h"

#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    DynamicResolutionController::DynamicResolutionController()
        : _config{}
        , _scale{ 1.0f }
        , _overCount{ 0 }
        , _underCount{ 0 }
        , _lastSerial{ 0 }
        , _discardCount{ 0 }
        , _frameRateLimit{ 0 }
        , _thermalStatus{ ThermalStatus::Unknown }
        , _bConfigured{ SW_FALSE }
    {
    }

    bool DynamicResolutionController::configure( const DynamicResolutionSettings& config )
    {
        if ( ValidationContext::validateToExpected( config, {} ).has_value() == false )
            return false;
        _config      = config;
        _bConfigured = SW_TRUE;
        reset();
        return true;
    }

    void DynamicResolutionController::reset()
    {
        _scale        = getMaxScale();
        _overCount    = 0;
        _underCount   = 0;
        _discardCount = 0;
    }

    void DynamicResolutionController::setThermalStatus( ThermalStatus status )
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

    const DynamicResolutionThermalLimit* DynamicResolutionController::findThermalLimit() const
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

    float32 DynamicResolutionController::getMaxScale() const
    {
        const DynamicResolutionThermalLimit* pLimit = findThermalLimit();
        return pLimit != nullptr ? pLimit->_maxScale : 1.0f;
    }

    bool DynamicResolutionController::applyTimerState( GPUFrameTimerState state )
    {
        if ( state != GPUFrameTimerState::Unsupported )
            return true;
        reset();
        return false;
    }

    float32 DynamicResolutionController::update( const GPUFrameSample& sample )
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
        const DynamicResolutionThermalLimit* pLimit      = findThermalLimit();
        const float32                        budgetRatio = pLimit != nullptr ? pLimit->_budgetRatio : 1.0f;
        const float32                        frameMs     = sample._gpuMs;
        // 프레임 상한이 있으면 예산은 그 프레임 주기다(유니티 Adaptive Performance 가 targetFrameRate 로 잡는 것과 같다) — 30 fps 로 묶은 기기에서 16.7 ms 를 좇아 배율을 내리지 않는다.
        const Duration budget   = _frameRateLimit > 0 ? Duration::fromSeconds( 1 ) / _frameRateLimit : _config._budget;
        const float32  budgetMs = budgetRatio * static_cast<float32>( budget.toNanoseconds() ) / static_cast<float32>( constant::time::kNanosecondsPerMillisecond ); // GPU 표본이 ms 실수라 예산도 같은 단위로 견준다
        const bool     bOver    = frameMs > budgetMs * _config._overRatio;
        const bool     bUnder   = frameMs < budgetMs * _config._headroomRatio;
        _overCount              = bOver ? _overCount + 1 : 0;
        _underCount             = bUnder ? _underCount + 1 : 0;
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
