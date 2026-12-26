#include "pch.h"

#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void HapticEffectDef::validate( ValidationContext& context ) const
    {
        if ( _listKey.empty() )
        {
            context.addError( "HapticEffect.NoKeys", "haptic effect has no keys" );
            return;
        }
        if ( _listKey.front()._time != 0.0f )
        {
            context.addError( "HapticEffect.FirstKeyNotZero", "the first haptic key must be at time 0 (it is at %#)", _listKey.front()._time );
            return;
        }
        for ( size_t index = 0; index < _listKey.size(); ++index )
        {
            const HapticKeyDef& key        = _listKey[index];
            const bool          bInRange   = 0.0f <= key._low && key._low <= 1.0f && 0.0f <= key._high && key._high <= 1.0f;
            const bool          bTimeOrder = index == 0 || key._time > _listKey[index - 1]._time;
            if ( bInRange == false || bTimeOrder == false )
            {
                context.addError( "HapticEffect.BadKey", "haptic key #%# needs strengths in [0, 1] and a time after the previous key", static_cast<uint32>( index ) );
                return;
            }
        }
        if ( _loopMode != LoopMode::Once && getDuration() <= Duration::zero() )
        {
            context.addError( "HapticEffect.LoopWithoutLength", "a looping haptic effect needs two keys or more (its length is 0)" );
            return;
        }
    }

    Duration HapticEffectDef::getDuration() const
    {
        return _listKey.empty() ? Duration::zero() : Duration::fromSeconds( _listKey.back()._time );
    }

    float2 HapticEffectDef::evaluate( float32 time ) const
    {
        if ( _listKey.empty() )
            return float2{ 0.0f, 0.0f };
        const float32 duration  = getDuration().toSecondsFloat32(); // 키 시각이 float 초다
        float32       localTime = time;
        if ( _loopMode == LoopMode::Loop && duration > 0.0f )
        {
            localTime = MathUtil::fmod( time, duration );
        }
        else if ( _loopMode == LoopMode::PingPong && duration > 0.0f )
        {
            // 두 길이를 한 바퀴로 감고 뒤 절반은 끝에서 거꾸로 읽는다.
            const float32 cycleTime = MathUtil::fmod( time, 2.0f * duration );
            localTime               = cycleTime > duration ? 2.0f * duration - cycleTime : cycleTime;
        }
        const HapticKeyDef& last = _listKey.back();
        if ( localTime >= last._time )
            return float2{ last._low, last._high };
        for ( size_t index = 1; index < _listKey.size(); ++index )
        {
            const HapticKeyDef& next = _listKey[index];
            if ( localTime >= next._time )
                continue;
            const HapticKeyDef& previousKey = _listKey[index - 1];
            const float32       alpha       = ( localTime - previousKey._time ) / ( next._time - previousKey._time ); // 검사가 시각이 늘어남을 보장한다(0 으로 나누지 않음)
            return float2{ MathUtil::lerp( previousKey._low, next._low, alpha ), MathUtil::lerp( previousKey._high, next._high, alpha ) };
        }
        return float2{ _listKey.front()._low, _listKey.front()._high };
    }

    shared_ptr<const HapticEffectDef> HapticEffectDef::createConstant( float32 lowFrequency, float32 highFrequency, Duration length )
    {
        shared_ptr<HapticEffectDef> pEffect = make_shared<HapticEffectDef>();
        pEffect->_listKey.push_back( HapticKeyDef{ 0.0f, lowFrequency, highFrequency } );
        pEffect->_listKey.push_back( HapticKeyDef{ length.toSecondsFloat32(), lowFrequency, highFrequency } );
        return pEffect;
    }

    // 게임이 `AssetRef<HapticEffectDef>` 로 들고 공유 캐시가 나눠 준다(언리얼 `UForceFeedbackEffect` 에셋 참조 자리).
    SW_SHARED_ASSET_CACHE( HapticEffect, HapticEffectDef, HapticEffectDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<HapticEffectDef>() ) );
} // namespace sw
