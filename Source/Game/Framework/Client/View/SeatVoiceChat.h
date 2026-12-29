/**
 * @file SeatVoiceChat.h
 * @brief 자리 세션(`SeatNetSessionComponent`)의 음성을 잇는 뷰의 한 벌입니다 — 들은 패킷을 재생하고, 마이크의 말을 패킷으로 만들어 세션에 싣습니다.
 * @details 뷰마다 마이크(`SeatVoiceChat::Capture`) · 재생(`SeatVoiceChat::Playback`) 멤버 둘과 "들은 것 넣기 → 재생 → 잡기 → 보내기" 를 다시 적던 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Platform/Input/Device/MicrophoneDevice.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Foundation/Compression/VoiceChatFormat.h"

namespace sw
{
    class GameObjectManager;
    class SeatNetSessionComponent;

    /** @class SeatVoiceChat @brief 뷰가 멤버 하나로 드는 음성 잇기입니다. 게임 스레드(틱 뒤)에서만 씁니다. */
    class SW_GAME_API SeatVoiceChat
    {
    public:
        /**
         * @brief 한 프레임의 음성입니다. @p pSession 이 들은 패킷을 재생에 넣고, @p bTalking 이면 마이크의 말을 패킷으로 만들어 @p pSession 에 싣습니다.
         * @return 이번 프레임에 만든 패킷 수입니다. 세션이 없으면(@p pSession nullptr) 재생 · 잡기만 하고 패킷은 버린다 — 혼자 하는 판이 "말했다" 를 이 수로 안다.
         */
        uint32 update( const GameObjectManager* pManager, SeatNetSessionComponent* pSession, bool bTalking );
        /** @brief 마이크를 닫고 모은 소리를 버립니다(플레이 끝). */
        void close();

    private:
        /**
         * @brief 마이크의 말을 문턱 · 유지 시간으로 가려 Opus 패킷으로 만듭니다. 동의(`privacy.microphone`)와 콘텐츠 규칙을 여기서 확인합니다.
         * @details 표본은 메모리에만 있고 마이크를 닫을 때 비웁니다(언리얼 `IVoiceCapture` + 인코더 자리).
         */
        class SW_GAME_API Capture
        {
        public:
            Capture();
            ~Capture();

            Capture( const Capture& )            = delete;
            Capture& operator=( const Capture& ) = delete;

            /**
             * @brief @p bTalking 이고 마이크를 쓸 수 있으면 지난 호출 뒤에 말한 프레임을 패킷으로 @p outListPacket 끝에 붙입니다. 아니면 마이크를 닫습니다(프레임마다).
             */
            void update( const GameObjectManager* pManager, bool bTalking, vector<vector<uint8>>& outListPacket );
            /** @brief 마이크를 닫고 남은 표본을 버립니다. */
            void close();

        private:
            MicrophoneDevice _microphone;
            VoiceChatEncoder _encoder;
            vector<int16>    _listSample;    ///< 프레임이 차기 전의 표본
            uint32           _holdFrameLeft; ///< 말이 끊긴 뒤에도 보낼 프레임 수
        };

        /**
         * @brief 받은 음성 패킷을 자리마다 풀어 모아 오디오 엔진의 `voice` 버스로 냅니다. 소리는 메모리에만 있고 `release` 가 클립 캐시에서도 지웁니다.
         * @details shortcut: 100 ms 조각을 따로 재생해 프레임 경계만큼의 틈이 날 수 있다(가장자리를 줄여 딸깍은 없다), 음성이 끊겨 들리면 오디오 엔진에 PCM 스트림 소스를 더한다
         *          (언리얼 `USoundWaveProcedural` 자리).
         */
        class SW_GAME_API Playback
        {
        public:
            Playback();
            ~Playback();

            Playback( const Playback& )            = delete;
            Playback& operator=( const Playback& ) = delete;

            /** @brief 패킷 하나를 그 자리의 흐름에 풀어 붙입니다. 낡은 순번 · 깨진 패킷은 버립니다. */
            void push( const SeatHeardBody& block );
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

        Capture  _capture{}; ///< 마이크 — 다시 켜면 새로 연다
        Playback _playback{};
    };
} // namespace sw
