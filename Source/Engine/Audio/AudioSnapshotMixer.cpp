#include "pch.h"

#include "Engine/Audio/AudioSnapshotMixer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/AudioMixer.h"
#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/DSP/AudioEffect.h"

namespace sw
{
    namespace
    {
        struct AudioSnapshotMixerInternal
        {
            /** @brief 데이터에 적힌(없으면 종류 기본) 이펙트 파라미터 값입니다. */
            static float32 findBaseEffectValue( const AudioEffectDef& effect, const AudioEffectTypeInfo& typeInfo, uint32 parameterIndex )
            {
                const hashed_string parameterName( typeInfo._pParameter[parameterIndex]._pName );
                for ( const AudioEffectParameterDef& parameter : effect._listParameter )
                {
                    if ( parameter._name == parameterName )
                        return parameter._value;
                }
                return typeInfo._pParameter[parameterIndex]._defaultValue;
            }

            /** @brief 그래프 데이터 안에서 @p pDesc 가 몇 번째 스냅샷인가입니다. */
            static uint32 findDefIndex( const AudioMixer& mixer, const AudioSnapshotDef* pDesc ) { return static_cast<uint32>( pDesc - mixer.getDesc()._listSnapshot.data() ); }

            /** @brief 데이터에 적힌 센드 레벨입니다. 없으면 바닥 값입니다. */
            static float32 findBaseSendLevel( const AudioMixerDef& desc, uint32 busIndex, const hashed_string& target )
            {
                for ( const AudioSendDef& send : desc._listBus[busIndex]._listSend )
                {
                    if ( send._bus == target )
                        return send._levelDb;
                }
                return AudioMath::kSilenceDb;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void AudioSnapshotMixer::startSnapshot( const AudioMixer& mixer, const hashed_string& name )
    {
        SnapshotState* pSnapshot = getOrCreateSnapshot( mixer, name );
        if ( pSnapshot == nullptr )
            return;
        pSnapshot->_target  = 1.0f;
        pSnapshot->_bDriven = false;
        _bDirty             = true;
        // 가장 나중에 켠 것이 마지막에 적용된다.
        SnapshotState moved = std::move( *pSnapshot );
        VectorUtil::removeAt( _listSnapshot, static_cast<size_t>( pSnapshot - _listSnapshot.data() ) );
        _listSnapshot.push_back( std::move( moved ) );
    }

    void AudioSnapshotMixer::stopSnapshot( const hashed_string& name )
    {
        for ( SnapshotState& snapshot : _listSnapshot )
        {
            if ( snapshot._name == name )
            {
                snapshot._target  = 0.0f;
                snapshot._bDriven = false;
                _bDirty           = true;
            }
        }
    }

    void AudioSnapshotMixer::setSnapshotIntensity( const AudioMixer& mixer, const hashed_string& name, float32 intensity )
    {
        SnapshotState* pSnapshot = getOrCreateSnapshot( mixer, name );
        if ( pSnapshot == nullptr )
            return;
        const float32 clamped = MathUtil::clamp( intensity, 0.0f, 1.0f ); // 세기는 데이터 값 사이를 섞는 비율이다 - 1 을 넘으면 데이터에 없는 값으로 나간다
        // 존이 같은 값을 프레임마다 넣는다 — 값이 그대로면 다시 구하지 않는다.
        if ( pSnapshot->_intensity != clamped || pSnapshot->_bDriven == false )
            _bDirty = true;
        pSnapshot->_intensity = clamped;
        pSnapshot->_target    = clamped;
        pSnapshot->_bDriven   = true;
    }

    float32 AudioSnapshotMixer::getSnapshotIntensity( const hashed_string& name ) const
    {
        const SnapshotState* const pSnapshot = VectorUtil::findBy<&SnapshotState::_name>( _listSnapshot, name );
        return pSnapshot != nullptr ? pSnapshot->_intensity : 0.0f;
    }

    void AudioSnapshotMixer::setBusUserVolume( AudioMixer& mixer, const hashed_string& bus, float32 volume )
    {
        BusUserState& state = getOrCreateBusUserState( bus );
        state._volume       = MathUtil::clamp( volume, 0.0f, 1.0f );
        applyBusUserState( mixer, state );
    }

    void AudioSnapshotMixer::setBusMuted( AudioMixer& mixer, const hashed_string& bus, bool bMuted )
    {
        BusUserState& state = getOrCreateBusUserState( bus );
        state._bMuted       = bMuted;
        applyBusUserState( mixer, state );
    }

    void AudioSnapshotMixer::setBusSolo( AudioMixer& mixer, const hashed_string& bus, bool bSolo )
    {
        BusUserState& state = getOrCreateBusUserState( bus );
        state._bSolo        = bSolo;
        applyBusUserState( mixer, state );
    }

    void AudioSnapshotMixer::resetBusUserState( AudioMixer& mixer )
    {
        for ( const BusUserState& state : _listBusUserState )
        {
            BusUserState fresh;
            fresh._bus = state._bus;
            applyBusUserState( mixer, fresh );
        }
        _listBusUserState.clear();
    }

    void AudioSnapshotMixer::applyMixer( AudioMixer& mixer )
    {
        _bDirty = true; // 새 그래프는 데이터 기본값에서 시작한다 — 켜 둔 스냅샷을 다시 입힌다
        for ( const BusUserState& state : _listBusUserState )
        {
            applyBusUserState( mixer, state );
        }
        for ( size_t snapshotIndex = 0; snapshotIndex < _listSnapshot.size(); )
        {
            SnapshotState& snapshot = _listSnapshot[snapshotIndex];
            snapshot._pDesc         = mixer.getDesc().findSnapshot( snapshot._name );
            if ( snapshot._pDesc == nullptr )
            {
                VectorUtil::removeAt( _listSnapshot, static_cast<size_t>( snapshotIndex ) );
                continue;
            }
            snapshot._defIndex = AudioSnapshotMixerInternal::findDefIndex( mixer, snapshot._pDesc );
            ++snapshotIndex;
        }
        resolveSlots( mixer );
    }

    void AudioSnapshotMixer::resolveSlots( const AudioMixer& mixer )
    {
        // 데이터의 모든 스냅샷이 가리키는 버스 볼륨 · 센드 · 이펙트 파라미터를 그래프 번호 · 포인터로 한 번 풀어 둔다.
        _bDirty                   = true;
        _bSlotsResolved           = true;
        const AudioMixerDef& desc = mixer.getDesc();
        _listSendSlot.clear();
        _listEffectSlot.clear();
        _listBusVolumeIndex.clear();
        _listBusVolumeStart.clear();
        for ( const AudioSnapshotDef& anySnapshot : desc._listSnapshot )
        {
            _listBusVolumeStart.push_back( static_cast<uint32>( _listBusVolumeIndex.size() ) );
            for ( const AudioSnapshotBusDef& busVolume : anySnapshot._listBusVolume )
            {
                _listBusVolumeIndex.push_back( mixer.findBusIndex( busVolume._bus ) ); // 그래프 validate 가 모르는 버스를 거르므로 비는 일은 없다
            }
            for ( const AudioSnapshotSendDef& sendItem : anySnapshot._listSend )
            {
                const optional<uint32> busIndex    = mixer.findBusIndex( sendItem._bus );
                const optional<uint32> targetIndex = mixer.findBusIndex( sendItem._target );
                if ( busIndex.has_value() == false || targetIndex.has_value() == false )
                    continue;
                SendSlot slot;
                slot._bus         = sendItem._bus;
                slot._target      = sendItem._target;
                slot._busIndex    = *busIndex;
                slot._targetIndex = *targetIndex;
                slot._baseDb      = AudioSnapshotMixerInternal::findBaseSendLevel( desc, *busIndex, sendItem._target );
                _listSendSlot.push_back( slot );
            }
            for ( const AudioSnapshotEffectDef& effectItem : anySnapshot._listEffectParameter )
            {
                const optional<uint32> busIndex = mixer.findBusIndex( effectItem._bus );
                if ( busIndex.has_value() == false )
                    continue;
                AudioEffect*          pEffect     = mixer.findEffect( *busIndex, effectItem._effect );
                const AudioEffectDef* pEffectDesc = desc.findEffect( *busIndex, effectItem._effect );
                if ( pEffect == nullptr || pEffectDesc == nullptr )
                    continue;
                const optional<uint32> parameterIndex = pEffect->findParameterIndex( effectItem._parameter ); // 그래프 validate 가 모르는 값 이름을 거른다
                if ( parameterIndex.has_value() == false )
                    continue;
                const AudioEffectTypeInfo& typeInfo = pEffect->getTypeInfo();
                EffectSlot                 slot;
                slot._bus            = effectItem._bus;
                slot._effect         = effectItem._effect;
                slot._parameter      = effectItem._parameter;
                slot._pEffect        = pEffect;
                slot._parameterIndex = *parameterIndex;
                slot._baseValue      = AudioSnapshotMixerInternal::findBaseEffectValue( *pEffectDesc, typeInfo, *parameterIndex );
                slot._bLogarithmic   = typeInfo._pParameter[*parameterIndex]._bLogarithmic;
                _listEffectSlot.push_back( slot );
            }
        }
    }

    void AudioSnapshotMixer::update( AudioMixer& mixer )
    {
        if ( _bSlotsResolved == false )
            resolveSlots( mixer );
        // 세기를 옮기고 다 빠진 것을 지운다.
        for ( size_t snapshotIndex = 0; snapshotIndex < _listSnapshot.size(); )
        {
            SnapshotState& snapshot = _listSnapshot[snapshotIndex];
            if ( snapshot._bDriven == false && snapshot._intensity != snapshot._target )
            {
                _bDirty               = true;
                const bool    bRising = snapshot._target > snapshot._intensity;
                const float32 seconds = ( bRising ? snapshot._pDesc->_fadeIn : snapshot._pDesc->_fadeOut ).toSecondsFloat32();
                const float32 move    = seconds <= 0.0f ? 1.0f : AudioBlockView::kBlockSeconds / seconds;
                snapshot._intensity   = bRising ? MathUtil::min( snapshot._target, snapshot._intensity + move )
                                                : MathUtil::max( snapshot._target, snapshot._intensity - move );
            }
            const bool bSnapshotFinished = snapshot._intensity <= 0.0f && snapshot._target <= 0.0f && snapshot._bDriven == false;
            if ( bSnapshotFinished )
            {
                VectorUtil::removeAt( _listSnapshot, static_cast<size_t>( snapshotIndex ) );
                _bDirty = true;
                continue;
            }
            ++snapshotIndex;
        }
        if ( _bDirty == false )
            return;
        _bDirty = false;

        // 버스 오프셋: 세기 × dB 를 더한다.
        for ( uint32 busIndex = 0; busIndex < mixer.getBusCount(); ++busIndex )
        {
            mixer.setBusVolumeOffsetDb( busIndex, 0.0f );
        }
        for ( const SnapshotState& snapshot : _listSnapshot )
        {
            const uint32 volumeStart = _listBusVolumeStart[snapshot._defIndex];
            for ( size_t volumeIndex = 0; volumeIndex < snapshot._pDesc->_listBusVolume.size(); ++volumeIndex )
            {
                const optional<uint32>& busIndex = _listBusVolumeIndex[volumeStart + volumeIndex];
                if ( busIndex.has_value() )
                    mixer.setBusVolumeOffsetDb( *busIndex, mixer.getBusVolumeOffsetDb( *busIndex ) + snapshot._pDesc->_listBusVolume[volumeIndex]._volumeDb * snapshot._intensity );
            }
        }

        // 센드와 이펙트 파라미터: 어느 스냅샷이든 가리키는 슬롯은 데이터 값에서 시작해 켠 순서대로 세기만큼 보간한다(모두 빠지면 데이터 값으로 돌아온다).
        for ( const SendSlot& slot : _listSendSlot )
        {
            float32 levelDb = slot._baseDb;
            for ( const SnapshotState& snapshot : _listSnapshot )
            {
                for ( const AudioSnapshotSendDef& activeSend : snapshot._pDesc->_listSend )
                {
                    if ( activeSend._bus == slot._bus && activeSend._target == slot._target )
                        levelDb += ( activeSend._levelDb - levelDb ) * snapshot._intensity;
                }
            }
            (void)mixer.setSendLevelDb( slot._busIndex, slot._targetIndex, levelDb );
        }
        for ( const EffectSlot& slot : _listEffectSlot )
        {
            float32 value = slot._baseValue;
            for ( const SnapshotState& snapshot : _listSnapshot )
            {
                for ( const AudioSnapshotEffectDef& activeEffect : snapshot._pDesc->_listEffectParameter )
                {
                    const bool bSame = activeEffect._bus == slot._bus && activeEffect._effect == slot._effect && activeEffect._parameter == slot._parameter;
                    if ( bSame == false )
                        continue;
                    value = slot._bLogarithmic ? AudioMath::lerpFrequency( value, activeEffect._value, snapshot._intensity ) : value + ( activeEffect._value - value ) * snapshot._intensity;
                }
            }
            slot._pEffect->setParameter( slot._parameterIndex, value );
        }
    }

    AudioSnapshotMixer::SnapshotState* AudioSnapshotMixer::getOrCreateSnapshot( const AudioMixer& mixer, const hashed_string& name )
    {
        SnapshotState* pFound = VectorUtil::findBy<&SnapshotState::_name>( _listSnapshot, name );
        if ( pFound != nullptr )
            return pFound;
        const AudioSnapshotDef* pDesc = mixer.getDesc().findSnapshot( name );
        if ( pDesc == nullptr )
        {
            SW_LOG_ERROR_ID( "AudioSnapshotMixer.UnknownAudioSnapshot", "Unknown audio snapshot '%#'", name.c_str() );
            return nullptr;
        }
        SnapshotState snapshot;
        snapshot._name     = name;
        snapshot._pDesc    = pDesc;
        snapshot._defIndex = AudioSnapshotMixerInternal::findDefIndex( mixer, pDesc );
        _listSnapshot.push_back( std::move( snapshot ) );
        return &_listSnapshot.back();
    }

    AudioSnapshotMixer::BusUserState& AudioSnapshotMixer::getOrCreateBusUserState( const hashed_string& bus )
    {
        BusUserState* pFound = VectorUtil::findBy<&BusUserState::_bus>( _listBusUserState, bus );
        if ( pFound != nullptr )
            return *pFound;
        BusUserState state;
        state._bus = bus;
        _listBusUserState.push_back( state );
        return _listBusUserState.back();
    }

    void AudioSnapshotMixer::applyBusUserState( AudioMixer& mixer, const BusUserState& state )
    {
        // 사용자 상태는 그래프를 바꾸기 전 버스에 남은 것일 수 있다 — 지금 그래프에 없는 버스는 적용하지 않고 기억만 한다.
        const optional<uint32> busIndex = mixer.findBusIndex( state._bus );
        if ( busIndex.has_value() == false )
            return;
        const uint32 index = *busIndex;
        mixer.setBusUserVolume( index, state._volume );
        mixer.setBusMuted( index, state._bMuted || mixer.getDesc()._listBus[index]._bMuted );
        mixer.setBusSolo( index, state._bSolo || mixer.getDesc()._listBus[index]._bSolo );
    }
} // namespace sw
