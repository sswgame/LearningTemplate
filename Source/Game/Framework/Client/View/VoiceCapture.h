/**
 * @file VoiceCapture.h
 * @brief 마이크의 말을 문턱 · 유지 시간으로 가려 Opus 패킷으로 만듭니다. 동의(`privacy.microphone`)와 콘텐츠 규칙을 여기서 확인합니다.
 * @details 표본은 메모리에만 있고 마이크를 닫을 때 비웁니다(언리얼 `IVoiceCapture` + 인코더 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"

#include "Foundation/Compression/VoiceChatFormat.h"

namespace sw
{
    class GameObjectManager;

    class SW_GAME_API VoiceCapture
    {
    public:
        VoiceCapture();
        ~VoiceCapture();

        VoiceCapture( const VoiceCapture& )            = delete;
        VoiceCapture& operator=( const VoiceCapture& ) = delete;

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
} // namespace sw
