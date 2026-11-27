#include "pch.h"

#include "Engine/Animation/Facial/LipSyncImport.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Presentation/AudioPlayableAsset.h"
#include "Engine/Presentation/IVoiceDecoder.h"

namespace sw
{
    bool LipSyncImport::isVoiceAudio( string_view relativePath )
    {
        const bool bAudio = AudioClipAssetKind::isDecodable( relativePath ); // 공통 디코더가 읽는 소리(접미사 칸, 서버도 읽는 종류 정의)
        return bAudio && ( relativePath.find( "/voice/" ) != string_view::npos || StringUtil::startsWith( relativePath, "voice/", true ) );
    }

    string LipSyncImport::makeCompanionTrackPath( string_view assetID )
    {
        return isVoiceAudio( assetID ) ? VisemeTrack::makePathForAudio( assetID ) : string{};
    }

    uint32 LipSyncImport::importAll( const AbsolutePath& contentRoot, const AbsolutePath& outputRoot, const LipSyncSettings& settings, uint32& outFailedCount )
    {
        IVoiceDecoder* const pDecoder = IVoiceDecoder::find();
        if ( pDecoder == nullptr )
        {
            SW_LOG_ERROR_ID( "LipSync.NoVoiceDecoder", "Lip sync import needs the audio decoder - this build has no audio (the client build imports)" );
            ++outFailedCount;
            return 0;
        }
        vector<AbsolutePath> listFile;
        if ( AssetPaths::collectContentFiles( contentRoot, "", listFile ) == false )
        {
            SW_LOG_ERROR_ID( "LipSync.ListFailed", "Lip sync import could not list '%#' - nothing is imported", contentRoot.str() );
            ++outFailedCount;
            return 0;
        }
        const string normalizedRoot = PathText::trimTrailingSlashes( PathText::normalizeSeparators( contentRoot.str() ) );
        uint32       writtenCount   = 0;
        for ( const AbsolutePath& filePath : listFile )
        {
            const string normalized = PathText::normalizeSeparators( filePath.str() );
            const string relative   = normalized.substr( MathUtil::min( normalizedRoot.size() + 1, normalized.size() ) );
            if ( isVoiceAudio( relative ) == false )
                continue;
            vector<float32> listSample;
            uint32          sampleRate = 0;
            if ( pDecoder->decodeMono( AssetID{ relative }, listSample, sampleRate ) == false )
            {
                SW_LOG_ERROR_ID( "LipSync.DecodeFailed", "Lip sync import could not decode '%#'", relative.c_str() );
                ++outFailedCount;
                continue;
            }
            VisemeTrack track;
            VisemeTrack::analyze( listSample, sampleRate, settings, track );
            const AbsolutePath trackPath = FileUtil::toDiskPath( VisemeTrack::makePathForAudio( outputRoot.empty() ? normalized : outputRoot.join( relative ).str() ) );
            if ( track.saveToFile( trackPath ) == false )
            {
                SW_LOG_ERROR_ID( "LipSync.WriteFailed", "Lip sync import could not write '%#'", trackPath.c_str() );
                ++outFailedCount;
                continue;
            }
            SW_LOG_INFO_ID( "LipSync.LipSyncFrames", "Lip sync: '%#' -> %# frames", relative.c_str(), track.getFrameCount() );
            ++writtenCount;
        }
        return writtenCount;
    }
} // namespace sw

SW_ASSET_COMPANION( VoiceVisemeTrack, &::sw::LipSyncImport::makeCompanionTrackPath );
