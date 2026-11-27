#include "pch.h"

#include "Engine/Audio/AudioMixerDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Foundation/Constants.h"

#include "Engine/Audio/DSP/AudioEffect.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool AudioMixerDef::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    bool AudioMixerDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this );
    }

    namespace
    {
        struct AudioMixerDescInternal
        {
            /** @brief 버스의 이펙트를 검사합니다. 알 수 없는 종류 · 겹치는 이름 · 모르는 파라미터를 알립니다. */
            static void validateEffects( const AudioBusDef& bus, ValidationContext& context )
            {
                for ( size_t effectIndex = 0; effectIndex < bus._listEffect.size(); ++effectIndex )
                {
                    const AudioEffectDef&      effect    = bus._listEffect[effectIndex];
                    const AudioEffectTypeInfo* pTypeInfo = AudioEffectRegistry::findType( effect._type );
                    if ( pTypeInfo == nullptr )
                    {
                        context.addError( "AudioMixerDef.BusNamesUnknownEffect", "bus '%#' names unknown effect type '%#'", bus._name.c_str(), effect._type.c_str() );
                        continue;
                    }
                    for ( size_t otherIndex = effectIndex + 1; otherIndex < bus._listEffect.size(); ++otherIndex )
                    {
                        if ( bus._listEffect[otherIndex].getEffectName() == effect.getEffectName() )
                        {
                            context.addError( "AudioMixerDef.BusTwoEffectsNamed", "bus '%#' has two effects named '%#' - give one a _name", bus._name.c_str(), effect.getEffectName().c_str() );
                        }
                    }
                    // 컨볼루션 리버브의 임펄스 응답은 이 종류에만 필수라 PROPERTY( Required ) 로 못 쓴다(모든 이펙트가 같은 서술 형식). 읽는 단계에서 막는다.
                    if ( effect._type == hashed_string( "ConvolutionReverb" ) && effect._impulse.isSet() == false )
                    {
                        context.addError( "AudioMixerDef.EffectBusNeedsImpulse", "effect '%#' on bus '%#' needs an impulse response clip (_impulse)", effect.getEffectName().c_str(), bus._name.c_str() );
                    }
                    for ( const AudioEffectParameterDef& parameter : effect._listParameter )
                    {
                        bool bKnown = false;
                        for ( uint32 parameterIndex = 0; parameterIndex < pTypeInfo->_parameterCount; ++parameterIndex )
                        {
                            bKnown = bKnown || parameter._name == hashed_string( pTypeInfo->_pParameter[parameterIndex]._pName );
                        }
                        if ( bKnown == false )
                        {
                            context.addError( "AudioMixerDef.EffectBusNoParameter", "effect '%#' on bus '%#' has no parameter '%#'", effect._type.c_str(), bus._name.c_str(), parameter._name.c_str() );
                        }
                    }
                }
            }

            /** @brief 버스의 덕킹과 센드를 검사합니다. 모르는 버스 · 자기 자신 · 잘못된 설정을 알립니다. */
            static void validateRouting( const AudioMixerDef& mixer, const AudioBusDef& bus, ValidationContext& context )
            {
                for ( const AudioDuckDef& duck : bus._listDuck )
                {
                    if ( mixer.findBusIndex( duck._sourceBus ).has_value() == false )
                    {
                        context.addError( "AudioMixerDef.BusDuckedUnknownBus", "bus '%#' is ducked by unknown bus '%#'", bus._name.c_str(), duck._sourceBus.c_str() );
                    }
                    else if ( duck._sourceBus == bus._name )
                    {
                        context.addError( "AudioMixerDef.BusDucksItself", "bus '%#' ducks itself", bus._name.c_str() );
                    }
                    const bool bInvalidDuckSettings = 0.0f < duck._depthDb || duck._attackSeconds < 0.0f || duck._releaseSeconds < 0.0f;
                    if ( bInvalidDuckSettings )
                    {
                        context.addError( "AudioMixerDef.BusDuckPositiveDepth", "bus '%#' has a duck with a positive depth or a negative time", bus._name.c_str() );
                    }
                }
                for ( const AudioSendDef& send : bus._listSend )
                {
                    if ( mixer.findBusIndex( send._bus ).has_value() == false )
                    {
                        context.addError( "AudioMixerDef.BusSendsUnknownBus", "bus '%#' sends to unknown bus '%#'", bus._name.c_str(), send._bus.c_str() );
                    }
                    else if ( send._bus == bus._name )
                    {
                        context.addError( "AudioMixerDef.BusSendsItself", "bus '%#' sends to itself", bus._name.c_str() );
                    }
                }
            }

            /** @brief 버스 하나를 검사합니다(이름, 중복, 부모, 이펙트, 덕킹 · 센드). 루트 버스면 @p inoutRootCount 를 올립니다. */
            static void validateBus( const AudioMixerDef& mixer, size_t busIndex, ValidationContext& context, uint32& inoutRootCount )
            {
                const AudioBusDef& bus = mixer._listBus[busIndex];
                if ( bus._name.empty() )
                {
                    context.addError( "AudioMixerDef.BusNoName", "bus %# has no name", busIndex );
                    return;
                }
                for ( size_t otherIndex = busIndex + 1; otherIndex < mixer._listBus.size(); ++otherIndex )
                {
                    if ( mixer._listBus[otherIndex]._name == bus._name )
                    {
                        context.addError( "AudioMixerDef.BusDeclaredTwice", "bus '%#' is declared twice", bus._name.c_str() );
                    }
                }
                if ( bus._parent.empty() )
                {
                    ++inoutRootCount;
                    if ( bus._name != hashed_string( AudioBusNames::kMaster ) )
                    {
                        context.addError( "AudioMixerDef.BusNoParentOnly", "bus '%#' has no parent - only '%#' may be the root", bus._name.c_str(), AudioBusNames::kMaster );
                    }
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
        for ( size_t busIndex = 0; busIndex < _listBus.size(); ++busIndex )
        {
            AudioMixerDescInternal::validateBus( *this, busIndex, context, rootCount );
        }
        const optional<uint32> masterIndex = findBusIndex( hashed_string( AudioBusNames::kMaster ) );
        if ( rootCount != 1 || masterIndex.has_value() == false )
        {
            context.addError( "AudioMixerDef.MixerNeedsExactlyOne", "the mixer needs exactly one root bus named '%#'", AudioBusNames::kMaster );
        }
        // master 는 장치로 나간다 — 출력 레이아웃이 아니면 장치 버퍼와 채널 수가 어긋난다.
        if ( masterIndex.has_value() && _listBus[*masterIndex]._channels != AudioBusChannels::Output )
        {
            context.addError( "AudioMixerDef.BusFeedsDeviceMust", "the '%#' bus feeds the device and must use the output channels (_channels=\"Output\")", AudioBusNames::kMaster );
        }
        validateAttenuations( _listAttenuation, context );
        // 스냅샷은 버스 · 감쇠가 맞을 때만 본다(없는 버스를 가리키는 줄이 겹쳐 나오지 않게).
        if ( context.hasError() == false )
            validateSnapshots( context );
        if ( _maxVoiceCount == 0 || _maxRealVoiceCount == 0 )
        {
            context.addError( "AudioMixerDef.VoiceLimitsMustLeast", "voice limits must be at least 1" );
        }
        if ( context.hasError() == false )
        {
            vector<uint32> listOrder;
            if ( makeProcessingOrder( listOrder ) == false )
            {
                context.addError( "AudioMixerDef.BusParentsSendsForm", "bus parents and sends form a cycle" );
            }
        }
    }

    const AudioAttenuationDef* AudioMixerDef::findAttenuation( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioAttenuationDef::_name>( _listAttenuation, name );
    }

    void AudioMixerDef::validateAttenuations( const vector<AudioAttenuationDef>& listAttenuation, ValidationContext& context )
    {
        for ( size_t attenuationIndex = 0; attenuationIndex < listAttenuation.size(); ++attenuationIndex )
        {
            const AudioAttenuationDef& attenuation = listAttenuation[attenuationIndex];
            if ( attenuation._name.empty() )
            {
                context.addError( "AudioMixerDef.AttenuationNoName", "attenuation %# has no name", attenuationIndex );
            }
            for ( size_t otherIndex = attenuationIndex + 1; otherIndex < listAttenuation.size(); ++otherIndex )
            {
                if ( listAttenuation[otherIndex]._name == attenuation._name )
                {
                    context.addError( "AudioMixerDef.AttenuationDeclaredTwice", "attenuation '%#' is declared twice", attenuation._name.c_str() );
                }
            }
            if ( attenuation._maxDistance < attenuation._minDistance )
            {
                context.addError( "AudioMixerDef.AttenuationMaxDistanceBelow", "attenuation '%#' has a max distance below its min distance", attenuation._name.c_str() );
            }
            const bool bCustomSorted  = AudioMixerDef::isCurveSorted( attenuation._listCustomPoint );
            const bool bLowPassSorted = AudioMixerDef::isCurveSorted( attenuation._listLowPassPoint );
            if ( bCustomSorted == false || bLowPassSorted == false )
            {
                context.addError( "AudioMixerDef.AttenuationCurvePointsOut", "attenuation '%#' has curve points out of order", attenuation._name.c_str() );
            }
            if ( attenuation._curve == AudioAttenuationCurve::Custom && attenuation._listCustomPoint.empty() )
            {
                context.addError( "AudioMixerDef.AttenuationUsesCustomCurve", "attenuation '%#' uses the Custom curve with no points", attenuation._name.c_str() );
            }
        }
    }

    const AudioSnapshotDef* AudioMixerDef::findSnapshot( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioSnapshotDef::_name>( _listSnapshot, name );
    }

    const AudioEffectDef* AudioMixerDef::findEffect( uint32 busIndex, const hashed_string& effectName ) const
    {
        for ( const AudioEffectDef& effect : _listBus[busIndex]._listEffect )
        {
            if ( effect.getEffectName() == effectName )
                return &effect;
        }
        return nullptr;
    }

    void AudioMixerDef::validateSnapshots( ValidationContext& context ) const
    {
        for ( size_t snapshotIndex = 0; snapshotIndex < _listSnapshot.size(); ++snapshotIndex )
        {
            const AudioSnapshotDef& snapshot = _listSnapshot[snapshotIndex];
            const utf8*             pName    = snapshot._name.c_str();
            if ( snapshot._name.empty() )
            {
                context.addError( "AudioMixerDef.SnapshotNoName", "snapshot %# has no name", snapshotIndex );
            }
            for ( size_t otherIndex = snapshotIndex + 1; otherIndex < _listSnapshot.size(); ++otherIndex )
            {
                if ( _listSnapshot[otherIndex]._name == snapshot._name )
                {
                    context.addError( "AudioMixerDef.SnapshotDeclaredTwice", "snapshot '%#' is declared twice", pName );
                }
            }
            for ( const AudioSnapshotBusDef& busVolume : snapshot._listBusVolume )
            {
                if ( findBusIndex( busVolume._bus ).has_value() == false )
                {
                    context.addError( "AudioMixerDef.SnapshotNamesUnknownBus", "snapshot '%#' names unknown bus '%#'", pName, busVolume._bus.c_str() );
                }
            }
            for ( const AudioSnapshotSendDef& send : snapshot._listSend )
            {
                const optional<uint32> busIndex = findBusIndex( send._bus );
                bool                   bFound   = false;
                if ( busIndex.has_value() )
                {
                    for ( const AudioSendDef& existing : _listBus[*busIndex]._listSend )
                    {
                        bFound = bFound || existing._bus == send._target;
                    }
                }
                if ( bFound == false )
                {
                    context.addError( "AudioMixerDef.SnapshotChangesSendGraph", "snapshot '%#' changes send '%#' -> '%#' that the graph does not have", pName, send._bus.c_str(), send._target.c_str() );
                }
            }
            for ( const AudioSnapshotEffectDef& effect : snapshot._listEffectParameter )
            {
                const optional<uint32> busIndex = findBusIndex( effect._bus );
                const AudioEffectDef*  pEffect  = busIndex.has_value() ? findEffect( *busIndex, effect._effect ) : nullptr;
                bool                   bKnown   = false;
                if ( pEffect != nullptr )
                {
                    const AudioEffectTypeInfo* pTypeInfo = AudioEffectRegistry::findType( pEffect->_type );
                    for ( uint32 parameterIndex = 0; pTypeInfo != nullptr && parameterIndex < pTypeInfo->_parameterCount; ++parameterIndex )
                    {
                        bKnown = bKnown || effect._parameter == hashed_string( pTypeInfo->_pParameter[parameterIndex]._pName );
                    }
                }
                if ( bKnown == false )
                {
                    context.addError( "AudioMixerDef.SnapshotChangesGraphDoes", "snapshot '%#' changes '%#.%#.%#' that the graph does not have", pName, effect._bus.c_str(), effect._effect.c_str(), effect._parameter.c_str() );
                }
            }
        }
    }

    bool AudioMixerDef::isCurveSorted( const vector<AudioCurvePoint>& listPoint )
    {
        for ( size_t pointIndex = 1; pointIndex < listPoint.size(); ++pointIndex )
        {
            if ( listPoint[pointIndex]._x < listPoint[pointIndex - 1]._x )
                return false;
        }
        return true;
    }

    optional<uint32> AudioMixerDef::findBusIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&AudioBusDef::_name, uint32>( _listBus, name );
    }

    bool AudioMixerDef::makeProcessingOrder( vector<uint32>& outListBusIndex ) const
    {
        // 받는 버스(부모, 센드 대상)는 보내는 버스가 모두 처리된 뒤에 처리한다. 작은 번호부터 꺼내 순서를 데이터 순서에 묶는다(같은 파일이면 같은 합산 순서).
        DependencyGraph graph{ static_cast<uint32>( _listBus.size() ) };
        for ( size_t busIndex = 0; busIndex < _listBus.size(); ++busIndex )
        {
            const AudioBusDef&     bus         = _listBus[busIndex];
            const optional<uint32> parentIndex = findBusIndex( bus._parent );
            if ( parentIndex.has_value() )
                graph.addDependency( *parentIndex, static_cast<uint32>( busIndex ) );
            for ( const AudioSendDef& send : bus._listSend )
            {
                const optional<uint32> targetIndex = findBusIndex( send._bus );
                if ( targetIndex.has_value() )
                    graph.addDependency( *targetIndex, static_cast<uint32>( busIndex ) );
            }
        }
        DependencyOrder order = graph.sortInDataOrder();
        outListBusIndex       = std::move( order._listOrder );
        return order.isSorted();
    }

    AudioMixerDef AudioMixerDef::makeDefault()
    {
        AudioMixerDef desc;
        AudioBusDef   master;
        master._name = hashed_string( AudioBusNames::kMaster );
        desc._listBus.push_back( master );
        const utf8* arrChildName[] = { AudioBusNames::kMusic, AudioBusNames::kSFX, AudioBusNames::kVoice, AudioBusNames::kAmbient, AudioBusNames::kUI };
        for ( const utf8* pName : arrChildName )
        {
            AudioBusDef child;
            child._name              = hashed_string( pName );
            child._parent            = master._name;
            child._bPlaysInGamePause = child._name == hashed_string( AudioBusNames::kMusic ) || child._name == hashed_string( AudioBusNames::kUI );
            desc._listBus.push_back( child );
        }
        return desc;
    }
} // namespace sw

namespace sw
{

    /** @brief 오디오 믹서 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( AudioMixerDef, AudioMixerDef::kAssetType.withPathRule( AssetPathRule{ {}, {}, ".audiomixer.xml" } ).withLoader( AssetTypeLoader::of<AudioMixerDef>() ) );
} // namespace sw
