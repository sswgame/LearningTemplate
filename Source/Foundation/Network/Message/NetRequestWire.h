/**
 * @file NetRequestWire.h
 * @brief 서비스 요청 프레임의 와이어 도우미입니다. 쓰는 쪽(`NetRequestClient`)과 읽는 쪽(`NetRequestServer`)이 같은 함수를 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/ID128.h"
#include "Core/Serialization/BitWriter.h"

namespace sw
{
    /** @brief 요청 · 응답 프레임 머리의 128 비트 값과 몸 위치를 다루는 함수 묶음입니다. 와이어 형식의 정본은 `NetRequestClient.h` 다. */
    struct NetRequestWire
    {
        static constexpr int32  kBitsPerByte   = 8;
        static constexpr uint32 kWordBits      = 32; ///< 와이어의 단어 — 64 비트 값은 위 단어가 먼저다
        static constexpr int32  kHalfID128Bits = 64;
        static constexpr int32  kMethodBits    = 16; ///< 요청 머리의 메서드 번호(`uint16`)
        static constexpr int32  kStatusBits    = 8;  ///< 응답 머리의 상태(`NetRequestStatus`)

        /** @brief 바이트 정렬한 뒤의 몸 — 읽은 비트를 바이트로 올림한 위치부터 끝까지입니다. */
        static void findPayload( const BitReader& reader, const uint8* pBody, int32 bodySize, const uint8*& pOutPayload, int32& outPayloadSize )
        {
            const int32 offset = ( reader.getBitPosition() + kBitsPerByte - 1 ) / kBitsPerByte;
            pOutPayload        = pBody + offset;
            outPayloadSize     = bodySize - offset;
        }

        /** @brief 128 비트 값을 32 비트씩 위에서부터 씁니다(와이어 형식 `[32 x 4비트]`). */
        template <typename TTag>
        static void writeID128( BitWriter& writer, const ID128<TTag>& value )
        {
            writer.writeBits64( swapWords( value.getHigh() ), kHalfID128Bits );
            writer.writeBits64( swapWords( value.getLow() ), kHalfID128Bits );
        }

        /** @brief `writeID128` 이 쓴 값을 @p TID(`LogTraceID` · `NetIdempotencyKey`)로 읽습니다. 두 읽기를 한 식에 두면 차례가 정해지지 않아 문장으로 나눈다. */
        template <typename TID>
        static TID readID128( BitReader& reader )
        {
            const uint64 high = swapWords( reader.readBits64( kHalfID128Bits ) );
            const uint64 low  = swapWords( reader.readBits64( kHalfID128Bits ) );
            return TID{ high, low };
        }

    private:
        /** @brief 64 비트의 위 · 아래 32 비트를 맞바꿉니다. `writeBits64` 는 아래 32 비트를 먼저 쓰는데 이 와이어는 위 32 비트가 먼저라 바꿔 넘긴다. */
        static constexpr uint64 swapWords( uint64 value ) { return ( value << kWordBits ) | ( value >> kWordBits ); }
    };
} // namespace sw
