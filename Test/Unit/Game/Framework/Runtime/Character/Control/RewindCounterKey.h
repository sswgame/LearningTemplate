#pragma once

#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw::test
{
    /** @brief 상태가 64 비트 값 하나인 가짜 되감기 세계의 키 바이트입니다. 상태 · 틱을 앞에 적고, 되돌릴 때 틱이 맞는지 본다. */
    struct RewindCounterKey
    {
        static constexpr size_t kStateBytes = sizeof( uint64 ) + sizeof( uint32 );

        /** @brief @p state · @p tick 을 적고 @p byteCount 바이트까지 0 으로 채웁니다(@p byteCount 가 작으면 kStateBytes). */
        static void write( vector<uint8>& outBytes, uint64 state, uint32 tick, size_t byteCount = kStateBytes )
        {
            outBytes.assign( byteCount < kStateBytes ? kStateBytes : byteCount, uint8{ 0 } );
            ByteOrderCodec::writeUint64( outBytes.data(), state );
            ByteOrderCodec::writeUint32( outBytes.data() + sizeof( uint64 ), tick );
        }

        /** @brief @p bytes 의 상태를 @p outState 로 읽습니다. 바이트가 모자라거나 적힌 틱이 @p keyTick 과 다르면 false 이고 @p outState 는 그대로입니다. */
        [[nodiscard]] static bool read( const vector<uint8>& bytes, uint32 keyTick, uint64& outState )
        {
            ByteReader   reader( bytes.data(), bytes.size() );
            const uint64 state = reader.readUint64();
            const uint32 tick  = reader.readUint32();
            if ( reader.hasFailed() || tick != keyTick )
                return false;
            outState = state;
            return true;
        }
    };
} // namespace sw::test
