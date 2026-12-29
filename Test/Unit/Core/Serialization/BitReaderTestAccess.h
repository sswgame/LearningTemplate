/**
 * @file BitReaderTestAccess.h
 * @brief 테스트가 `BitReader` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"
#include "Core/Serialization/BitWriter.h"

#if defined( SW_SHIPPING )
    #error "BitReaderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct BitReaderTestAccess @brief `BitReader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BitReaderTestAccess
    {
        static float4 readFiniteFloat4( BitReader& self )
        {
            float4 value{};
            value._x = self.readFiniteFloat();
            value._y = self.readFiniteFloat();
            value._z = self.readFiniteFloat();
            value._w = self.readFiniteFloat();
            return value;
        }

        static bool skipBlob( BitReader& self, int32 maxSize )
        {
            int32 size = 0;
            return self.readBlobSize( maxSize, size ) && self.skipBytes( size );
        }

        static void alignToByte( BitReader& self )
        {
            const int32 remainder = self._bitPosition & 7;
            if ( remainder != 0 )
                (void)self.readBits( 8 - remainder ); // 채움 비트는 값이 필요 없다 — 넘치면 readBits 가 _bOverflow 를 세운다
        }

        template <typename E>
        static E readEnum( BitReader& self, int32 bitCount )
        {
            const uint32 raw = self.readBits( bitCount );
            if ( self.hasFailed() )
                return E{};
            if ( raw >= static_cast<uint32>( E::Count ) )
            {
                self._bOverflow = SW_TRUE;
                return E{};
            }
            return static_cast<E>( raw );
        }
    };
} // namespace sw
