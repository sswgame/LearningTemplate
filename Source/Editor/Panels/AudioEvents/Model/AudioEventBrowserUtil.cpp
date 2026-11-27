#include "pch.h"

#include "Editor/Panels/AudioEvents/Model/AudioEventBrowserUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioEventLibrary.h"
#include "Engine/Audio/AudioSpatializer.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct AudioEventBrowserUtilInternal
        {
            static string formatDistanceRange( float64 minDistance, float64 maxDistance )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text.data(), text.capacity(), "%# .. %# m", Fmt( minDistance, Format().precision( 2 ) ), Fmt( maxDistance, Format().precision( 2 ) ) );
                return string{ text.view() };
            }

            static string formatFade( float64 fadeInSeconds, float64 fadeOutSeconds )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text.data(), text.capacity(), "in %# s / out %# s", Fmt( fadeInSeconds, Format().precision( 2 ) ), Fmt( fadeOutSeconds, Format().precision( 2 ) ) );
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
    void AudioEventBrowserUtil::filterEventNames( const vector<hashed_string>& listName, string_view filter, vector<hashed_string>& outListName )
    {
        outListName.clear();
        for ( const hashed_string& name : listName )
        {
            if ( StringUtil::contains( name.view(), filter, true ) )
                outListName.push_back( name );
        }
        VectorUtil::sort( outListName, HashedStringLexicalLess{} );
    }

    void AudioEventBrowserUtil::makeEventFieldRows( const AudioEventDef& eventDesc, const AudioAttenuationDef& attenuation, vector<AudioEventFieldRow>& outListRow )
    {
        using Internal = AudioEventBrowserUtilInternal;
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
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldCooldown" ), Internal::formatRange( eventDesc._cooldownSeconds, eventDesc._cooldownSeconds, "s" ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldFade" ),
                                                  Internal::formatFade( static_cast<float64>( eventDesc._fadeInSeconds ), static_cast<float64>( eventDesc._fadeOutSeconds ) ) } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldLoop" ), string{ eventDesc._bLoop ? "true" : "false" } } );
        outListRow.push_back( AudioEventFieldRow{ SW_LOCKEY( "EditorAudioEvents", "FieldParameterCount" ), to_string( static_cast<uint32>( eventDesc._listParameterMap.size() ) ) } );
    }

    void AudioEventBrowserUtil::makeInstanceRows( const vector<AudioInstanceStatus>& listStatus, const hashed_string& eventFilter, vector<AudioInstanceStatus>& outListRow )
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

    AudioVoiceProfile AudioEventBrowserUtil::makeVoiceProfile( const AudioEngineStats& stats )
    {
        using Internal = AudioEventBrowserUtilInternal;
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

    string AudioEventBrowserUtil::formatRemainingSeconds( float32 seconds )
    {
        if ( seconds < 0.0f )
            return string{ SW_LOCKEY( "EditorAudioEvents", "RemainingLoop" ) };
        fixed_string<constant::buffer::kMax32> text;
        formatstring( text.data(), text.capacity(), "%# s", Fmt( seconds, Format().precision( 2 ) ) );
        return string{ text.view() };
    }

    hashed_string AudioEventBrowserUtil::duplicateEvent( AudioEventLibrary& inoutLibrary, const hashed_string& source )
    {
        const AudioEventDef* pSource = inoutLibrary.findEvent( source );
        if ( pSource == nullptr )
            return hashed_string{};
        // 겹치지 않는 이름을 찾는다 — 이름이 겹치면 라이브러리 검사가 저장을 막는다.
        fixed_string<constant::buffer::kMax128> baseName;
        formatstring( baseName.data(), baseName.capacity(), "%#_Copy", source.view() );
        hashed_string newName = hashed_string( baseName.view() );
        for ( uint32 suffix = 2; inoutLibrary.findEvent( newName ) != nullptr; ++suffix )
        {
            fixed_string<constant::buffer::kMax128> candidate;
            formatstring( candidate.data(), candidate.capacity(), "%#%#", baseName, suffix );
            newName = hashed_string( candidate.view() );
        }
        AudioEventDef copy = *pSource; // 넣기 전에 복사한다 — 넣으면 목록이 다시 잡혀 pSource 가 무효가 될 수 있다
        copy._name         = newName;
        inoutLibrary._listEvent.push_back( std::move( copy ) );
        return newName;
    }

    bool AudioEventBrowserUtil::removeEvent( AudioEventLibrary& inoutLibrary, const hashed_string& name )
    {
        vector<AudioEventDef>& listEvent = inoutLibrary._listEvent;
        const auto             eventIt   = std::find_if( listEvent.begin(), listEvent.end(), [&name]( const AudioEventDef& event )
                      { return event._name == name; } );
        if ( eventIt == listEvent.end() )
            return false;
        listEvent.erase( eventIt );
        return true;
    }

    AudioSubsystem* AudioEventBrowserUtil::findAudioSubsystem()
    {
        return editor::findSubsystem<AudioSubsystem>();
    }

    AudioSubsystem& AudioEventBrowserUtil::getAudioSubsystem()
    {
        return editor::getSubsystem<AudioSubsystem>();
    }

    bool AudioEventBrowserUtil::readStats( AudioEngineStats& outStats )
    {
        AudioSubsystem* const pAudio = findAudioSubsystem();
        if ( pAudio == nullptr || pAudio->isInitialized() == false )
            return false;
        outStats = pAudio->getEngine().getStats();
        return true;
    }

    bool AudioEventBrowserUtil::collectEventNamesIfChanged( const void*& inoutEngineKey, uint32& inoutGeneration, vector<hashed_string>& outListName )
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

    void AudioEventBrowserUtil::collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus )
    {
        getAudioSubsystem().getEngine().getInstanceStatuses( outListStatus );
    }

    bool AudioEventBrowserUtil::findEventDesc( const hashed_string& eventName, AudioEventDef& outEventDesc, hashed_string& outLibrary, AudioAttenuationDef& outAttenuation )
    {
        return getAudioSubsystem().getEngine().findEventDesc( eventName, outEventDesc, outLibrary, &outAttenuation );
    }

    void AudioEventBrowserUtil::postEvent( const hashed_string& eventName )
    {
        (void)getAudioSubsystem().getEngine().postEvent( eventName ); // 재생 id 는 쓰지 않는다 — 끝나면 저절로 멈춘다
    }

    bool AudioEventBrowserUtil::openDataFile( string_view path )
    {
        return EditorAssetCommands::openPath( path );
    }
} // namespace sw::editor
