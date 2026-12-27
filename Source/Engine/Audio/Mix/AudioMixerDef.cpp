#include "pch.h"

#include "Engine/Audio/Mix/AudioMixerDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/DependencyGraph.h"

#include "Engine/Audio/DSP/AudioEffect.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AudioMixerDefInternal
        {
            /** @brief 버스의 이펙트를 검사합니다. 알 수 없는 종류 · 겹치는 이름 · 모르는 파라미터를 알립니다. */
            static void validateEffects( const AudioBusDef& bus, ValidationContext& context )
            {
                for ( size_t effectIndex = 0; effectIndex < bus._effectList.size(); ++effectIndex )
                {
                    const AudioEffectDef&      effect    = bus._effectList[effectIndex];
                    const AudioEffectTypeInfo* pTypeInfo = AudioEffectRegistry::findType( effect._type );
                    if ( pTypeInfo == nullptr )
                    {
                        context.addError( "AudioMixerDef.BusNamesUnknownEffect", "bus '%#' names unknown effect type '%#'", bus._name.c_str(), effect._type.c_str() );
                        continue;
                    }
                    if ( VectorUtil::hasLaterDuplicateBy<&AudioEffectDef::getEffectName>( bus._effectList, effectIndex ) )
                        context.addError( "AudioMixerDef.BusTwoEffectsNamed", "bus '%#' has two effects named '%#' - give one a _name", bus._name.c_str(), effect.getEffectName().c_str() );
                    // 컨볼루션 리버브의 임펄스 응답은 이 종류에만 필수라 PROPERTY( Required ) 로 못 쓴다(모든 이펙트가 같은 서술 형식). 읽는 단계에서 막는다.
                    if ( effect._type == hashed_string( "ConvolutionReverb" ) && effect._impulse.isSet() == false )
                        context.addError( "AudioMixerDef.EffectBusNeedsImpulse", "effect '%#' on bus '%#' needs an impulse response clip (_impulse)", effect.getEffectName().c_str(), bus._name.c_str() );
                    for ( const AudioEffectParameterDef& parameter : effect._parameterList )
                    {
                        if ( AudioEffectParameterInfo::findIndex( pTypeInfo->_pParameter, pTypeInfo->_parameterCount, parameter._name ).has_value() == false )
                            context.addError( "AudioMixerDef.EffectBusNoParameter", "effect '%#' on bus '%#' has no parameter '%#'", effect._type.c_str(), bus._name.c_str(), parameter._name.c_str() );
                    }
                }
            }

            /** @brief 버스의 덕킹과 센드를 검사합니다. 모르는 버스 · 자기 자신 · 잘못된 설정을 알립니다. */
            static void validateRouting( const AudioMixerDef& mixer, const AudioBusDef& bus, ValidationContext& context )
            {
                for ( const AudioDuckDef& duck : bus._ducks )
                {
                    if ( mixer.findBusIndex( duck._sourceBus ).has_value() == false )
                        context.addError( "AudioMixerDef.BusDuckedUnknownBus", "bus '%#' is ducked by unknown bus '%#'", bus._name.c_str(), duck._sourceBus.c_str() );
                    else if ( duck._sourceBus == bus._name )
                        context.addError( "AudioMixerDef.BusDucksItself", "bus '%#' ducks itself", bus._name.c_str() );
                    const bool bInvalidDuckSettings = 0.0f < duck._depthDb || duck._attack < Duration::zero() || duck._release < Duration::zero();
                    if ( bInvalidDuckSettings )
                        context.addError( "AudioMixerDef.BusDuckPositiveDepth", "bus '%#' has a duck with a positive depth or a negative time", bus._name.c_str() );
                }
                for ( const AudioSendDef& send : bus._sends )
                {
                    if ( mixer.findBusIndex( send._bus ).has_value() == false )
                        context.addError( "AudioMixerDef.BusSendsUnknownBus", "bus '%#' sends to unknown bus '%#'", bus._name.c_str(), send._bus.c_str() );
                    else if ( send._bus == bus._name )
                        context.addError( "AudioMixerDef.BusSendsItself", "bus '%#' sends to itself", bus._name.c_str() );
                }
            }

            /** @brief 버스 하나를 검사합니다(이름, 중복, 부모, 이펙트, 덕킹 · 센드). 루트 버스면 @p inoutRootCount 를 올립니다. */
            static void validateBus( const AudioMixerDef& mixer, size_t busIndex, ValidationContext& context, uint32& inoutRootCount )
            {
                const AudioBusDef& bus = mixer._buses[busIndex];
                if ( bus._name.empty() )
                {
                    context.addError( "AudioMixerDef.BusNoName", "bus %# has no name", busIndex );
                    return;
                }
                if ( VectorUtil::hasLaterDuplicateBy<&AudioBusDef::_name>( mixer._buses, busIndex ) )
                    context.addError( "AudioMixerDef.BusDeclaredTwice", "bus '%#' is declared twice", bus._name.c_str() );
                if ( bus._parent.empty() )
                {
                    ++inoutRootCount;
                    if ( bus._name != hashed_string( AudioMixerDef::kBusMaster ) )
                        context.addError( "AudioMixerDef.BusNoParentOnly", "bus '%#' has no parent - only '%#' may be the root", bus._name.c_str(), AudioMixerDef::kBusMaster );
                }
                else if ( mixer.findBusIndex( bus._parent ).has_value() == false )
                {
                    context.addError( "AudioMixerDef.BusNamesUnknownParent", "bus '%#' names unknown parent '%#'", bus._name.c_str(), bus._parent.c_str() );
                }
                validateEffects( bus, context );
                validateRouting( mixer, bus, context );
            }
        };
    } // namespace

    void AudioMixerDef::validate( ValidationContext& context ) const
    {
        uint32 rootCount = 0;
        for ( size_t busIndex = 0; busIndex < _buses.size(); ++busIndex )
        {
            AudioMixerDefInternal::validateBus( *this, busIndex, context, rootCount );
        }
        const optional<uint32> masterIndex = findBusIndex( hashed_string( AudioMixerDef::kBusMaster ) );
        if ( rootCount != 1 || masterIndex.has_value() == false )
            context.addError( "AudioMixerDef.MixerNeedsExactlyOne", "the mixer needs exactly one root bus named '%#'", AudioMixerDef::kBusMaster );
        // master 는 장치로 나간다 — 출력 레이아웃이 아니면 장치 버퍼와 채널 수가 어긋난다.
        if ( masterIndex.has_value() && _buses[*masterIndex]._channels != AudioBusChannels::Output )
            context.addError( "AudioMixerDef.BusFeedsDeviceMust", "the '%#' bus feeds the device and must use the output channels (_channels=\"Output\")", AudioMixerDef::kBusMaster );
        validateAttenuations( _attenuations, context );
        // 스냅샷은 버스 · 감쇠가 맞을 때만 본다(없는 버스를 가리키는 줄이 겹쳐 나오지 않게).
        if ( context.hasError() == false )
            validateSnapshots( context );
        if ( _maxVoiceCount == 0 || _maxRealVoiceCount == 0 )
            context.addError( "AudioMixerDef.VoiceLimitsMustLeast", "voice limits must be at least 1" );
        if ( context.hasError() == false )
        {
            vector<uint32> orders;
            if ( makeProcessingOrder( orders ) == false )
                context.addError( "AudioMixerDef.BusParentsSendsForm", "bus parents and sends form a cycle" );
        }
    }

    const AudioAttenuationDef* AudioMixerDef::findAttenuation( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioAttenuationDef::_name>( _attenuations, name );
    }

    void AudioMixerDef::validateAttenuations( const vector<AudioAttenuationDef>& attenuations, ValidationContext& context )
    {
        for ( size_t attenuationIndex = 0; attenuationIndex < attenuations.size(); ++attenuationIndex )
        {
            const AudioAttenuationDef& attenuation = attenuations[attenuationIndex];
            if ( attenuation._name.empty() )
                context.addError( "AudioMixerDef.AttenuationNoName", "attenuation %# has no name", attenuationIndex );
            if ( VectorUtil::hasLaterDuplicateBy<&AudioAttenuationDef::_name>( attenuations, attenuationIndex ) )
                context.addError( "AudioMixerDef.AttenuationDeclaredTwice", "attenuation '%#' is declared twice", attenuation._name.c_str() );
            if ( attenuation._maxDistance < attenuation._minDistance )
                context.addError( "AudioMixerDef.AttenuationMaxDistanceBelow", "attenuation '%#' has a max distance below its min distance", attenuation._name.c_str() );
            if ( attenuation._customCurve.isSorted() == false || attenuation._lowPassCurve.isSorted() == false )
                context.addError( "AudioMixerDef.AttenuationCurvePointsOut", "attenuation '%#' has curve points out of order", attenuation._name.c_str() );
            if ( attenuation._curve == AudioAttenuationCurve::Custom && attenuation._customCurve._keys.empty() )
                context.addError( "AudioMixerDef.AttenuationUsesCustomCurve", "attenuation '%#' uses the Custom curve with no points", attenuation._name.c_str() );
        }
    }

    const AudioSnapshotDef* AudioMixerDef::findSnapshot( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioSnapshotDef::_name>( _snapshots, name );
    }

    const AudioEffectDef* AudioMixerDef::findEffect( uint32 busIndex, const hashed_string& effectName ) const
    {
        return VectorUtil::findBy<&AudioEffectDef::getEffectName>( _buses[busIndex]._effectList, effectName );
    }

    void AudioMixerDef::validateSnapshots( ValidationContext& context ) const
    {
        for ( size_t snapshotIndex = 0; snapshotIndex < _snapshots.size(); ++snapshotIndex )
        {
            const AudioSnapshotDef& snapshot = _snapshots[snapshotIndex];
            const utf8*             pName    = snapshot._name.c_str();
            if ( snapshot._name.empty() )
                context.addError( "AudioMixerDef.SnapshotNoName", "snapshot %# has no name", snapshotIndex );
            if ( VectorUtil::hasLaterDuplicateBy<&AudioSnapshotDef::_name>( _snapshots, snapshotIndex ) )
                context.addError( "AudioMixerDef.SnapshotDeclaredTwice", "snapshot '%#' is declared twice", pName );
            for ( const AudioSnapshotBusDef& busVolume : snapshot._busVolumes )
            {
                if ( findBusIndex( busVolume._bus ).has_value() == false )
                    context.addError( "AudioMixerDef.SnapshotNamesUnknownBus", "snapshot '%#' names unknown bus '%#'", pName, busVolume._bus.c_str() );
            }
            for ( const AudioSnapshotSendDef& send : snapshot._sends )
            {
                const optional<uint32> busIndex = findBusIndex( send._bus );
                const bool             bFound   = busIndex.has_value() && VectorUtil::containsBy<&AudioSendDef::_bus>( _buses[*busIndex]._sends, send._target );
                if ( bFound == false )
                    context.addError( "AudioMixerDef.SnapshotChangesSendGraph", "snapshot '%#' changes send '%#' -> '%#' that the graph does not have", pName, send._bus.c_str(), send._target.c_str() );
            }
            for ( const AudioSnapshotEffectDef& effect : snapshot._effectParameters )
            {
                const optional<uint32>     busIndex       = findBusIndex( effect._bus );
                const AudioEffectDef*      pEffect        = busIndex.has_value() ? findEffect( *busIndex, effect._effect ) : nullptr;
                const AudioEffectTypeInfo* pTypeInfo      = pEffect != nullptr ? AudioEffectRegistry::findType( pEffect->_type ) : nullptr;
                const optional<uint32>     parameterIndex = pTypeInfo != nullptr ? AudioEffectParameterInfo::findIndex( pTypeInfo->_pParameter, pTypeInfo->_parameterCount, effect._parameter ) : optional<uint32>{};
                if ( parameterIndex.has_value() == false )
                    context.addError( "AudioMixerDef.SnapshotChangesGraphDoes", "snapshot '%#' changes '%#.%#.%#' that the graph does not have", pName, effect._bus.c_str(), effect._effect.c_str(), effect._parameter.c_str() );
                else if ( pTypeInfo->_pParameter[*parameterIndex]._bGraphOnly )
                    context.addError( "AudioMixerDef.SnapshotChangesGraphOnly", "스냅샷 '%#' 가 그래프 데이터만 정하는 '%#.%#.%#' 를 바꾼다(버퍼를 다시 잡는 값)", pName, effect._bus.c_str(), effect._effect.c_str(), effect._parameter.c_str() );
            }
        }
    }

    optional<uint32> AudioMixerDef::findBusIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&AudioBusDef::_name, uint32>( _buses, name );
    }

    bool AudioMixerDef::makeProcessingOrder( vector<uint32>& outBusIndices ) const
    {
        // 받는 버스(부모, 센드 대상)는 보내는 버스가 모두 처리된 뒤에 처리한다. 작은 번호부터 꺼내 순서를 데이터 순서에 묶는다(같은 파일이면 같은 합산 순서).
        DependencyGraph graph{ static_cast<uint32>( _buses.size() ) };
        for ( size_t busIndex = 0; busIndex < _buses.size(); ++busIndex )
        {
            const AudioBusDef&     bus         = _buses[busIndex];
            const optional<uint32> parentIndex = findBusIndex( bus._parent );
            if ( parentIndex.has_value() )
                graph.addDependency( *parentIndex, static_cast<uint32>( busIndex ) );
            for ( const AudioSendDef& send : bus._sends )
            {
                const optional<uint32> targetIndex = findBusIndex( send._bus );
                if ( targetIndex.has_value() )
                    graph.addDependency( *targetIndex, static_cast<uint32>( busIndex ) );
            }
        }
        DependencyOrder order = graph.sortInDataOrder();
        outBusIndices         = std::move( order._orders );
        return order.isSorted();
    }

    /** @brief 오디오 믹서 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( AudioMixerDef, AudioMixerDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AudioMixerDef>() ) );
} // namespace sw
