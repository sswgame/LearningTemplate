#include "pch.h"

#include "Editor/Panels/Asset/Audio/Model/AudioEventEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    namespace
    {
        struct AudioEventEditModelInternal
        {
            static string formatDistanceRange( float64 minDistance, float64 maxDistance )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "%# .. %# m", Fmt( minDistance, Format().precision( 2 ) ), Fmt( maxDistance, Format().precision( 2 ) ) );
                return text.toString();
            }

            static string formatFade( Duration fadeInSeconds, Duration fadeOutSeconds )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "in %# s / out %# s", Fmt( fadeInSeconds.toSeconds(), Format().precision( 2 ) ), Fmt( fadeOutSeconds.toSeconds(), Format().precision( 2 ) ) );
                return text.toString();
            }

            static string formatRange( float32 low, float32 high, const utf8* pUnit )
            {
                fixed_string<constant::buffer::kMax128> text;
                if ( low == high )
                    formatTruncated( text, "%# %#", Fmt( low, Format().precision( 2 ) ), pUnit );
                else
                    formatTruncated( text, "%# .. %# %#", Fmt( low, Format().precision( 2 ) ), Fmt( high, Format().precision( 2 ) ), pUnit );
                return text.toString();
            }

            static float32 computeUsage( uint32 count, uint32 limit )
            {
                return limit == 0 ? 0.0f : MathUtil::clamp( static_cast<float32>( count ) / static_cast<float32>( limit ), 0.0f, 1.0f );
            }

            /**
             * @brief 검사(`validate`)를 통과한 라이브러리를 에셋 경로의 파일에 씁니다. 에디터의 오디오 이벤트 창이 고친 데이터를 저장하는 길입니다.
             * @details 검사를 통과하지 못하면 쓰지 않는다 — 읽을 수 없는 파일을 남기지 않는다. 저장한 파일은 에셋 핫 리로드가 엔진에 다시 올린다.
             *          지금 파일이 `_base` 를 적었으면 부모와 다른 칸만 쓴다 — 변형을 모든 칸을 적은 파일로 끊지 않는다. 부모를 읽지 못하면 쓰지 않는다.
             *          이벤트 프리셋(`_parentEvent`)도 부모 이벤트와의 차이로 쓴다(`saveToString`).
             * @return 검사 실패나 쓰기 실패면 오류를 남기고 false 입니다.
             */
            static bool saveToAsset( const AudioEventLibrary& self, const AbsolutePath& absPath )
            {
                if ( ValidationContext::validateAndReport( self, absPath.str() ) == false )
                {
                    SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryNot2", "%#: audio event library not saved - it does not pass validation", absPath.str() );
                    return false;
                }
                // 변형은 변형으로 저장한다 — 부모와 다른 칸만 쓴다(`ReflectedXMLFile::saveDescAsChild` 와 같은 규칙).
                string existingText;
                string saveText = self.saveToString();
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
                        return AssetComposer::saveDelta( absPath, saveText, parent.saveToString(), DataInheritanceSchema::makeFromType( *AudioEventLibrary::StaticType() ), baseID );
                    }
                }
                // 프리셋 차이는 프리셋과 같은 칸을 뺐다 — 빈 칸까지 모두 쓴 펼친 글이 짝이다.
                const string completeText = XMLSerializer::serialize( &self, *AudioEventLibrary::StaticType(), {}, SerializeContext::deriveFromDefault( SerializePurpose::Authoring ).setWriteEmptyValues( true ) );
                if ( AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( saveText, completeText ) ) == false )
                {
                    SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryCould2", "%#: audio event library could not be written to '%#'", absPath.str(), absPath.str() );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    AudioEventEditModel::AudioEventEditModel( const DocumentEditRecorder& recorder )
        : _pRecorder{ &recorder }
        , _library{}
        , _libraryName{}
        , _eventName{}
    {
    }

    const DocumentEditRecorder& AudioEventEditModel::getEditRecorder() const
    {
        return *_pRecorder;
    }

    void AudioEventEditModel::markPropertyEdited() const
    {
        getEditRecorder().notifyEdited( "Edit Audio Event" );
    }

    string AudioEventEditModel::captureText() const
    {
        return isEditingAny() ? _library.saveToString() : string{};
    }

    bool AudioEventEditModel::applyText( string_view text )
    {
        // 따로 읽어 성공했을 때만 바꾼다 — 읽기는 실패하면 라이브러리를 비운다.
        AudioEventLibrary restored;
        if ( isEditingAny() == false || restored.loadFromDetachedText( text, _libraryName.view() ) == false )
            return false;
        _library = std::move( restored );
        if ( _library.findEvent( _eventName ) == nullptr )
            _eventName = _library._events.empty() ? hashed_string{} : _library._events.front()._name;
        return true;
    }

    bool AudioEventEditModel::begin( const hashed_string& libraryName, const hashed_string& eventName )
    {
        // 엔진의 사본이 아니라 파일을 다시 읽는다 — 엔진 설명자는 오디오 스레드가 참조한다.
        // 따로 읽어 성공했을 때만 바꾼다 — 읽기는 실패하면 라이브러리를 비우고, 고치던 사본은 문서 패널이 앞 문서로 든다.
        AudioEventLibrary loaded;
        if ( loaded.loadFromAsset( AssetID{ libraryName.view() } ) == false )
            return false;
        _library     = std::move( loaded );
        _libraryName = libraryName;
        _eventName   = eventName;
        return true;
    }

    void AudioEventEditModel::end()
    {
        _library     = AudioEventLibrary{};
        _libraryName = hashed_string{};
        _eventName   = hashed_string{};
    }

    bool AudioEventEditModel::saveDocument( AssetWriter& writer )
    {
        // 검사를 통과하지 못하면 쓰지 않고 오류를 남긴다(고친 사본은 그대로 남아 계속 고칠 수 있다).
        // 고치지 않았어도 쓴다 — 언제 저장할지는 문서 패널이 정한다(Ctrl+S 는 dirty 일 때만, 저장 왕복 시나리오는 고치지 않고 저장해 정규 꼴을 만든다).
        const optional<DiskPath> libraryFile = EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _libraryName.view() );
        return libraryFile.has_value() && writer.save( *libraryFile, [this]( const AbsolutePath& writable )
        { return AudioEventEditModelInternal::saveToAsset( _library, writable ); } ) == AssetWriteResult::Written;
    }

    void AudioEventEditModel::duplicateEvent()
    {
        const AudioEventDef* pSource = _library.findEvent( _eventName );
        if ( pSource == nullptr )
        {
            _eventName = hashed_string{};
        }
        else
        {
            // 겹치지 않는 이름을 찾는다 — 이름이 겹치면 라이브러리 검사가 저장을 막는다.
            // 새 이벤트는 원본의 클립 · 곡선 · 설정을 그대로 가져 검사를 바로 통과한다 — 클립 없는 빈 이벤트를 만들면 저장이 막힌다(FMOD 의 Duplicate Event).
            // 이름을 고정 버퍼에서 자르면 긴 이름은 번호가 "..." 에 가려 후보가 늘 같아져 찾기가 끝나지 않는다. 힙 글로 붙인다.
            string baseName{ _eventName.view() };
            baseName += "_Copy";
            const hashed_string newName = EditorNaming::makeUniqueInterned( baseName, "", [this]( const hashed_string& candidate )
            { return _library.findEvent( candidate ) != nullptr; } );
            AudioEventDef       copy    = *pSource; // 넣기 전에 복사한다 — 넣으면 목록이 다시 잡혀 pSource 가 무효가 될 수 있다
            copy._name                  = newName;
            _library._events.push_back( std::move( copy ) );
            _eventName = newName;
        }
        getEditRecorder().notifyEdited( "Duplicate Audio Event" );
    }

    bool AudioEventEditModel::removeEvent()
    {
        return getEditRecorder().edit( "Delete Audio Event", [this]
        {
            vector<AudioEventDef>& events = _library._events;
            if ( VectorUtil::removeSingleBy<&AudioEventDef::_name>( events, _eventName ) == 0 )
                return false;
            _eventName = events.empty() ? hashed_string{} : events.front()._name;
            return true;
        } );
    }

    void AudioEventEditModel::filterEventNames( const vector<hashed_string>& names, string_view filter, vector<hashed_string>& outNames )
    {
        outNames.clear();
        const EditorListFilter filters{ filter };
        for ( const hashed_string& name : names )
        {
            if ( filters.matches( name.view() ) )
                outNames.push_back( name );
        }
        VectorUtil::sort( outNames, HashedStringLexicalLess{} );
    }

    void AudioEventEditModel::makeEventFieldRows( const AudioEventDef& eventDesc, const AudioAttenuationDef& attenuation, vector<AudioEventFieldRow>& outRows )
    {
        using Internal = AudioEventEditModelInternal;
        outRows.clear();
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldBus" ), string{ eventDesc._bus.c_str() } } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVolume" ), Internal::formatRange( eventDesc._volumeDbMin, eventDesc._volumeDbMax, "dB" ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPitch" ), Internal::formatRange( eventDesc._pitchMin, eventDesc._pitchMax, "st" ) } );
        if ( eventDesc._attenuation.empty() )
        {
            outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), string{ "2D" } } );
        }
        else
        {
            string radius = Internal::formatDistanceRange( static_cast<float64>( attenuation._minDistance ), static_cast<float64>( attenuation._maxDistance ) );
            radius += " (";
            radius += eventDesc._attenuation.c_str();
            radius += ")";
            outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), radius } );
        }
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldContainer" ), string{ getEnumName( eventDesc._container ) } } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldClipCount" ), to_string( static_cast<uint32>( eventDesc._clips.size() ) ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldMaxInstances" ),
                                               eventDesc._maxInstances == 0 ? string{ "-" } : to_string( eventDesc._maxInstances ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldSteal" ), string{ getEnumName( eventDesc._steal ) } } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPriority" ), to_string( eventDesc._priority ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVirtual" ), string{ getEnumName( eventDesc._virtual ) } } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldCooldown" ), Internal::formatRange( eventDesc._cooldown.toSecondsFloat32(), eventDesc._cooldown.toSecondsFloat32(), "s" ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldFade" ),
                                               Internal::formatFade( eventDesc._fadeIn, eventDesc._fadeOut ) } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldLoop" ), string{ getEnumName( eventDesc._loopMode ) } } );
        outRows.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldParameterCount" ), to_string( static_cast<uint32>( eventDesc._parameterMaps.size() ) ) } );
    }

    void AudioEventEditModel::makeInstanceRows( const vector<AudioInstanceStatus>& statuses, const hashed_string& eventFilter, vector<AudioInstanceStatus>& outRows )
    {
        outRows.clear();
        for ( const AudioInstanceStatus& status : statuses )
        {
            if ( eventFilter.empty() || status._event == eventFilter )
                outRows.push_back( status );
        }
        VectorUtil::sort( outRows, []( const AudioInstanceStatus& lhs, const AudioInstanceStatus& rhs )
        {
            const bool bLhsOpen = lhs._remainingSeconds < 0.0f;
            const bool bRhsOpen = rhs._remainingSeconds < 0.0f;
            if ( bLhsOpen != bRhsOpen )
                return bRhsOpen; // 끝을 아는 것이 먼저다
            if ( bLhsOpen == false && lhs._remainingSeconds != rhs._remainingSeconds )
                return lhs._remainingSeconds < rhs._remainingSeconds;
            return lhs._playingID < rhs._playingID;
        } );
    }

    AudioVoiceProfile AudioEventEditModel::makeVoiceProfile( const AudioEngineStats& stats )
    {
        using Internal = AudioEventEditModelInternal;
        AudioVoiceProfile profile;
        profile._realVoiceCount     = stats._realVoiceCount;
        profile._virtualVoiceCount  = stats._virtualVoiceCount;
        profile._voiceCount         = stats._voiceCount;
        profile._peakRealVoiceCount = stats._peakRealVoiceCount;
        profile._maxRealVoiceCount  = stats._maxRealVoiceCount;
        profile._maxVoiceCount      = stats._maxVoiceCount;
        profile._instanceCount      = stats._instanceCount;
        profile._playedEventCount   = stats._playedEventCount;
        profile._droppedEventCount  = stats._droppedEventCount;
        profile._realUsage          = Internal::computeUsage( stats._realVoiceCount, stats._maxRealVoiceCount );
        profile._voiceUsage         = Internal::computeUsage( stats._voiceCount, stats._maxVoiceCount );
        profile._bRealLimitReached  = stats._maxRealVoiceCount != 0 && stats._realVoiceCount >= stats._maxRealVoiceCount;
        profile._bVoiceLimitReached = stats._maxVoiceCount != 0 && stats._voiceCount >= stats._maxVoiceCount;
        return profile;
    }

    string AudioEventEditModel::formatRemainingSeconds( float32 seconds )
    {
        if ( seconds < 0.0f )
            return string{ SW_LOCKEY( "EditorAudioEvents", "RemainingLoop" ) };
        fixed_string<constant::buffer::kMax32> text;
        formatstring( text, "%# s", Fmt( seconds, Format().precision( 2 ) ) );
        return text.toString();
    }

    AudioSubsystem* AudioEventEditModel::findAudioSubsystem()
    {
        return editor::EditorSubsystem::findSubsystem<AudioSubsystem>();
    }

    AudioSubsystem& AudioEventEditModel::getAudioSubsystem()
    {
        return editor::EditorSubsystem::getSubsystem<AudioSubsystem>();
    }

    bool AudioEventEditModel::tryGetStats( AudioEngineStats& outStats )
    {
        AudioSubsystem* const pAudio = findAudioSubsystem();
        if ( pAudio == nullptr || pAudio->isInitialized() == false )
            return false;
        outStats = pAudio->getEngine().getStats();
        return true;
    }

    bool AudioEventEditModel::collectEventNamesIfChanged( const void*& inoutEngineKey, uint32& inoutGeneration, vector<hashed_string>& outNames )
    {
        AudioEngine& engine   = getAudioSubsystem().getEngine();
        const bool   bChanged = inoutEngineKey != &engine || inoutGeneration != engine.getEventLibraryGeneration();
        if ( bChanged == false )
            return false;
        inoutEngineKey  = &engine;
        inoutGeneration = engine.getEventLibraryGeneration();
        engine.collectEventNames( outNames );
        return true;
    }

    void AudioEventEditModel::collectInstanceStatuses( vector<AudioInstanceStatus>& outStatuses )
    {
        getAudioSubsystem().getEngine().getInstanceStatuses( outStatuses );
    }

    bool AudioEventEditModel::tryGetEventDesc( const hashed_string& eventName, AudioEventDef& outEventDesc, hashed_string& outLibrary, AudioAttenuationDef& outAttenuation )
    {
        return getAudioSubsystem().getEngine().tryGetEventDesc( eventName, outEventDesc, outLibrary, &outAttenuation );
    }

    void AudioEventEditModel::postEvent( const hashed_string& eventName )
    {
        (void)getAudioSubsystem().getEngine().postEvent( eventName ); // 재생 id 는 쓰지 않는다 — 끝나면 저절로 멈춘다
    }

    bool AudioEventEditModel::openDataFile( string_view path )
    {
        return EditorAssetCommands::openPath( path );
    }
} // namespace sw::editor
