/**
 * @file VoiceCodec.h
 * @brief 음성 블록의 G.711 µ-law 코덱입니다(16 kHz 모노, 블록 `SeatSessionMessage::kVoiceBlockSamples` 표본).
 * @details shortcut: 초당 16 KB 를 그대로 보낸다, 인터넷 대전에서 대역이 모자라면 Opus 로 바꾼다(언리얼 · 유니티의 음성 SDK 가 쓰는 코덱).
 *          출처: ITU-T G.711 (https://www.itu.int/rec/T-REC-G.711)
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct SW_GAME_API VoiceCodec
    {
        /** @brief 16 비트 표본 하나를 µ-law 바이트로 바꿉니다. */
        static uint8 encode( int16 sample );
        /** @brief µ-law 바이트를 16 비트 표본으로 되돌립니다. */
        static int16 decode( uint8 code );
        /** @brief 마이크 없이 소리 길을 확인하는 사인파 블록 하나입니다. */
        static vector<uint8> makeToneBlock( float32 hertz );
    };
} // namespace sw
