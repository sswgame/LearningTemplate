#include "pch.h"

#include "Engine/Audio/AudioMusicDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"

#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Presentation/AudioPlayableAsset.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool AudioMusicDef::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    bool AudioMusicDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this );
    }

    void AudioMusicDef::validate( ValidationContext& context ) const
    {
        if ( _listSegment.empty() )
        {
            context.addError( "AudioMusic.MusicNoSegments", "music has no segments" );
            return;
        }
        if ( _tempo <= 0.0f || _beatsPerBar == 0 )
        {
            context.addError( "AudioMusic.MusicNeedsPositiveTempo", "music needs a positive tempo and beats per bar" );
        }
        if ( _startSegment.empty() == false && findSegmentIndex( _startSegment ).has_value() == false )
        {
            context.addError( "AudioMusic.StartSegmentDoesNot", "start segment '%#' does not exist", _startSegment.c_str() );
        }
        for ( size_t segmentIndex = 0; segmentIndex < _listSegment.size(); ++segmentIndex )
        {
            const AudioMusicSegmentDef& segment = _listSegment[segmentIndex];
            const utf8*                 pName   = segment._name.c_str();
            if ( segment._name.empty() )
            {
                context.addError( "AudioMusic.SegmentNoName", "segment %# has no name", segmentIndex );
            }
            for ( size_t otherIndex = segmentIndex + 1; otherIndex < _listSegment.size(); ++otherIndex )
            {
                if ( _listSegment[otherIndex]._name == segment._name )
                {
                    context.addError( "AudioMusic.SegmentDeclaredTwice", "segment '%#' is declared twice", pName );
                }
            }
            if ( segment._listLayer.empty() || segment._bars == 0 )
            {
                context.addError( "AudioMusic.SegmentNeedsLeastOne", "segment '%#' needs at least one layer and one bar", pName );
            }
            for ( const AudioMusicLayerDef& layer : segment._listLayer )
            {
                const bool bCurveMissing      = layer._parameter.empty() == false && layer._listPoint.empty();
                const bool bInvalidMusicLayer = layer._path.empty() || bCurveMissing || AudioMixerDef::isCurveSorted( layer._listPoint ) == false;
                if ( bInvalidMusicLayer )
                {
                    context.addError( "AudioMusic.SegmentLayerNoClip", "segment '%#' has a layer with no clip, or a parameter with an empty or unordered curve", pName );
                }
            }
            if ( segment._next.empty() == false && findSegmentIndex( segment._next ).has_value() == false )
            {
                context.addError( "AudioMusic.SegmentMovesUnknownSegment", "segment '%#' moves to unknown segment '%#'", pName, segment._next.c_str() );
            }
        }
        const hashed_string anyName( "*" );
        for ( const AudioMusicTransitionDef& transition : _listTransition )
        {
            const bool bFromKnown = transition._from.empty() || transition._from == anyName || findSegmentIndex( transition._from ).has_value();
            if ( bFromKnown == false || findSegmentIndex( transition._to ).has_value() == false )
            {
                context.addError( "AudioMusic.TransitionNamesUnknownSegment", "transition '%#' -> '%#' names an unknown segment", transition._from.c_str(), transition._to.c_str() );
            }
        }
    }

    optional<uint32> AudioMusicDef::findSegmentIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&AudioMusicSegmentDef::_name, uint32>( _listSegment, name );
    }

    const AudioMusicTransitionDef* AudioMusicDef::findTransition( const hashed_string& from, const hashed_string& to ) const
    {
        const hashed_string            anyName( "*" );
        const AudioMusicTransitionDef* pAny = nullptr;
        for ( const AudioMusicTransitionDef& transition : _listTransition )
        {
            if ( transition._to != to )
                continue;
            if ( transition._from == from && from.empty() == false )
                return &transition;
            const bool bAny = transition._from.empty() || transition._from == anyName;
            if ( bAny && pAny == nullptr )
                pAny = &transition;
        }
        return pAny;
    }

    float64 AudioMusicDef::computeFramesPerBeat( uint32 segmentIndex ) const
    {
        const float32 segmentTempo = _listSegment[segmentIndex]._tempo;
        const float32 tempo        = segmentTempo > 0.0f ? segmentTempo : _tempo;
        return 60.0 / static_cast<float64>( tempo ) * static_cast<float64>( audio::kSampleRate );
    }

    uint32 AudioMusicDef::getBeatsPerBar( uint32 segmentIndex ) const
    {
        const uint32 segmentBeats = _listSegment[segmentIndex]._beatsPerBar;
        return segmentBeats > 0 ? segmentBeats : _beatsPerBar;
    }

    uint64 AudioMusicDef::computeSegmentFrames( uint32 segmentIndex ) const
    {
        const float64 frames = computeFramesPerBeat( segmentIndex ) * static_cast<float64>( getBeatsPerBar( segmentIndex ) ) *
                               static_cast<float64>( _listSegment[segmentIndex]._bars );
        return static_cast<uint64>( frames + 0.5 );
    }

    /** @brief 오디오 음악 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( AudioMusic, AssetTypeDef::makeDataFile( "audiomusic", AssetPathRule{ {}, {}, AudioMusicAsset::kExtension }, AssetTypeLoader::of<AudioMusicDef>() ) );
} // namespace sw
