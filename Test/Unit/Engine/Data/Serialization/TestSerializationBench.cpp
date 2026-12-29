/**
 * @file TestSerializationBench.cpp
 * @brief 비트 · 바이트 · 가변 길이 정수 · JSON 쓰기와 읽기, RLE 압축과 풀기의 처리량(MB/s)입니다. 시간 문턱은 두지 않고 값을 로그(`SerializationBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=SerializationBenchTest.*` 5 번, 줄마다 중앙값.
 *          처리량의 바이트는 쓴 결과(RLE 는 원문)의 크기다. JSON 읽기(`JSONDocument`)가 Engine 에 있어 Core 의 쓰개 벤치도 여기 함께 둔다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Serialization/ByteWriterTestAccess.h"

SW_TEST_FILE_BEGIN( TestSerializationBench )
using namespace sw;

namespace
{
    struct SerializationBenchInternal
    {
        static constexpr int32 kValueCount = 2000000;

        /** @brief 자리마다 다른 값입니다. 옮겨진 비트 수가 고르게 갈려 가변 길이 정수가 1 ~ 5 바이트로 섞입니다. */
        static uint32 makeValue( int32 index )
        {
            const uint32 mixed = static_cast<uint32>( index ) * 2654435761u; // Knuth 의 곱셈 해시 상수
            return mixed >> ( mixed & 31u );
        }

        /** @brief @p byteCount 바이트를 @p nanos 동안 다룬 처리량(MB/s)입니다. */
        static int64 computeMegabytesPerSecond( int64 byteCount, int64 nanos ) { return nanos > 0 ? byteCount * 1000 / nanos : 0; }
    };
} // namespace

/**
 * @brief [SerializationBenchTest] 비트 쓰개로 11 비트 정수와 bool 을 번갈아 쓰고 읽는 처리량, 32 비트 정수만 쓰고 읽는 처리량입니다.
 */
SW_TEST_CASE( SerializationBenchTest, BitStreamThroughput, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = SerializationBenchInternal;
    static constexpr int32 kPackedBits   = 11;
    static constexpr int32 kArrBitWidth[] = { kPackedBits, 32 };
    for ( const int32 bitWidth : kArrBitWidth )
    {
        const bool   bWithFlag = bitWidth == kPackedBits;
        const uint32 mask      = bWithFlag ? ( 1u << kPackedBits ) - 1u : 0xFFFFFFFFu;
        BitWriter    writer;
        writer.reserve( Internal::kValueCount * 4 );
        uint64          expectedSum = 0;
        const Stopwatch writeWatch;
        for ( int32 index = 0; index < Internal::kValueCount; ++index )
        {
            const uint32 value = Internal::makeValue( index ) & mask;
            expectedSum += value;
            writer.writeBits( value, bitWidth );
            if ( bWithFlag )
                writer.writeBool( ( value & 1u ) != 0 );
        }
        const int64 writeNanos = writeWatch.getElapsed().toNanoseconds();
        SW_REQUIRE_FALSE( writer.hasFailed() );

        BitReader       reader( writer.getBytes().data(), writer.getByteCount() );
        uint64          readSum       = 0;
        int32           mismatchCount = 0;
        const Stopwatch readWatch;
        for ( int32 index = 0; index < Internal::kValueCount; ++index )
        {
            const uint32 value = reader.readBits( bitWidth );
            readSum += value;
            if ( bWithFlag )
                mismatchCount += reader.readBool() == ( ( value & 1u ) != 0 ) ? 0 : 1;
        }
        const int64 readNanos = readWatch.getElapsed().toNanoseconds();
        SW_EXPECT_FALSE( reader.hasFailed() );
        SW_EXPECT_EQUAL( expectedSum, readSum );
        SW_EXPECT_EQUAL( 0, mismatchCount );
        SW_LOG_INFO_ID( "SerializationBenchTest.BitStreamThroughput", "%#: write %# / read %# MB/s", bWithFlag ? "11 bits + bool" : "32 bits",
                        Internal::computeMegabytesPerSecond( writer.getByteCount(), writeNanos ), Internal::computeMegabytesPerSecond( writer.getByteCount(), readNanos ) );
    }
}

/**
 * @brief [SerializationBenchTest] 바이트 쓰개로 32 비트 정수와 가변 길이 정수를 쓰고 읽는 처리량입니다.
 */
SW_TEST_CASE( SerializationBenchTest, ByteStreamThroughput, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = SerializationBenchInternal;
    for ( const bool bVarInt : { false, true } )
    {
        vector<uint8> bytes;
        ByteWriter    writer{ bytes };
        writer.reserve( static_cast<size_t>( Internal::kValueCount ) * 5 );
        uint64          expectedSum = 0;
        const Stopwatch writeWatch;
        for ( int32 index = 0; index < Internal::kValueCount; ++index )
        {
            const uint32 value = Internal::makeValue( index );
            expectedSum += value;
            if ( bVarInt )
                ByteWriterTestAccess::writeVarUint( writer, uint64{ value } );
            else
                writer.writeUint32( value );
        }
        const int64 writeNanos = writeWatch.getElapsed().toNanoseconds();

        ByteReader      reader( bytes.data(), bytes.size() );
        uint64          readSum = 0;
        const Stopwatch readWatch;
        for ( int32 index = 0; index < Internal::kValueCount; ++index )
        {
            readSum += bVarInt ? reader.readVarUint<uint32>() : reader.readUint32();
        }
        const int64 readNanos = readWatch.getElapsed().toNanoseconds();
        SW_EXPECT_TRUE( reader.isFullyRead() );
        SW_EXPECT_EQUAL( expectedSum, readSum );
        const int64 byteCount = static_cast<int64>( bytes.size() );
        SW_LOG_INFO_ID( "SerializationBenchTest.ByteStreamThroughput", "%#: write %# / read %# MB/s", bVarInt ? "varint" : "uint32", Internal::computeMegabytesPerSecond( byteCount, writeNanos ),
                        Internal::computeMegabytesPerSecond( byteCount, readNanos ) );
    }
}

/**
 * @brief [SerializationBenchTest] 정수 · 글 · 실수를 든 객체 5 만 개의 JSON 배열을 차례로 쓰는 처리량과, 문서 트리로 읽는 처리량입니다.
 */
SW_TEST_CASE( SerializationBenchTest, JSONThroughput, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                      = SerializationBenchInternal;
    static constexpr int32 kObjectCount = 50000;
    string                 json;
    json.reserve( static_cast<size_t>( kObjectCount ) * 80 );
    JSONWriter      writer{ json };
    const Stopwatch writeWatch;
    writer.beginArray();
    for ( int32 index = 0; index < kObjectCount; ++index )
    {
        writer.beginObject();
        writer.key( "id" );
        writer.valueInt( int64{ index } );
        writer.key( "name" );
        writer.valueString( "an ordinary \"quoted\" name" );
        writer.key( "scale" );
        writer.valueFloat( static_cast<float64>( index ) * 0.125 );
        writer.endObject();
    }
    writer.endArray();
    const int64 writeNanos = writeWatch.getElapsed().toNanoseconds();
    SW_REQUIRE_TRUE( writer.isComplete() );

    JSONDocument    document;
    const Stopwatch readWatch;
    const bool      bParsed   = document.parse( json );
    const int64     readNanos = readWatch.getElapsed().toNanoseconds();
    SW_REQUIRE_TRUE( bParsed );
    SW_EXPECT_EQUAL( string( "an ordinary \"quoted\" name" ), document.getRoot().at( kObjectCount - 1 ).get( "name" ).asString() );
    const int64 byteCount = static_cast<int64>( json.size() );
    SW_LOG_INFO_ID( "SerializationBenchTest.JSONThroughput", "%# objects (%# bytes): write %# / parse %# MB/s", kObjectCount, byteCount, Internal::computeMegabytesPerSecond( byteCount, writeNanos ),
                    Internal::computeMegabytesPerSecond( byteCount, readNanos ) );
}

/**
 * @brief [SerializationBenchTest] 같은 바이트가 64 개씩 이어지는 8 MB 와 이어지지 않는 8 MB 의 RLE 압축 · 풀기 처리량입니다.
 */
SW_TEST_CASE( SerializationBenchTest, RLEThroughput, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = SerializationBenchInternal;
    static constexpr size_t kSourceBytes = 8 * constant::memory::kBytesPerMegabyte;
    static constexpr size_t kRunLength   = 64;
    const shared_ptr<ICompressionCodec> pCodec = CompressionCodecRegistrySubsystem::findCodec( CompressionCodecType::RLE );
    SW_REQUIRE_NOT_NULL( pCodec.get() );
    for ( const bool bHasRuns : { true, false } )
    {
        vector<uint8> source( kSourceBytes );
        for ( size_t index = 0; index < kSourceBytes; ++index )
        {
            source[index] = static_cast<uint8>( bHasRuns ? index / kRunLength : ( index * 7 ) ); // 7 씩 오르면 이웃한 두 바이트가 늘 다르다
        }
        vector<uint8>   compressed( pCodec->compressBound( kSourceBytes ) );
        size_t          compressedSize = 0;
        const Stopwatch compressWatch;
        const bool      bCompressed   = pCodec->compress( source.data(), source.size(), compressed.data(), compressed.size(), compressedSize, 0 );
        const int64     compressNanos = compressWatch.getElapsed().toNanoseconds();
        SW_REQUIRE_TRUE( bCompressed );

        vector<uint8>   restored( kSourceBytes );
        size_t          restoredSize = 0;
        const Stopwatch decompressWatch;
        const bool      bRestored       = pCodec->decompress( compressed.data(), compressedSize, restored.data(), restored.size(), restoredSize );
        const int64     decompressNanos = decompressWatch.getElapsed().toNanoseconds();
        SW_REQUIRE_TRUE( bRestored );
        SW_EXPECT_TRUE( restored == source );
        SW_LOG_INFO_ID( "SerializationBenchTest.RLEThroughput", "%#: compress %# / decompress %# MB/s (%# to %# bytes)", bHasRuns ? "runs of 64" : "no runs",
                        Internal::computeMegabytesPerSecond( static_cast<int64>( kSourceBytes ), compressNanos ), Internal::computeMegabytesPerSecond( static_cast<int64>( kSourceBytes ), decompressNanos ),
                        kSourceBytes, compressedSize );
    }
}

SW_TEST_FILE_END()
