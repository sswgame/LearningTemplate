#include "pch.h"

#include "Editor/Panels/AudioEvents/Model/AudioEventEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSpatializer.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct AudioEventEditModelInternal
        {
            static string formatDistanceRange( float64 minDistance, float64 maxDistance )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text.data(), text.capacity(), "%# .. %# m", Fmt( minDistance, Format().precision( 2 ) ), Fmt( maxDistance, Format().precision( 2 ) ) );
                return string{ text.view() };
            }

            static string formatFade( Duration fadeInSeconds, Duration fadeOutSeconds )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text.data(), text.capacity(), "in %# s / out %# s", Fmt( fadeInSeconds.toSeconds(), Format().precision( 2 ) ), Fmt( fadeOutSeconds.toSeconds(), Format().precision( 2 ) ) );
                return string{ text.view() };
            }

            static string formatRange( float32 low, float32 high, const utf8* pUnit )
            {
                fixed_string<constant::buffer::kMax128> text;
                if ( low == high )
                    formatstring( text.data(), text.capacity(), "%# %#", Fmt( low, Format().precision( 2 ) ), pUnit );
                else
                    formatstring( text.data(), text.capacity(), "%# .. %# %#", Fmt( low, Format().precision( 2 ) ), Fmt( high, Format().precision( 2 ) ), pUnit );
                return string{ text.view() };
            }

            static float32 computeUsage( uint32 count, uint32 limit )
            {
                return limit == 0 ? 0.0f : MathUtil::clamp( static_cast<float32>( count ) / static_cast<float32>( limit ), 0.0f, 1.0f );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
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
            _eventName = _library._listEvent.empty() ? hashed_string{} : _library._listEvent.front()._name;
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
        const optional<DiskPath> libraryFile = getSubsystem<AssetPaths>().toDiskPath( _libraryName.view() );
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
            fixed_string<constant::buffer::kMax128> baseName;
            formatstring( baseName.data(), baseName.capacity(), "%#_Copy", _eventName.view() );
            hashed_string newName = hashed_string( baseName.view() );
            for ( uint32 suffix = 2; _library.findEvent( newName ) != nullptr; ++suffix )
            {
                fixed_string<constant::buffer::kMax128> candidate;
                formatstring( candidate.data(), candidate.capacity(), "%#%#", baseName, suffix );
                newName = hashed_string( candidate.view() );
            }
            AudioEventDef copy = *pSource; // 넣기 전에 복사한다 — 넣으면 목록이 다시 잡혀 pSource 가 무효가 될 수 있다
            copy._name         = newName;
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
            const auto             eventIt   = std::find_if( listEvent.begin(), listEvent.end(), [this]( const AudioEventDef& event )
                          { return event._name == _eventName; } );
            if ( eventIt == listEvent.end() )
                return false;
            listEvent.erase( eventIt );
            _eventName = _library._listEvent.empty() ? hashed_string{} : _library._listEvent.front()._name;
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

    void AudioEventEditModel::makeEventFieldRows( const AudioEventDef& eventDesc, const AudioAttenuationDef& attenuation, vector<AudioEventFieldRow>& outListRow )
    {
        using Internal = AudioEventEditModelInternal;
        outListRow.clear();
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldBus" ), string{ eventDesc._bus.c_str() } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVolume" ), Internal::formatRange( eventDesc._volumeDbMin, eventDesc._volumeDbMax, "dB" ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPitch" ), Internal::formatRange( eventDesc._pitchMin, eventDesc._pitchMax, "st" ) } );
        if ( eventDesc._attenuation.empty() )
        {
            outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), string{ "2D" } } );
        }
        else
        {
            string radius = Internal::formatDistanceRange( static_cast<float64>( attenuation._minDistance ), static_cast<float64>( attenuation._maxDistance ) );
            radius += " (";
            radius += eventDesc._attenuation.c_str();
            radius += ")";
            outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldRadius" ), radius } );
        }
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldContainer" ), string{ getEnumName( eventDesc._container ) } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldClipCount" ), to_string( static_cast<uint32>( eventDesc._listClip.size() ) ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldMaxInstances" ),
                                                  eventDesc._maxInstances == 0 ? string{ "-" } : to_string( eventDesc._maxInstances ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldSteal" ), string{ getEnumName( eventDesc._steal ) } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldPriority" ), to_string( eventDesc._priority ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldVirtual" ), string{ getEnumName( eventDesc._virtual ) } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldCooldown" ), Internal::formatRange( eventDesc._cooldownSeconds.toSecondsFloat32(), eventDesc._cooldownSeconds.toSecondsFloat32(), "s" ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldFade" ),
                                                  Internal::formatFade( eventDesc._fadeInSeconds, eventDesc._fadeOutSeconds ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldLoop" ), string{ getEnumName( eventDesc._loopMode ) } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldParameterCount" ), to_string( static_cast<uint32>( eventDesc._listParameterMap.size() ) ) } );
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
        formatstring( text.data(), text.capacity(), "%# s", Fmt( seconds, Format().precision( 2 ) ) );
        return string{ text.view() };
    }

    AudioSubsystem* AudioEventEditModel::findAudioSubsystem()
    {
        return editor::findSubsystem<AudioSubsystem>();
    }

    AudioSubsystem& AudioEventEditModel::getAudioSubsystem()
    {
        return editor::getSubsystem<AudioSubsystem>();
    }

    bool AudioEventEditModel::readStats( AudioEngineStats& outStats )
    {
        AudioSubsystem* const pAudio = findAudioSubsystem();
        if ( pAudio == nullptr || pAudio->isInitialized() == false )
            return false;
        outStats = pAudio->getEngine().getStats();
        return true;
    }

    bool AudioEventEditModel::collectEventNamesIfChanged( const void*& inoutEngineKey, uint32& inoutGeneration, vector<hashed_string>& outListName )
    {
        AudioEngine& engine   = getAudioSubsystem().getEngine();
        const bool   bChanged = inoutEngineKey != &engine || inoutGeneration != engine.getEventLibraryGeneration();
        if ( bChanged == false )
            return false;
        inoutEngineKey  = &engine;
        inoutGeneration = engine.getEventLibraryGeneration();
        engine.collectEventNames( outListName );
        return true;
    }

    void AudioEventEditModel::collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus )
    {
        getAudioSubsystem().getEngine().getInstanceStatuses( outListStatus );
    }

    bool AudioEventEditModel::findEventDesc( const hashed_string& eventName, AudioEventDef& outEventDesc, hashed_string& outLibrary, AudioAttenuationDef& outAttenuation )
    {
        return getAudioSubsystem().getEngine().findEventDesc( eventName, outEventDesc, outLibrary, &outAttenuation );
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
