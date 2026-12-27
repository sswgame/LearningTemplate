#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    RegenGauge::RegenGauge()
        : _settings{}
    {
        // 기본 설정은 선언된 범위 안이다(테스트 `RegenGaugeRefusesOutOfRangeSettingsInsteadOfClamping` 이 지킨다) — 검사하지 않고 바로 쓴다.
        applySettings( RegenGaugeRules{} );
    }

    bool RegenGauge::initialize( const RegenGaugeRules& settings )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "RegenGauge" ) == false )
            return false;
        applySettings( settings );
        _bSettingsGiven = SW_TRUE;
        return true;
    }

    bool RegenGauge::replaceSettings( const RegenGaugeRules& settings )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "RegenGauge" ) == false )
            return false;
        if ( _value > settings._max + _maxBonus )
        {
            SW_LOG_ERROR_ID( "RegenGauge.RestoredStateAboveSettings", "RegenGauge: the restored value %# is above the settings max %#", _value, settings._max + _maxBonus );
            return false;
        }
        _settings       = settings;
        _bSettingsGiven = SW_TRUE;
        return true;
    }

    void RegenGauge::reset()
    {
        applySettings( RegenGaugeRules( _settings ) );
    }

    void RegenGauge::applySettings( const RegenGaugeRules& settings )
    {
        _settings   = settings;
        _maxBonus   = 0.0f;
        _regenScale = 1.0f;
        refill();
    }

    bool RegenGauge::canSpend( float32 amount ) const
    {
        if ( _bLocked == SW_TRUE || amount < 0.0f )
            return false;
        if ( _settings._bOverheatMode == SW_TRUE )
            return _value + amount <= getMax();
        return _value >= amount;
    }

    bool RegenGauge::trySpend( float32 amount )
    {
        if ( canSpend( amount ) == false )
            return false;
        (void)reduce( amount ); // `canSpend` 가 넘침 · 모자람을 이미 걸렀다
        return true;
    }

    bool RegenGauge::drain( float32 rate, float32 deltaTime )
    {
        if ( _bLocked == SW_TRUE )
            return false;
        // 바닥에 닿은 채 계속 쓰려 해도 `reduce` 가 회복 지연을 다시 센다(0 에 붙잡혀 있어도 다시 차지 않게).
        (void)reduce( MathUtil::max( 0.0f, rate ) * MathUtil::max( 0.0f, deltaTime ) );
        return canUse();
    }

    float32 RegenGauge::reduce( float32 amount )
    {
        if ( amount <= 0.0f )
            return 0.0f;
        markUsed();
        const float32 before = _value;
        if ( _settings._bOverheatMode == SW_TRUE )
            _value = MathUtil::min( getMax(), _value + amount );
        else
            _value = MathUtil::max( 0.0f, _value - amount );
        lockIfDepleted();
        return MathUtil::abs( _value - before );
    }

    void RegenGauge::lockIfDepleted()
    {
        const bool bOverheated = _settings._bOverheatMode == SW_TRUE && _value >= getMax();
        const bool bEmpty      = _settings._bOverheatMode == SW_FALSE && _value <= 0.0f;
        const bool bExhausted  = bEmpty && _settings._exhaustThreshold > 0.0f;
        const bool bDepleted   = bOverheated || bExhausted;
        if ( _bLocked == SW_TRUE || bDepleted == false )
            return;
        _bLocked = SW_TRUE;
        if ( bOverheated )
            _overheatPenalty.start( _settings._overheatCooldown );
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
        const float32 regenTime = MathUtil::clamp( _timeSinceUse - _settings._regenDelay.toSecondsFloat32(), 0.0f, deltaTime );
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
        _timeSinceUse = _settings._regenDelay.toSecondsFloat32();
        _overheatPenalty.clear();
        _bLocked = SW_FALSE;
    }

    void RegenGauge::setMaxBonus( float32 bonus )
    {
        const float32 oldMax = getMax();
        _maxBonus            = MathUtil::max( -_settings._max + MathUtil::kCoarseEpsilon, bonus );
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
    }

    void RegenGauge::validateRead( ValidationContext& context ) const
    {
        // 설정을 받기 전에는 최대를 모른다 — `replaceSettings` 가 본다
        if ( _bSettingsGiven == SW_FALSE )
            return;
        if ( ( _value <= getMax() ) == false ) // 칸 사이 검사 — 최대는 설정 + 보너스다
            context.addError( "regen gauge value is above its max" );
    }

} // namespace sw
