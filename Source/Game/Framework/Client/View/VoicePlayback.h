/**
 * @file VoicePlayback.h
 * @brief 받은 음성 패킷을 자리마다 풀어 모아 오디오 엔진의 `voice` 버스로 냅니다. 소리는 메모리에만 있고 `release` 가 클립 캐시에서도 지웁니다.
 * @details shortcut: 100 ms 조각을 따로 재생해 프레임 경계만큼의 틈이 날 수 있다(가장자리를 줄여 딸깍은 없다), 음성이 끊겨 들리면 오디오 엔진에 PCM 스트림 소스를 더한다
 *          (언리얼 `USoundWaveProcedural` 자리).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Compression/VoiceChatFormat.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

namespace sw
{
    class SW_GAME_API VoicePlayback
    {
    public:
        VoicePlayback();
        ~VoicePlayback();

        VoicePlayback( const VoicePlayback& )            = delete;
        VoicePlayback& operator=( const VoicePlayback& ) = delete;

        /** @brief 패킷 하나를 그 자리의 흐름에 풀어 붙입니다. 낡은 순번 · 깨진 패킷은 버립니다. */
        void push( const SeatVoiceBlock& block );
        /** @brief 다 모인 조각과, 더 오지 않는 자투리를 재생합니다(프레임마다). */
        void update();
        /** @brief 모은 소리와 클립 캐시의 조각을 버립니다. */
        void release();

    private:
        struct Stream
        {
            unique_ptr<VoiceChatDecoder> _decoder{};
            vector<float32>              _listSample{};
            MonotonicNanoseconds         _lastPush{};
            float32                      _gain{ 0.0f };
            uint32                       _nextSlot{ 0 };
            int32                        _seat{ 0 };
        };

        void play( Stream& stream );

    private:
        vector<Stream>        _listStream;
        vector<hashed_string> _listClipPath; ///< 캐시에 넣은 조각(`release` 가 지운다)
    };
} // namespace sw
