#include "pch.h"

#include "Core/File/ByteRange.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/Interface/IMonoAudioDecoder.h"
#include "Engine/Data/Content/AssetIO.h"

namespace sw
{
    namespace
    {
        /**
         * @class MonoAudioDecoder
         * @brief 립싱크의 음성 디코드 창구(`IMonoAudioDecoder`)를 클립 디코더(WAV · OGG)로 잇습니다. 상태가 없다.
         */
        class MonoAudioDecoder final : public IMonoAudioDecoder
        {
        public:
            bool decodeMono( const AssetID& assetID, vector<float32>& outListSample, uint32& outSampleRate ) override
            {
                vector<uint8> bytes;
                AudioPCM      pcm;
                AudioClipData clip;
                if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
                    return false;
                if ( AudioPCM::decode( assetID.view(), bytes.data(), bytes.size(), pcm ) == false || AudioClipData::convertPCM( pcm, clip ) == false )
                    return false;
                clip.copyMonoSamples( outListSample );
                outSampleRate = clip._sampleRate;
                return true;
            }
        };

        MonoAudioDecoder                      s_audioVoiceDecoder;
        const IMonoAudioDecoder::AutoRegister s_audioVoiceDecoderAutoRegister{ &s_audioVoiceDecoder };
    } // namespace
} // namespace sw
