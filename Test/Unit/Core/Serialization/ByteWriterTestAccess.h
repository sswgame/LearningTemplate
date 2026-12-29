/**
 * @file ByteWriterTestAccess.h
 * @brief 테스트가 `ByteWriter` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Serialization/ByteReader.h"

#if defined( SW_SHIPPING )
    #error "ByteWriterTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ByteWriterTestAccess @brief `ByteWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ByteWriterTestAccess
    {
        template <ByteOrder kOrder = ByteOrder::Little>
        static void writeUint16( ByteWriter& self, uint16 value )
        {
            ByteOrderCodec::appendUint16<kOrder>( self._bytes, value );
        }
        static void writeVarUint( ByteWriter& self, uint64 value ) { VarIntUtil::encodeVarUint64( value, self._bytes ); }
        static void writeVarInt( ByteWriter& self, int64 value ) { VarIntUtil::encodeVarInt64( value, self._bytes ); }
    };
} // namespace sw
