// 외부 라이브러리 코덱(LZ4 · Zstd · Zlib) — 왕복이 바이트까지 같고, 라이브러리 길이 타입에 담기지 않는 크기를 스스로 거절하며, zlib 은 잘린 입력 · 모자란 버퍼를
// 실패로 알리고, 등록한 코덱을 압축 스트림이 집어 쓴다(nogpu). 코덱은 Engine 이 링크한다(Core 는 압축 라이브러리에 기대지 않는다). 측정은 벤치라 옮기지 않았다.
#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Compression/CompressionStream.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Compression/CompressionCodecRegistrySubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestCompressionCodecs )

namespace
{
    /** @brief 외부 라이브러리로 압축하는 코덱입니다. */
    constexpr sw::CompressionCodecType kArrExternalCodec[] = { sw::CompressionCodecType::LZ4, sw::CompressionCodecType::Zstd, sw::CompressionCodecType::Zlib };

    /** @brief 엔진 데이터를 닮은 테스트 버퍼 — 반복 구조 + 유사 난수 바이트가 섞인다. */
    sw::vector<uint8> makeSampleBuffer( size_t byteSize )
    {
        sw::vector<uint8> byteBuffer;
        byteBuffer.reserve( byteSize );

        uint32 seed = 0x12345678u;
        while ( byteBuffer.size() < byteSize )
        {
            // 1) 반복되는 헤더 비슷한 구간 (압축이 잘 먹는다)
            const utf8* pTag = "{ \"component\": \"MeshComponent\", \"transform\": [ ";
            for ( const utf8* p = pTag; *p != '\0' && byteBuffer.size() < byteSize; ++p )
            {
                byteBuffer.push_back( static_cast<uint8>( *p ) );
            }

            // 2) 유사 난수 바이트 (잘 안 먹는다)
            for ( uint32 index = 0; index < 24 && byteBuffer.size() < byteSize; ++index )
            {
                seed = seed * 1664525u + 1013904223u;
                byteBuffer.push_back( static_cast<uint8>( seed >> 16 ) );
            }
        }
        return byteBuffer;
    }

    /** @brief 한 코덱으로 압축 · 해제해 압축 크기와 왕복 결과를 돌려줍니다. 압축이 실패하면 압축 크기는 0 입니다. */
    struct CodecRoundTrip
    {
        size_t _compressedSize{ 0 };
        bool   _bRoundTripOk{ false };
    };

    CodecRoundTrip roundTrip( sw::ICompressionCodec& codec, const sw::vector<uint8>& listOriginal )
    {
        CodecRoundTrip    result{};
        sw::vector<uint8> listCompressed( codec.compressBound( listOriginal.size() ) );
        size_t            compressedSize{ 0 };
        if ( codec.compress( listOriginal.data(), listOriginal.size(), listCompressed.data(), listCompressed.size(), compressedSize, 0 ) == false )
            return result;
        result._compressedSize = compressedSize;

        sw::vector<uint8> listRestored( listOriginal.size() );
        size_t            restoredSize{ 0 };
        if ( codec.decompress( listCompressed.data(), compressedSize, listRestored.data(), listRestored.size(), restoredSize ) == false )
            return result;
        result._bRoundTripOk = restoredSize == listOriginal.size() && sw::Memory::compare( listRestored.data(), listOriginal.data(), listOriginal.size() ) == 0;
        return result;
    }
} // namespace

/**
 * @brief [CompressionCodecTest] LZ4 · Zstd · Zlib 왕복이 원본과 바이트까지 같고, 반복이 있는 표본을 줄인다
 * @details Zlib 은 팩이 실제로 쓰는 코덱이라 팩 쿠킹으로 간접적으로만 지나가게 두지 않고 직접 왕복을 본다.
 */
SW_TEST_CASE( CompressionCodecTest, ExternalCodecRoundTrip )
{
    const sw::vector<uint8> listOriginal = makeSampleBuffer( size_t{ 256 } * 1024 );

    const sw::CompressionCodecRegistrySubsystem registry;
    for ( const sw::CompressionCodecType type : kArrExternalCodec )
    {
        const sw::shared_ptr<sw::ICompressionCodec> pCodec = sw::CompressionCodecRegistrySubsystem::findCodec( type, &registry );
        SW_REQUIRE_NOT_NULL( pCodec.get() );
        const CodecRoundTrip result = roundTrip( *pCodec, listOriginal );
        SW_EXPECT_TRUE_MSG( result._bRoundTripOk, pCodec->getCodecName() );
        SW_EXPECT_TRUE_MSG( 0 < result._compressedSize && result._compressedSize < listOriginal.size(), pCodec->getCodecName() );
    }
}

/**
 * @brief [CompressionCodecTest] 라이브러리 길이 타입에 담기지 않는 크기를 코덱이 스스로 거절한다(`compressBound` 는 메모리 없이 물을 수 있다)
 * @details zlib 의 `uLong` 은 Windows 에서 32비트라, 4GB 를 넘는 크기를 그대로 캐스팅하면 잘린 값만큼 압축하고 성공을 보고한다. LZ4 도 int32 한계가 있다.
 *          zlib 의 한계는 플랫폼마다 달라(리눅스 LP64 는 64비트) 어느 쪽에서도 참인 계약을 본다 — 0(못 담는다)이거나 진짜 쓸 수 있는 한계다.
 */
SW_TEST_CASE( CompressionCodecTest, CodecsRejectSizesTheirLibraryCannotHold )
{
    const sw::CompressionCodecRegistrySubsystem registry;
    const sw::shared_ptr<sw::ICompressionCodec> pLZ4 = sw::CompressionCodecRegistrySubsystem::findCodec( sw::CompressionCodecType::LZ4, &registry );
    SW_REQUIRE_NOT_NULL( pLZ4.get() );
    const sw::shared_ptr<sw::ICompressionCodec> pZstd = sw::CompressionCodecRegistrySubsystem::findCodec( sw::CompressionCodecType::Zstd, &registry );
    SW_REQUIRE_NOT_NULL( pZstd.get() );
    const sw::shared_ptr<sw::ICompressionCodec> pZlib = sw::CompressionCodecRegistrySubsystem::findCodec( sw::CompressionCodecType::Zlib, &registry );
    SW_REQUIRE_NOT_NULL( pZlib.get() );

    if constexpr ( sizeof( size_t ) > 4 )
    {
        const size_t hugeSize = ( static_cast<size_t>( 1 ) << 33 ); // 8 GiB
        SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), pLZ4->compressBound( hugeSize ) );
        const size_t zlibHugeBound = pZlib->compressBound( hugeSize );
        SW_EXPECT_TRUE_MSG( zlibHugeBound == 0 || zlibHugeBound >= hugeSize, "zlib returned the bound of a truncated size - callers size their buffer from it" );
        SW_EXPECT_TRUE( pZstd->compressBound( hugeSize ) >= hugeSize );
    }

    const size_t normalSize = size_t{ 64 } * 1024;
    SW_EXPECT_TRUE( pLZ4->compressBound( normalSize ) >= normalSize );
    SW_EXPECT_TRUE( pZlib->compressBound( normalSize ) >= normalSize );
    SW_EXPECT_TRUE( pZstd->compressBound( normalSize ) >= normalSize );
}

/**
 * @brief [CompressionCodecTest] 해제 상한은 size_t 를 넘으면 최댓값으로 멈추고 감기지 않는다
 * @details 32 비트 size_t 대상(Android armv7 · 웹)에서는 압축 몇 MB 에 곱이 넘친다. 이 호스트의 size_t 끝 근처 크기로 같은 넘침을 만든다.
 *          변이: `decompressBound` 가 `scaleBound` 대신 그냥 곱하면 감긴 작은 값이 나와 진다.
 */
SW_TEST_CASE( CompressionCodecTest, DecompressBoundSaturatesInsteadOfWrapping )
{
    const size_t maxSize = ~size_t{ 0 };
    const sw::CompressionCodecRegistrySubsystem registry;
    for ( const sw::CompressionCodecType type : kArrExternalCodec )
    {
        const sw::shared_ptr<sw::ICompressionCodec> pCodec = sw::CompressionCodecRegistrySubsystem::findCodec( type, &registry );
        SW_REQUIRE_NOT_NULL( pCodec.get() );
        SW_EXPECT_TRUE_MSG( pCodec->decompressBound( maxSize / 2 ) == maxSize, pCodec->getCodecName() );
        SW_EXPECT_TRUE_MSG( pCodec->decompressBound( 1024 ) >= 1024, pCodec->getCodecName() );
    }
}

/**
 * @brief [CompressionCodecTest] zlib 은 잘린 입력 · 모자란 대상 버퍼 · 모자란 압축 버퍼를 실패로 알린다
 * @details 코덱은 `compress2` · `uncompress` 대신 같은 일을 `z_stream` 으로 한다(할당 함수를 sw 할당자로 주기 위해). 두 함수가 실패로 알리던 경우가
 *          그대로 실패여야 한다 — 잘린 팩 항목을 성공으로 읽으면 뒷부분이 0 인 자산이 올라온다.
 */
SW_TEST_CASE( CompressionCodecTest, ZlibReportsTruncatedInputAndShortBuffers )
{
    const sw::vector<uint8>                     listOriginal = makeSampleBuffer( size_t{ 16 } * 1024 );
    const sw::CompressionCodecRegistrySubsystem registry;
    const sw::shared_ptr<sw::ICompressionCodec> pZlib = sw::CompressionCodecRegistrySubsystem::findCodec( sw::CompressionCodecType::Zlib, &registry );
    SW_REQUIRE_NOT_NULL( pZlib.get() );

    sw::vector<uint8> listCompressed( pZlib->compressBound( listOriginal.size() ) );
    size_t            compressedSize{ 0 };
    SW_REQUIRE_TRUE( pZlib->compress( listOriginal.data(), listOriginal.size(), listCompressed.data(), listCompressed.size(), compressedSize, 0 ) );
    SW_EXPECT_TRUE_MSG( compressedSize < listOriginal.size(), "레벨 0 은 코덱 기본값이다. zlib 자신의 레벨 0(무압축)으로 넘기면 팩(PackConfig 의 _level 0)이 줄지 않는다" );

    sw::vector<uint8> listRestored( listOriginal.size() );
    size_t            restoredSize{ 0 };
    SW_EXPECT_LOG( "Compression.ZlibInflateFailed" );
    SW_EXPECT_FALSE( pZlib->decompress( listCompressed.data(), compressedSize / 2, listRestored.data(), listRestored.size(), restoredSize ) );
    SW_EXPECT_FALSE( pZlib->decompress( listCompressed.data(), compressedSize, listRestored.data(), listRestored.size() / 2, restoredSize ) );
    SW_REQUIRE_TRUE( pZlib->decompress( listCompressed.data(), compressedSize, listRestored.data(), listRestored.size(), restoredSize ) );
    SW_EXPECT_EQUAL( listOriginal.size(), restoredSize );

    sw::vector<uint8> listTooSmall( compressedSize / 2 );
    size_t            tooSmallSize{ 0 };
    SW_EXPECT_LOG( "Compression.ZlibDeflateFailed" );
    SW_EXPECT_FALSE( pZlib->compress( listOriginal.data(), listOriginal.size(), listTooSmall.data(), listTooSmall.size(), tooSmallSize, 0 ) );
}

/**
 * @brief [CompressionCodecTest] 문맥을 다시 써도 앞 호출(큰 버퍼 · 실패 · 다른 레벨)의 상태가 다음 호출에 남지 않는다
 * @details 변이: zlib 해제에서 `avail_out` 을 비우지 않으면 여유 큰 해제 바로 뒤의 작은 용량 해제가 남은 용량으로 성공한다.
 */
SW_TEST_CASE( CompressionCodecTest, ReusedContextCarriesNothingOver )
{
    const sw::vector<uint8> listLarge = makeSampleBuffer( size_t{ 64 } * 1024 );
    const sw::vector<uint8> listSmall = makeSampleBuffer( size_t{ 1024 } );

    const sw::CompressionCodecRegistrySubsystem registry;
    for ( const sw::CompressionCodecType type : { sw::CompressionCodecType::Zstd, sw::CompressionCodecType::Zlib } )
    {
        const sw::shared_ptr<sw::ICompressionCodec> pCodec = sw::CompressionCodecRegistrySubsystem::findCodec( type, &registry );
        SW_REQUIRE_NOT_NULL( pCodec.get() );
        sw::vector<uint8> listPacked( pCodec->compressBound( listSmall.size() ) );
        size_t            packedSize{ 0 };
        SW_REQUIRE_TRUE( pCodec->compress( listSmall.data(), listSmall.size(), listPacked.data(), listPacked.size(), packedSize, 1 ) );

        // 대상에 여유를 크게 둔 해제 바로 다음에 모자란 용량을 알려 주면 실패해야 한다
        sw::vector<uint8> listRoomy( listLarge.size() );
        sw::vector<uint8> listExact( listSmall.size() );
        size_t            restoredSize{ 0 };
        SW_REQUIRE_TRUE( pCodec->decompress( listPacked.data(), packedSize, listRoomy.data(), listRoomy.size(), restoredSize ) );
        SW_EXPECT_LOG( type == sw::CompressionCodecType::Zstd ? "ZstdCodec.ZstdDecompressionFailedSrc" : "Compression.ZlibInflateFailed" );
        SW_EXPECT_FALSE( pCodec->decompress( listPacked.data(), packedSize, listExact.data(), listExact.size() / 2, restoredSize ) );

        // 성공한 문맥을 돌려받아 딱 맞는 버퍼로 푼다
        SW_REQUIRE_TRUE( pCodec->decompress( listPacked.data(), packedSize, listRoomy.data(), listRoomy.size(), restoredSize ) );
        SW_REQUIRE_TRUE( pCodec->decompress( listPacked.data(), packedSize, listExact.data(), listExact.size(), restoredSize ) );
        SW_EXPECT_TRUE_MSG( restoredSize == listSmall.size() && listExact == listSmall, pCodec->getCodecName() );

        // 잘린 입력으로 실패한 뒤에도, 레벨을 바꾼 뒤에도, 같은 레벨로 다시 불러도 왕복한다
        SW_EXPECT_FALSE( pCodec->decompress( listPacked.data(), packedSize / 2, listExact.data(), listExact.size(), restoredSize ) );
        for ( int32 pass = 0; pass < 2; ++pass )
        {
            const CodecRoundTrip result = roundTrip( *pCodec, listLarge );
            SW_EXPECT_TRUE_MSG( result._bRoundTripOk, pCodec->getCodecName() );
        }
    }
}

/**
 * @brief [CompressionCodecTest] 새로 만든 레지스트리의 라이브러리 코덱을 스트림이 전부 집어 쓴다
 * @details 하나가 빠지면(클래스도 열거값도 있는데 레지스트리에 없으면) 스트림이 그 코덱을 요청할 때 실패한다.
 */
SW_TEST_CASE( CompressionCodecTest, ExternalCodecsAreReachableFromStream )
{
    const sw::CompressionCodecRegistrySubsystem registry; // 활성 슬롯 · 엔진의 레지스트리를 건드리지 않는다
    const sw::vector<uint8>          listOriginal = makeSampleBuffer( size_t{ 64 } * 1024 );
    for ( const sw::CompressionCodecType type : kArrExternalCodec )
    {
        SW_EXPECT_TRUE( sw::CompressionCodecRegistrySubsystem::findCodec( type, &registry ) != nullptr );

        sw::vector<uint8> listStream;
        SW_EXPECT_TRUE( sw::CompressionStream::compressBuffer( listOriginal.data(), listOriginal.size(), listStream, type, 0, &registry ) );
        SW_EXPECT_TRUE( listStream.size() < listOriginal.size() ); // 무압축으로 샜다면 줄지 않는다

        sw::vector<uint8> listRestored;
        SW_EXPECT_TRUE( sw::CompressionStream::decompressBuffer( listStream.data(), listStream.size(), listRestored, &registry ) );
        SW_REQUIRE_EQUAL( listOriginal.size(), listRestored.size() );
        SW_EXPECT_TRUE( sw::Memory::compare( listRestored.data(), listOriginal.data(), listOriginal.size() ) == 0 );
    }
}

/**
 * @brief [CompressionCodecTest] `Custom` 을 뺀 모든 열거자에 엔진 코덱이 하나씩 있고, 열거자가 아닌 바이트는 읽지 않는다
 * @details 열거자만 더하고 코덱 표(`ICompressionCodec.cpp`)의 줄을 빠뜨리면 진다. 목록은 리플렉션이 주므로 코덱을 더할 때 이 테스트는 고치지 않는다.
 */
SW_TEST_CASE( CompressionCodecTest, EveryDeclaredTypeHasAnEngineCodec )
{
    const sw::EnumInfo* const pInfo = sw::EnumNameCache::findEnumInfo<sw::CompressionCodecType>();
    SW_REQUIRE_NOT_NULL( pInfo );
    const sw::CompressionCodecRegistrySubsystem registry;
    for ( uint32 value = 0; value <= 0xFFu; ++value )
    {
        const bool               bDeclared = pInfo->getCStringByValue( static_cast<int64>( value ) ) != nullptr;
        sw::CompressionCodecType type      = sw::CompressionCodecType::None;
        SW_EXPECT_EQUAL( bDeclared, sw::CompressionCodecTypeInfo::tryFromByte( static_cast<uint8>( value ), type ) );
        if ( bDeclared == false )
            continue;
        SW_EXPECT_EQUAL( value, static_cast<uint32>( type ) );
        const sw::shared_ptr<sw::ICompressionCodec> pCodec = sw::CompressionCodecRegistrySubsystem::findCodec( type, &registry );
        SW_EXPECT_EQUAL( type != sw::CompressionCodecType::Custom, pCodec != nullptr );
        if ( pCodec != nullptr )
            SW_EXPECT_TRUE( pCodec->getCodecType() == type );
    }
}

SW_TEST_FILE_END()
