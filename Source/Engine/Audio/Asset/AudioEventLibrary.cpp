#include "pch.h"

#include "Engine/Audio/Asset/AudioEventLibrary.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Serialization/AudioEventPresetText.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetFieldWrite.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AudioEventLibraryInternal
        {
            /** @brief 라이브러리 글입니다. 프리셋 이벤트는 부모 이벤트와의 차이이고, @p fieldWrite 가 `WriteAll` 면 나머지는 모든 칸을 쓴다(부모 파일과 견주는 글). 차이를 만들지 못하면 빈 글입니다. */
            static string makeText( const AudioEventLibrary& library, const AssetFieldWrite fieldWrite )
            {
                const TypeInfo& type     = *AudioEventLibrary::StaticType();
                const bool      bOmit    = fieldWrite == AssetFieldWrite::OmitDefaults;
                string          fileText = XMLSerializer::serialize( &library, type, bOmit ? SerializeWriteParams().withoutDefaults() : SerializeWriteParams() );
                const bool      bPreset  = ContainerUtil::containsIf( library._listEvent, []( const AudioEventDef& event )
                { return event._parentEvent.empty() == false; } );
                if ( bPreset == false )
                    return fileText;
                string presetText;
                if ( AudioEventPresetText::writeDeltas( bOmit ? XMLSerializer::serialize( &library, type ) : fileText, fileText, presetText ) == false )
                    return {}; // 부모 이벤트가 없는 라이브러리다 — 무엇이 없는지는 위가 알렸다
                return presetText;
            }
        };
    } // namespace

    bool AudioEventLibrary::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this, ReflectedXMLReadParams{ nullptr, &AudioEventPresetText::flatten } );
    }

    bool AudioEventLibrary::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this, ReflectedXMLReadParams{ nullptr, &AudioEventPresetText::flatten } );
    }

    void AudioEventLibrary::validate( ValidationContext& context ) const
    {
        AudioMixerDef::validateAttenuations( _listAttenuation, context );
        for ( size_t parameterIndex = 0; parameterIndex < _listParameter.size(); ++parameterIndex )
        {
            const AudioParameterDef& parameter = _listParameter[parameterIndex];
            if ( parameter._name.empty() )
                context.addError( "AudioEventLibrary.ParameterNoName", "parameter %# has no name", parameterIndex );
            if ( VectorUtil::hasLaterDuplicateBy<&AudioParameterDef::_name>( _listParameter, parameterIndex ) )
                context.addError( "AudioEventLibrary.ParameterDeclaredTwice", "parameter '%#' is declared twice", parameter._name.c_str() );
            const bool bRangeOrdered = parameter._minValue <= parameter._defaultValue && parameter._defaultValue <= parameter._maxValue;
            if ( bRangeOrdered == false )
                context.addError( "AudioEventLibrary.ParameterNeedsMinDefault", "parameter '%#' needs min <= default <= max", parameter._name.c_str() );
        }

        for ( size_t eventIndex = 0; eventIndex < _listEvent.size(); ++eventIndex )
        {
            const AudioEventDef& event = _listEvent[eventIndex];
            if ( event._name.empty() )
            {
                context.addError( "AudioEventLibrary.EventNoName", "event %# has no name", eventIndex );
                continue;
            }
            const utf8* pName = event._name.c_str();
            if ( VectorUtil::hasLaterDuplicateBy<&AudioEventDef::_name>( _listEvent, eventIndex ) )
                context.addError( "AudioEventLibrary.EventDeclaredTwice", "event '%#' is declared twice", pName );
            if ( event._parentEvent.empty() == false )
            {
                // 프리셋 사슬은 라이브러리 안에서 끝나야 한다 — 저장이 부모 이벤트와의 차이로 쓰고 읽기가 같은 사슬로 펼친다.
                const AudioEventDef* pParent    = findEvent( event._parentEvent );
                size_t               chainCount = 0;
                while ( pParent != nullptr && pParent != &event )
                {
                    if ( pParent->_parentEvent.empty() || chainCount > _listEvent.size() )
                        break;
                    pParent = findEvent( pParent->_parentEvent );
                    ++chainCount;
                }
                const bool bParentValid = pParent != nullptr && pParent != &event;
                if ( bParentValid == false || chainCount > _listEvent.size() )
                    context.addError( "AudioEventLibrary.EventPresetParentInvalid", "event '%#' has preset parent '%#' that is missing or loops back", pName, event._parentEvent.c_str() );
            }
            if ( event._listClip.empty() )
                context.addError( "AudioEventLibrary.EventNoClips", "event '%#' has no clips", pName );
            bool bHasSubtitle = false;
            bool bHasWeight   = false;
            for ( const AudioClipEntry& clip : event._listClip )
            {
                if ( clip._path.empty() )
                    context.addError( "AudioEventLibrary.EventClipNoPath", "event '%#' has a clip with no path", pName );
                if ( ( MathUtil::isFinite( clip._weight ) && clip._weight >= 0.0f ) == false )
                    context.addError( "AudioEventLibrary.EventClipWeight", "이벤트 '%#' 에 가중치가 음수이거나 유한하지 않은 클립이 있다", pName );
                bHasWeight   = bHasWeight || clip._weight > 0.0f;
                bHasSubtitle = bHasSubtitle || clip._subtitleKey.empty() == false;
            }
            const bool bNoCandidate = bHasWeight == false && event._listClip.empty() == false;
            if ( event._container == AudioContainerType::Random && bNoCandidate )
                context.addError( "AudioEventLibrary.EventNoWeight", "무작위 이벤트 '%#' 에 가중치가 0 보다 큰 클립이 없다", pName );
            if ( event._subtitleSpeakerKey.empty() == false && bHasSubtitle == false )
                context.addError( "AudioEventLibrary.EventNamesSubtitleSpeaker", "event '%#' names a subtitle speaker but no clip has a subtitle key", pName );
            if ( event._loopMode == LoopMode::PingPong )
                context.addError( "AudioEventLibrary.EventLoopModePingPong", "event '%#' uses PingPong, which audio cannot play", pName );
            if ( event._volumeDbMax < event._volumeDbMin || event._pitchMax < event._pitchMin )
                context.addError( "AudioEventLibrary.EventVolumePitchRange", "event '%#' has a volume or pitch range with max below min", pName );
            for ( const AudioParameterMapping& mapping : event._listParameterMap )
            {
                if ( findParameter( mapping._parameter ) == nullptr )
                    context.addError( "AudioEventLibrary.EventMapsUnknownParameter", "event '%#' maps unknown parameter '%#'", pName, mapping._parameter.c_str() );
                if ( mapping._curve._listKey.empty() || mapping._curve.isSorted() == false )
                    context.addError( "AudioEventLibrary.EventParameterCurveEmpty", "event '%#' parameter curve '%#' is empty or out of order", pName, mapping._parameter.c_str() );
            }
        }
    }

    const AudioEventDef* AudioEventLibrary::findEvent( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioEventDef::_name>( _listEvent, name );
    }

    AudioEventDef* AudioEventLibrary::findEvent( const hashed_string& name )
    {
        return VectorUtil::findBy<&AudioEventDef::_name>( _listEvent, name );
    }

    string AudioEventLibrary::saveToString() const
    {
        return AudioEventLibraryInternal::makeText( *this, AssetFieldWrite::OmitDefaults );
    }

    bool AudioEventLibrary::saveToAsset( const AbsolutePath& absPath ) const
    {
        if ( ValidationContext::validateAndReport( *this, absPath.str() ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryNot2", "%#: audio event library not saved - it does not pass validation", absPath.str() );
            return false;
        }
        // 변형은 변형으로 저장한다 — 부모와 다른 칸만 쓴다(`ReflectedXMLFile::saveDescAsChild` 와 같은 규칙).
        string       existingText;
        const string saveText = saveToString();
        if ( saveText.empty() )
            return false; // 프리셋 차이를 쓰지 못했다(`saveToString` 가 알렸다)
        const ReadResult existingRead = FileUtil::readOptionalTextFile( absPath, existingText );
        if ( existingRead == ReadResult::Invalid )
            return false; // 못 읽은 파일을 덮으면 변형의 `_base` 를 잃는다. 이유는 읽기가 남겼다
        if ( existingRead == ReadResult::Read )
        {
            const string baseID = DataInheritance::findBasePath( existingText );
            if ( baseID.empty() == false )
            {
                AudioEventLibrary parent;
                if ( parent.loadFromAsset( AssetID{ baseID } ) == false )
                {
                    DataInheritance::reportBaseNotFound( baseID, absPath.str() );
                    return false;
                }
                return AssetComposer::saveDelta( absPath, AudioEventLibraryInternal::makeText( *this, AssetFieldWrite::WriteAll ), AudioEventLibraryInternal::makeText( parent, AssetFieldWrite::WriteAll ),
                                                 DataInheritanceSchema::makeFromType( *StaticType() ), baseID );
            }
        }
        // 기본값 · 프리셋 부모와 같은 칸을 뺐다 — 모든 칸을 쓴 펼친 글이 짝이다.
        if ( AssetComposer::saveText( absPath, AssetComposer::SaveText::makeWithComplete( saveText, XMLSerializer::serialize( this, *StaticType() ) ) ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryCould2", "%#: audio event library could not be written to '%#'", absPath.str(), absPath.str() );
            return false;
        }
        return true;
    }

    const AudioParameterDef* AudioEventLibrary::findParameter( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioParameterDef::_name>( _listParameter, name );
    }

    const AudioAttenuationDef* AudioEventLibrary::findAttenuation( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioAttenuationDef::_name>( _listAttenuation, name );
    }

    /** @brief 오디오 이벤트 라이브러리 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( AudioEventLibrary, AudioEventLibrary::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AudioEventLibrary>() ) );
} // namespace sw
