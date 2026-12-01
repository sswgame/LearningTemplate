#include "pch.h"

#include "GameFramework/Runtime/Character/Combat/Health/RegenGauge.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/Foundation/GameData/ConfigRangeUtil.h"

namespace sw
{
    RegenGauge::RegenGauge()
        : _settings{}
        , _value{ 0.0f }
        , _maxBonus{ 0.0f }
        , _regenScale{ 1.0f }
        , _timeSinceUse{ 0.0f }
        , _overheatPenalty{}
        , _bLocked{ SW_FALSE }
    {
        // 기본 설정은 선언된 범위 안이다(테스트 `RegenGaugeRefusesOutOfRangeSettingsInsteadOfClamping` 이 지킨다) — 검사하지 않고 바로 쓴다.
        applySettings( RegenGaugeSettings{} );
    }

    bool RegenGauge::initialize( const RegenGaugeSettings& settings )
    {
        const string rangeError = ConfigRangeUtil::describeRangeErrors( settings );
        if ( rangeError.empty() == false )
        {
            SW_LOG_ERROR_ID( "RegenGauge.RegenGaugeRefusedSettings", "RegenGauge: refused settings - %#", rangeError.c_str() );
            return false;
        }
        applySettings( settings );
        return true;
    }

    void RegenGauge::reset()
    {
        applySettings( RegenGaugeSettings( _settings ) );
    }

    void RegenGauge::applySettings( const RegenGaugeSettings& settings )
    {
        _settings   = settings;
        _maxBonus   = 0.0f;
        _regenScale = 1.0f;
        refill();
    }

    bool RegenGauge::trySpend( float32 amount )
    {
        if ( _bLocked == SW_TRUE || amount < 0.0f )
            return false;
        if ( _settings._bOverheatMode == SW_TRUE )
        {
            if ( _value + amount > getMax() )
                return false;
            _value += amount;
            markUsed();
            if ( _value >= getMax() )
            {
                _bLocked = SW_TRUE;
                _overheatPenalty.start( static_cast<float32>( _settings._overheatCooldownSeconds.toSeconds() ) );
            }
            return true;
        }
        if ( _value < amount )
            return false;
        _value -= amount;
        markUsed();
        if ( _value <= 0.0f && _settings._exhaustThreshold > 0.0f )
        {
            _value   = 0.0f;
            _bLocked = SW_TRUE;
        }
        return true;
    }

    bool RegenGauge::drain( float32 rate, float32 deltaTime )
    {
        if ( _bLocked == SW_TRUE )
            return false;
        const float32 amount = MathUtil::max( 0.0f, rate ) * MathUtil::max( 0.0f, deltaTime );
        if ( _settings._bOverheatMode == SW_TRUE )
        {
            _value = MathUtil::min( getMax(), _value + amount );
            markUsed();
            if ( _value >= getMax() )
            {
                _bLocked = SW_TRUE;
                _overheatPenalty.start( static_cast<float32>( _settings._overheatCooldownSeconds.toSeconds() ) );
                return false;
            }
            return true;
        }
        if ( _value <= 0.0f )
        {
            // 바닥에 닿은 채 계속 쓰려 한다 — 쓰는 중이니 회복 지연을 다시 센다(0 에 붙잡혀 있어도 다시 차지 않게).
            if ( amount > 0.0f )
                markUsed();
            return false;
        }
        _value -= amount;
        markUsed();
        if ( _value > 0.0f )
            return true;
        _value = 0.0f;
        if ( _settings._exhaustThreshold > 0.0f )
            _bLocked = SW_TRUE;
        return false;
    }

    float32 RegenGauge::reduce( float32 amount )
    {
        if ( amount <= 0.0f )
            return 0.0f;
        markUsed();
        if ( _settings._bOverheatMode == SW_TRUE )
        {
            const float32 before = _value;
            _value               = MathUtil::min( getMax(), _value + amount );
            if ( _value >= getMax() && _bLocked == SW_FALSE )
            {
                _bLocked = SW_TRUE;
                _overheatPenalty.start( static_cast<float32>( _settings._overheatCooldownSeconds.toSeconds() ) );
            }
            return _value - before;
        }
        const float32 reduced = MathUtil::min( _value, amount );
        _value -= reduced;
        if ( _value <= 0.0f && _settings._exhaustThreshold > 0.0f )
        {
            _value   = 0.0f;
            _bLocked = SW_TRUE;
        }
        return reduced;
    }

    void RegenGauge::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        if ( _overheatPenalty.isActive() )
        {
            // 과열 벌칙 — 이 시간 동안은 식지도 않는다. 벌칙이 끝난 걸음의 남은 몫은 버린다.
            _overheatPenalty.update( frameTime );
            return;
        }
        _timeSinceUse += deltaTime;
        // 이번 걸음 중 지연이 끝난 뒤의 몫만 찬다(걸음 크기가 달라도 같은 결과).
        const float32 regenTime = MathUtil::clamp( _timeSinceUse - static_cast<float32>( _settings._regenDelaySeconds.toSeconds() ), 0.0f, deltaTime );
        if ( regenTime <= 0.0f || _settings._regenRate <= 0.0f )
            return;
        const float32 amount = _settings._regenRate * _regenScale * regenTime;
        if ( _settings._bOverheatMode == SW_TRUE )
            _value = MathUtil::max( 0.0f, _value - amount );
        else
            _value = MathUtil::min( getMax(), _value + amount );
        releaseLockIfRecovered();
    }

    void RegenGauge::restore( float32 amount )
    {
        if ( amount <= 0.0f )
            return;
        if ( _settings._bOverheatMode == SW_TRUE )
            _value = MathUtil::max( 0.0f, _value - amount );
        else
            _value = MathUtil::min( getMax(), _value + amount );
        releaseLockIfRecovered();
    }

    void RegenGauge::refill()
    {
        _value        = _settings._bOverheatMode == SW_TRUE ? 0.0f : getMax();
        _timeSinceUse = static_cast<float32>( _settings._regenDelaySeconds.toSeconds() );
        _overheatPenalty.clear();
        _bLocked = SW_FALSE;
    }

    void RegenGauge::setMaxBonus( float32 bonus )
    {
        const float32 oldMax = getMax();
        _maxBonus            = MathUtil::max( -_settings._max + 1.0e-3f, bonus );
        const float32 delta  = getMax() - oldMax;
        if ( _settings._bOverheatMode == SW_FALSE && delta > 0.0f )
            _value += delta;
        _value = MathUtil::min( _value, getMax() );
    }

    float32 RegenGauge::getRatio() const
    {
        return MathUtil::saturate( _value / getMax() );
    }

    bool RegenGauge::canUse() const
    {
        if ( _bLocked == SW_TRUE )
            return false;
        return _settings._bOverheatMode == SW_TRUE ? _value < getMax() : _value > 0.0f;
    }

    void RegenGauge::markUsed()
    {
        _timeSinceUse = 0.0f;
    }

    void RegenGauge::releaseLockIfRecovered()
    {
        if ( _bLocked == SW_FALSE || _overheatPenalty.isActive() )
            return;
        const bool bRecovered = _settings._bOverheatMode == SW_TRUE ? _value <= _settings._overheatRecoverLevel : _value >= _settings._exhaustThreshold;
        if ( bRecovered )
            _bLocked = SW_FALSE;
    }

    void RegenGauge::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.value( _overheatPenalty );   // 리플렉션 밖 값 — `Countdown` 은 늦음까지 싣는 손 코덱이 있다
        io.check( _value <= getMax() ); // 칸 사이 검사 — 최대는 설정 + 보너스다
    }

} // namespace sw
