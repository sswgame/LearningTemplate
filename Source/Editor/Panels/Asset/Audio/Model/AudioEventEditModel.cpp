#include "pch.h"

#include "Editor/Panels/Asset/Audio/Model/AudioEventEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAudioEventEditField{};
        template <>
        constexpr PrivateField<&AudioEngine::_libraryGeneration> kAudioEventEditField<struct LibraryGeneration>{};

        struct AudioEventEditModelInternal
        {
            /** @brief 되돌리기 스냅샷 글입니다. 프리셋 이벤트도 펼친 값 그대로 적는다 — 저장 글(`saveToString`)은 부모 이벤트가 지워진 동안 빈 글이다. */
            static string makeSnapshotText( const AudioEventLibrary& library )
            {
                return XMLSerializer::serialize( &library, *AudioEventLibrary::StaticType(), SerializeWriteParams().withoutDefaults() );
            }

            static string formatDistanceRange( float64 minDistance, float64 maxDistance )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "%.2f .. %.2f m", minDistance, maxDistance );
                return text.toString();
            }

            static string formatFade( Duration fadeInSeconds, Duration fadeOutSeconds )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "in %.2f s / out %.2f s", fadeInSeconds.toSeconds(), fadeOutSeconds.toSeconds() );
                return text.toString();
            }

            static string formatRange( float32 low, float32 high, const utf8* pUnit )
            {
                fixed_string<constant::buffer::kMax128> text;
                if ( low == high )
                    formatstring( text, "%.2f %#", low, pUnit );
                else
                    formatstring( text, "%.2f .. %.2f %#", low, high, pUnit );
                return text.toString();
            }

            static float32 computeUsage( uint32 count, uint32 limit )
            {
                return limit == 0 ? 0.0f : MathUtil::clamp( static_cast<float32>( count ) / static_cast<float32>( limit ), 0.0f, 1.0f );
            }
        };
    } // namespace

    AudioEventEditModel::AudioEventEditModel()
        : _library{}
        , _libraryName{}
        , _eventName{}
        , _readJob{}
    {
    }

    bool AudioEventEditModel::prepareRead( string_view path, EditorDocumentPreparedRead& outPrepared )
    {
        if ( path.empty() )
            return true;
        const PreparedRead* const pRead = _readJob.prepare<&AudioEventEditModel::readInBackground>( "Editor.AudioEvent.Read", ReadRequest{ string{ path }, EditorPaths::resolveWritePath( path ) } );
        if ( pRead == nullptr )
            return false;
        outPrepared._baseline = pRead->_baseline;
        if ( pRead->_bRead )
            outPrepared._text = pRead->_text;
        return true;
    }

    optional<AudioEventEditModel::PreparedRead> AudioEventEditModel::readInBackground( const ReadRequest& request, const StopToken& /*stopToken*/ )
    {
        PreparedRead read{};
        read._path = request._path;
        if ( request._diskPath.has_value() )
            read._baseline.emplace( *request._diskPath ); // 읽기 앞에 잰다(`AssetReadBaseline`)
        read._bRead = read._library.loadFromAsset( AssetID{ request._path } );
        if ( read._bRead )
            read._text = AudioEventEditModelInternal::makeSnapshotText( read._library );
        return read;
    }

    void AudioEventEditModel::markPropertyEdited() const
    {
        getEditRecorder().notifyEdited( "Edit Audio Event" );
    }

    string AudioEventEditModel::captureText() const
    {
        return isEditingAny() ? AudioEventEditModelInternal::makeSnapshotText( _library ) : string{};
    }

    bool AudioEventEditModel::applyText( string_view text )
    {
        // 저장 검사는 돌리지 않는다 — 클립 경로가 아직 빈 이벤트처럼 편집 중 상태도 되돌아와야 한다.
        AudioEventLibrary restored;
        if ( isEditingAny() == false || ReflectedXMLFile::restoreAssetFromSnapshotText( text, _libraryName.view(), restored ) == false )
            return false;
        _library = std::move( restored );
        if ( _library.findEvent( _eventName ) == nullptr )
            _eventName = _library._listEvent.empty() ? hashed_string{} : _library._listEvent.front()._name;
        return true;
    }

    expected<ReadResult, string> AudioEventEditModel::readDocument( string_view path, AudioEventLibrary& outStaged, string& /*outStatus*/ ) const
    {
        // 엔진의 사본이 아니라 파일을 다시 읽는다 — 엔진 설명자는 오디오 스레드가 참조한다. 워커가 읽어 둔 것이 있으면(`prepareRead`) 그것이 그 파일이다.
        optional<PreparedRead> prepared = _readJob.take( path );
        if ( prepared.has_value() )
        {
            outStaged = std::move( prepared->_library );
            return prepared->_bRead ? ReadResult::Read : ReadResult::Invalid;
        }
        return outStaged.loadFromAsset( AssetID{ path } ) ? ReadResult::Read : ReadResult::Invalid;
    }

    void AudioEventEditModel::applyDocument( string_view path, AudioEventLibrary&& staged, ReadResult /*result*/ ) noexcept
    {
        const hashed_string libraryName{ path };
        if ( isEditing( libraryName ) == false )
            _eventName = hashed_string{};
        _library     = std::move( staged );
        _libraryName = libraryName;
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
        { return _library.saveToAsset( writable ); } ) == AssetWriteResult::Written;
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
            _library._listEvent.push_back( std::move( copy ) );
            _eventName = newName;
        }
        getEditRecorder().notifyEdited( "Duplicate Audio Event" );
    }

    bool AudioEventEditModel::removeEvent()
    {
        return getEditRecorder().edit( "Delete Audio Event", [this]
        {
            vector<AudioEventDef>& listEvent = _library._listEvent;
            if ( VectorUtil::removeSingleBy<&AudioEventDef::_name>( listEvent, _eventName ) == 0 )
                return false;
            _eventName = listEvent.empty() ? hashed_string{} : listEvent.front()._name;
            return true;
        } );
    }

    void AudioEventEditModel::filterEventNames( const vector<hashed_string>& listName, string_view filter, vector<hashed_string>& outListName )
    {
        outListName.clear();
        const EditorListFilter listFilter{ filter };
        for ( const hashed_string& name : listName )
        {
            if ( listFilter.matches( name.view() ) )
                outListName.push_back( name );
        }
        VectorUtil::sort( outListName, HashedStringLexicalLess{} );
    }

    void AudioEventEditModel::makeEventFieldRows( const AudioEventDef& eventDesc, const AudioAttenuationDef& attenuation, vector<FieldRow>& outListRow )
    {
        using Internal = AudioEventEditModelInternal;
        outListRow.clear();
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldBus" ), string{ eventDesc._bus.c_str() } } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVolume" ), Internal::formatRange( eventDesc._volumeDbMin, eventDesc._volumeDbMax, "dB" ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPitch" ), Internal::formatRange( eventDesc._pitchMin, eventDesc._pitchMax, "st" ) } );
        if ( eventDesc._attenuation.empty() )
        {
            outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), string{ "2D" } } );
        }
        else
        {
            string radius = Internal::formatDistanceRange( static_cast<float64>( attenuation._minDistance ), static_cast<float64>( attenuation._maxDistance ) );
            radius += " (";
            radius += eventDesc._attenuation.c_str();
            radius += ")";
            outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), radius } );
        }
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldContainer" ), string{ EnumNameCache::getEnumName( eventDesc._container ) } } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldClipCount" ), to_string( static_cast<uint32>( eventDesc._listClip.size() ) ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldMaxInstances" ),
                                        eventDesc._maxInstances == 0 ? string{ "-" } : to_string( eventDesc._maxInstances ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldSteal" ), string{ EnumNameCache::getEnumName( eventDesc._steal ) } } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPriority" ), to_string( eventDesc._priority ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVirtual" ), string{ EnumNameCache::getEnumName( eventDesc._virtual ) } } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldCooldown" ), Internal::formatRange( eventDesc._cooldown.toSecondsFloat32(), eventDesc._cooldown.toSecondsFloat32(), "s" ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldFade" ),
                                        Internal::formatFade( eventDesc._fadeIn, eventDesc._fadeOut ) } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldLoop" ), string{ EnumNameCache::getEnumName( eventDesc._loopMode ) } } );
        outListRow.push_back( FieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldParameterCount" ), to_string( static_cast<uint32>( eventDesc._listParameterMap.size() ) ) } );
    }

    void AudioEventEditModel::makeInstanceRows( const vector<AudioInstanceStatus>& listStatus, const hashed_string& eventFilter, vector<AudioInstanceStatus>& outListRow )
    {
        outListRow.clear();
        for ( const AudioInstanceStatus& status : listStatus )
        {
            if ( eventFilter.empty() || status._event == eventFilter )
                outListRow.push_back( status );
        }
        VectorUtil::sort( outListRow, []( const AudioInstanceStatus& lhs, const AudioInstanceStatus& rhs )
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

    AudioEventEditModel::VoiceProfile AudioEventEditModel::makeVoiceProfile( const AudioEngineStats& stats )
    {
        using Internal = AudioEventEditModelInternal;
        VoiceProfile profile;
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
        formatstring( text, "%.2f s", seconds );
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

    bool AudioEventEditModel::collectEventNamesIfChanged( const void*& inoutEngineKey, uint32& inoutGeneration, vector<hashed_string>& outListName )
    {
        AudioEngine& engine     = getAudioSubsystem().getEngine();
        const uint32 generation = kAudioEventEditField<LibraryGeneration>.read( engine ).load( std::memory_order_acquire );
        const bool   bChanged   = inoutEngineKey != &engine || inoutGeneration != generation;
        if ( bChanged == false )
            return false;
        inoutEngineKey  = &engine;
        inoutGeneration = generation;
        engine.collectEventNames( outListName );
        return true;
    }

    void AudioEventEditModel::collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus )
    {
        getAudioSubsystem().getEngine().getInstanceStatuses( outListStatus );
    }

    bool AudioEventEditModel::tryGetEventDesc( const hashed_string& eventName, AudioEventDef& outEventDesc, hashed_string& outLibrary, AudioAttenuationDef& outAttenuation )
    {
        AudioSubsystem* const pAudio = findAudioSubsystem();
        if ( pAudio == nullptr || pAudio->isInitialized() == false )
            return false;
        return pAudio->getEngine().tryGetEventDesc( eventName, outEventDesc, outLibrary, &outAttenuation );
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
