/**
 * @file AudioDumpSubsystem.cpp
 * @brief `-gv_audioDumpPath=<파일>.wav` — 장치 없는 오프라인 렌더를 스트림이 끝날 때(서비스를 내릴 때 · 레이아웃을 바꿀 때) WAV(채널 마스크 포함, 최대 60 초)로 남기는 개발 리스너입니다.
 * @details 개발 도구 소스다(DevTools — 배포 구성이 짓지 않는다. 언리얼 Developer 모듈 자리). 오디오 서비스는 이 파일을 모르고 렌더한 블록을 리스너 등록(`AudioRenderListenerRegistration`)에 넘길 뿐이다.
 *          5.1 · 7.1 의 결정적 오프라인 렌더를 파일로 남겨 분석할 때 쓴다(언리얼 `ISubmixBufferListener` 로 마스터 출력을 녹음하는 자리).
 */
#include "pch.h"

#include "Dev/Tools/Client/Audio/AudioDumpSubsystem.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/IAudioRenderListener.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /** @brief `-gv_audioDumpPath=<파일>.wav`: 장치 없는 오프라인 렌더를 스트림이 끝날 때 이 WAV(채널 마스크 포함, 최대 60 초)로 남깁니다. 비면 쌓지 않습니다. */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_audioDumpPath, "", "오프라인 오디오 렌더를 내릴 때 이 WAV 로 남김(비면 끄기)" );

    namespace
    {
        /**
         * @class AudioDumpListener
         * @brief 경로가 있으면 블록을 쌓고(상한까지), 스트림이 끝나면 WAV 로 씁니다. 쌓기는 렌더 스레드(워커)에서, 쓰기는 합류한 뒤 게임 스레드에서 불려 겹치지 않는다. 쌓는 곳은 엔진 범위의 `AudioDumpSubsystem` 다.
         */
        class AudioDumpListener final : public IAudioRenderListener
        {
        public:
            /** @brief 쌓는 최대 길이(초)입니다. 7.1 이면 약 110 MB 이며, 넘는 부분은 쌓지 않습니다. */
            static constexpr uint32 kMaxDumpSeconds = 60;

            void onRenderedBlock( const float32* pSample, uint32 frameCount, AudioChannelLayout layout ) override
            {
                if ( gv_audioDumpPath.get().empty() )
                    return;
                AudioDumpSubsystem* const pBuffer = engine::EngineScopeUtil::findSubsystem<AudioDumpSubsystem>();
                if ( pBuffer == nullptr )
                    return; // 엔진 범위가 없다(엔진 없는 오디오 테스트) — 쌓을 곳이 없다
                vector<float32>& listSample   = pBuffer->_listSample;
                const size_t     channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
                const size_t     dumpLimit    = static_cast<size_t>( kMaxDumpSeconds ) * AudioBlockView::kSampleRate * channelCount;
                if ( listSample.size() >= dumpLimit )
                    return;
                listSample.insert( listSample.end(), pSample, pSample + static_cast<size_t>( frameCount ) * channelCount );
            }

            void onStreamEnded( AudioChannelLayout layout ) override
            {
                AudioDumpSubsystem* const pBuffer = engine::EngineScopeUtil::findSubsystem<AudioDumpSubsystem>();
                if ( pBuffer == nullptr || pBuffer->_listSample.empty() )
                    return;
                vector<float32>&   listSample   = pBuffer->_listSample;
                const AbsolutePath path         = gv_audioDumpPath.getPath();
                const uint32       channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
                if ( channelCount == 0 )
                {
                    // 범위 밖 레이아웃은 채널 수가 0 이다(`getChannelCount`). 프레임 수를 낼 수 없어 쌓은 것을 버린다.
                    SW_LOG_ERROR_ID( "AudioSubsystem.AudioDumpLayoutInvalid", "Audio dump layout %# has no channels - the dump is dropped", static_cast<int32>( layout ) );
                    listSample.clear();
                    return;
                }
                vector<uint8> bytes;
                AudioPCM::encodeWAVFloat32( listSample.data(), static_cast<uint32>( listSample.size() / channelCount ), channelCount,
                                            AudioChannelLayoutInfo::getChannelMask( layout ), AudioBlockView::kSampleRate, bytes );
                listSample.clear();
                if ( FileUtil::writeFile( path, bytes ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "AudioSubsystem.CouldNotWriteAudio", "Could not write the audio dump '%#'", path.str() );
                    return;
                }
                SW_LOG_INFO_ID( "AudioSubsystem.AudioDumpWrittenChannels", "Audio dump written: %# (%# channels)", path.str(), channelCount );
            }
        };

        AudioDumpListener s_audioDumpListener;
    } // namespace

    SW_STATIC_REGISTRATION( AudioRenderListenerRegistration, AudioDump, "AudioDump", &s_audioDumpListener );
} // namespace sw
