// Archive — 바이너리 스트림: 원시 · 수학 타입 왕복, 파일 저장 · 읽기, CRC32 체크섬과 변조 감지, 범위 밖 읽기 · 오류 표시, 섹션 · 서브 아카이브, VarInt · ZigZag 경계(nogpu).
// TLV · 문자열 풀 · 압축 · JSON/XML 임베딩 · 세이브 · 씬 문서 케이스는 손으로 만든 TypeInfo · GameFramework 타입 · 옛 임시 에셋 id 에 기대 아직 옮기지 않았다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/VarIntUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestArchive )

/**
 * @brief [ArchiveTest] 개수는 남은 바이트로 담을 수 있을 때만 읽히고, 실패하면 0 을 돌려주고 오류를 남긴다
 */
SW_TEST_CASE( ArchiveTest, ReadCountRefusesCountsThatDoNotFit )
{
    sw::Archive writer;
    writer << uint32{ 2 } << uint32{ 10 } << uint32{ 20 };
    {
        sw::Archive  reader( writer.getData(), writer.getSize() );
        const uint32 count = reader.readCount( sizeof( uint32 ) );
        SW_EXPECT_EQUAL( 2u, count );
        SW_EXPECT_TRUE( reader.isOk() );
    }
    {
        // 남은 바이트는 8 이다 — 원소가 5 바이트면 2 개를 담을 수 없다.
        sw::Archive reader( writer.getData(), writer.getSize() );
        SW_EXPECT_EQUAL( 0u, reader.readCount( 5 ) ); // 실패하면 0 이다 — 위조된 개수가 할당으로 가지 않는다
        SW_EXPECT_TRUE( reader.isError() );
    }
    {
        sw::Archive crafted;
        crafted << 0xFFFFFFFFu << uint32{ 1 };
        sw::Archive reader( crafted.getData(), crafted.getSize() );
        SW_EXPECT_EQUAL( 0u, reader.readCount( 8 ) );
        SW_EXPECT_TRUE( reader.isError() );
    }
}

/**
 * @brief [ArchiveTest] 잘린 아카이브의 값 읽기는 빈 값 · 0 을 돌려주고 실패가 끈적하게 남으며, 읽은 뒤에만 옮기는 자리(`StateIO::count`)는 대상을 건드리지 않는다
 */
SW_TEST_CASE( ArchiveTest, TruncatedValueReadsLeaveTargetsUntouched )
{
    sw::Archive writer;
    writer << uint32{ 10 };
    writer.writeBytes( "abc", 3 ); // 길이는 10 이라 적었지만 3 바이트뿐이다
    {
        sw::Archive reader( writer.getData(), writer.getSize() );
        SW_EXPECT_TRUE( reader.readString().empty() );
        SW_EXPECT_TRUE( reader.isError() );
        SW_EXPECT_EQUAL( 0ull, reader.readVarUint() ); // 실패 뒤의 읽기도 0 이다
        SW_EXPECT_TRUE( reader.isError() );
    }
    {
        sw::Archive reader( writer.getData(), 2 ); // 개수(uint32)마저 잘렸다
        sw::StateIO io( reader );
        uint32      count = 77;
        io.count( sizeof( uint32 ), count );
        SW_EXPECT_EQUAL( 77u, count );
        SW_EXPECT_TRUE( reader.isError() );
    }
    {
        sw::Archive pooled;
        pooled.saveStringPool();
        pooled.writeVarUint( 5000u ); // 풀에 없는 번호
        sw::Archive reader( pooled.getData(), pooled.getSize() );
        SW_REQUIRE_TRUE( reader.loadStringPool() );
        SW_EXPECT_TRUE( reader.readPooledString().empty() );
        SW_EXPECT_TRUE( reader.isError() );
    }
}

/**
 * @brief [ArchiveTest] 실수 묶음은 하나라도 유한하지 않으면 모두 0 이고 오류다
 */
SW_TEST_CASE( ArchiveTest, ReadFiniteFloatsRefusesNonFinite )
{
    sw::Archive writer;
    writer << uint32{ 0x3F800000u } << uint32{ 0x7FC00000u };
    sw::Archive reader( writer.getData(), writer.getSize() );
    float32     arrValue[2] = { 5.0f, 5.0f };
    reader.readFiniteFloats( arrValue, 2 );
    SW_EXPECT_TRUE( reader.isError() );
    SW_EXPECT_EQUAL( 0.0f, arrValue[0] ); // 반쯤 읽은 값을 남기지 않는다
    SW_EXPECT_EQUAL( 0.0f, arrValue[1] );
}

/**
 * @brief [ArchiveTest] bool 은 0 · 1 바이트만 받는다. 다른 바이트(손상 · 위조 세이브)는 false 와 오류다
 * @details 변이: 바이트를 `bool` 에 그대로 복사하면 2 가 정의 없는 `bool` 이 되고 오류도 없다.
 */
SW_TEST_CASE( ArchiveTest, BoolReadRefusesBytesOtherThanZeroAndOne )
{
    sw::Archive writer;
    writer << true << false << uint8{ 2 };
    sw::Archive reader( writer.getData(), writer.getSize() );
    bool        first  = false;
    bool        second = true;
    reader >> first >> second;
    SW_EXPECT_TRUE( first );
    SW_EXPECT_FALSE( second );
    SW_EXPECT_TRUE( reader.isOk() );
    bool craftedFlag = true;
    reader >> craftedFlag;
    SW_EXPECT_FALSE( craftedFlag );
    SW_EXPECT_TRUE( reader.isError() );
}

/**
 * @brief [ArchiveTest] uint32 길이 접두에 담기지 않는 섹션은 잘라 쓰지 않고 아무것도 쓰지 않은 채 오류다(길이와 본문이 어긋난 스트림을 만들지 않는다)
 */
SW_TEST_CASE( ArchiveTest, OversizedSectionIsNotTruncated )
{
    sw::Archive writer;
    writer.writeSection( nullptr, uint64{ 1 } << 32 ); // 잘라 쓰면 길이 0 으로 "성공" 할 크기
    SW_EXPECT_TRUE( writer.isError() );
    SW_EXPECT_EQUAL( 0ull, writer.getSize() );
}

/**
 * @brief [ArchiveTest] Archive 바이너리 기본 타입 직렬화/역직렬화
 */
SW_TEST_CASE( ArchiveTest, MemoryArchiveBinarySerialization )
{
    sw::Archive arch;

    int32   intValue   = 42;
    float32 floatValue = 3.14159f;

    arch << intValue << floatValue;
    arch.setReadModeAndResetPosition( true );

    int32   readInt{ 0 };
    float32 readFloat{ 0.0f };

    arch >> readInt >> readFloat;

    SW_EXPECT_EQUAL( 42, readInt );
    SW_EXPECT_NEAR( 3.14159f, readFloat, 1e-4 );
}

/**
 * @brief [ArchiveTest] 모든 원시 자료형(bool, u8~u64, i8~i64, f32, f64, string) 직렬화 라운드트립
 */
SW_TEST_CASE( ArchiveTest, ArchiveAllPrimitiveTypesStreaming )
{
    sw::Archive writeArch;

    const bool       inBool        = true;
    const uint8      inU8          = 0xEFu;
    const uint16     inU16         = 0xBEEFu;
    const uint32     inU32         = 0xDEADBEEFu;
    const uint64     inU64         = 0x0123456789ABCDEFull;
    const int8       inI8          = -120;
    const int16      inI16         = -32000;
    const int32      inI32         = -12345678;
    const int64      inI64         = -987654321012345ll;
    const float32    inF32         = -123.456f;
    const float64    inF64         = 9876543.2109876;
    const sw::string inStringEmpty = "";
    const sw::string inStringText  = "SW_Engine_Archive_Stream_Test_12345";

    writeArch << inBool << inU8 << inU16 << inU32 << inU64;
    writeArch << inI8 << inI16 << inI32 << inI64;
    writeArch << inF32 << inF64;
    writeArch << sw::string_view( inStringEmpty ) << sw::string_view( inStringText );

    sw::vector<uint8> rawBytes;
    writeArch.writeData( rawBytes );
    SW_EXPECT_FALSE( rawBytes.empty() );

    sw::Archive readArch( rawBytes.data(), rawBytes.size() );
    SW_EXPECT_TRUE( readArch.isReadMode() );
    SW_EXPECT_EQUAL( static_cast<uint64>( rawBytes.size() ), readArch.getSize() );
    SW_EXPECT_EQUAL( 0ull, readArch.getOffset() );

    bool       outBool{ false };
    uint8      outU8{ 0 };
    uint16     outU16{ 0 };
    uint32     outU32{ 0 };
    uint64     outU64{ 0 };
    int8       outI8{ 0 };
    int16      outI16{ 0 };
    int32      outI32{ 0 };
    int64      outI64{ 0 };
    float32    outF32{ 0.0f };
    float64    outF64{ 0.0 };
    sw::string outStringEmpty{ "dummy" };
    sw::string outStringText;

    readArch >> outBool >> outU8 >> outU16 >> outU32 >> outU64;
    readArch >> outI8 >> outI16 >> outI32 >> outI64;
    readArch >> outF32 >> outF64;
    readArch >> outStringEmpty >> outStringText;

    SW_EXPECT_EQUAL( inBool, outBool );
    SW_EXPECT_EQUAL( inU8, outU8 );
    SW_EXPECT_EQUAL( inU16, outU16 );
    SW_EXPECT_EQUAL( inU32, outU32 );
    SW_EXPECT_EQUAL( inU64, outU64 );
    SW_EXPECT_EQUAL( inI8, outI8 );
    SW_EXPECT_EQUAL( inI16, outI16 );
    SW_EXPECT_EQUAL( inI32, outI32 );
    SW_EXPECT_EQUAL( inI64, outI64 );
    SW_EXPECT_NEAR( inF32, outF32, 1e-4 );
    SW_EXPECT_NEAR( inF64, outF64, 1e-6 );
    SW_EXPECT_TRUE( outStringEmpty.empty() );
    SW_EXPECT_EQUAL( inStringText, outStringText );
    SW_EXPECT_EQUAL( readArch.getSize(), readArch.getOffset() );
}

/**
 * @brief [ArchiveTest] 수학 벡터/행렬(float2, float3, float4, float4x4) 직렬화 검증
 */
SW_TEST_CASE( ArchiveTest, ArchiveMathTypesStreaming )
{
    sw::Archive writeArch;

    const sw::float2   inV2{ 1.5f, -2.5f };
    const sw::float3   inV3{ 10.0f, 20.0f, 30.0f };
    const sw::float4   inV4{ 0.1f, 0.2f, 0.3f, 0.4f };
    const sw::float4x4 inM4{
        1.0f, 2.0f, 3.0f, 4.0f,
        5.0f, 6.0f, 7.0f, 8.0f,
        9.0f, 10.0f, 11.0f, 12.0f,
        13.0f, 14.0f, 15.0f, 16.0f };

    writeArch << inV2 << inV3 << inV4 << inM4;

    sw::Archive readArch( writeArch.getData(), writeArch.getSize() );

    sw::float2   outV2{};
    sw::float3   outV3{};
    sw::float4   outV4{};
    sw::float4x4 outM4{};

    readArch >> outV2 >> outV3 >> outV4 >> outM4;

    SW_EXPECT_NEAR( inV2._x, outV2._x, 1e-5 );
    SW_EXPECT_NEAR( inV2._y, outV2._y, 1e-5 );

    SW_EXPECT_NEAR( inV3._x, outV3._x, 1e-5 );
    SW_EXPECT_NEAR( inV3._y, outV3._y, 1e-5 );
    SW_EXPECT_NEAR( inV3._z, outV3._z, 1e-5 );

    SW_EXPECT_NEAR( inV4._x, outV4._x, 1e-5 );
    SW_EXPECT_NEAR( inV4._y, outV4._y, 1e-5 );
    SW_EXPECT_NEAR( inV4._z, outV4._z, 1e-5 );
    SW_EXPECT_NEAR( inV4._w, outV4._w, 1e-5 );

    SW_EXPECT_NEAR( inM4._11, outM4._11, 1e-5 );
    SW_EXPECT_NEAR( inM4._12, outM4._12, 1e-5 );
    SW_EXPECT_NEAR( inM4._13, outM4._13, 1e-5 );
    SW_EXPECT_NEAR( inM4._14, outM4._14, 1e-5 );
    SW_EXPECT_NEAR( inM4._21, outM4._21, 1e-5 );
    SW_EXPECT_NEAR( inM4._22, outM4._22, 1e-5 );
    SW_EXPECT_NEAR( inM4._23, outM4._23, 1e-5 );
    SW_EXPECT_NEAR( inM4._24, outM4._24, 1e-5 );
    SW_EXPECT_NEAR( inM4._31, outM4._31, 1e-5 );
    SW_EXPECT_NEAR( inM4._32, outM4._32, 1e-5 );
    SW_EXPECT_NEAR( inM4._33, outM4._33, 1e-5 );
    SW_EXPECT_NEAR( inM4._34, outM4._34, 1e-5 );
    SW_EXPECT_NEAR( inM4._41, outM4._41, 1e-5 );
    SW_EXPECT_NEAR( inM4._42, outM4._42, 1e-5 );
    SW_EXPECT_NEAR( inM4._43, outM4._43, 1e-5 );
    SW_EXPECT_NEAR( inM4._44, outM4._44, 1e-5 );
}

/**
 * @brief [ArchiveTest] 디스크 파일 저장/로드(saveToFile 및 Archive(file, true)) 라운드트립
 */
SW_TEST_CASE( ArchiveTest, ArchiveFileIORoundTrip )
{
    const sw::AbsolutePath tempFilePath = sw::test::makeScratchPath( "test_archive_io.bin" );

    sw::Archive writeArch;
    writeArch << 0x12345678u;
    writeArch << sw::string( "TempArchiveFilePayload" );
    writeArch << -999.5f;

    SW_REQUIRE_TRUE( writeArch.saveToFile( tempFilePath ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( tempFilePath ) );

    sw::Archive readArch( tempFilePath, true );
    SW_EXPECT_TRUE( readArch.isReadMode() );
    SW_EXPECT_TRUE( readArch.getSize() > 0 );

    uint32     outMagic{ 0 };
    sw::string outText;
    float32    outValue{ 0.0f };

    readArch >> outMagic >> outText >> outValue;

    SW_EXPECT_EQUAL( 0x12345678u, outMagic );
    SW_EXPECT_EQUAL( sw::string( "TempArchiveFilePayload" ), outText );
    SW_EXPECT_NEAR( -999.5f, outValue, 1e-4 );
}

/**
 * @brief [ArchiveTest] CRC32 체크섬 계산 및 데이터 변조(Corruption) 감지 검증
 */
SW_TEST_CASE( ArchiveTest, ArchiveChecksumAndCorruptionDetection )
{
    sw::Archive writeArch;
    writeArch << sw::string( "SafeSecurePayloadData" );
    writeArch << 424242;

    const uint32 crc = writeArch.computeChecksum();
    SW_EXPECT_TRUE( crc != 0 );

    writeArch.writeChecksum();
    SW_EXPECT_TRUE( writeArch.validateChecksum() );

    // 1) 정상 역직렬화
    sw::vector<uint8> buffer;
    writeArch.writeData( buffer );

    sw::Archive normalArch( buffer.data(), buffer.size() );
    SW_EXPECT_TRUE( normalArch.validateChecksum() );

    // 2) 바이트 변조 시뮬레이션
    buffer[4] ^= 0xFF; // 페이로드 내부 1바이트 반전
    const uint32 tamperedCRC = sw::Hash::compute<sw::HashAlgorithm::CRC32>( buffer.data(), buffer.size() - sizeof( uint32 ) );
    SW_EXPECT_TRUE( crc != tamperedCRC );
}

/**
 * @brief [ArchiveTest] 읽기 범위 초과(Out of Bounds) 및 에러 경계 검증
 */
SW_TEST_CASE( ArchiveTest, ArchiveBoundaryAndErrorHandling )
{
    sw::Archive emptyArch;
    emptyArch.setReadModeAndResetPosition( true );

    int32      value{ 0 };
    const bool bReadOk = emptyArch.readBytes( &value, sizeof( int32 ) );
    SW_EXPECT_FALSE( bReadOk );

    sw::Archive smallArch;
    smallArch << static_cast<uint8>( 7 );
    smallArch.setReadModeAndResetPosition( true );

    uint32     largeValue{ 0 };
    const bool bLargeReadOk = smallArch.readBytes( &largeValue, sizeof( uint32 ) );
    SW_EXPECT_FALSE( bLargeReadOk );
}

/**
 * @brief [ArchiveTest] Archive 에러 추적 및 안전성 헬퍼 (isOk, isError, hasBytesAvailable, getRemainingBytes)
 */
SW_TEST_CASE( ArchiveTest, ArchiveErrorTrackingAndSafetyHelpers )
{
    sw::Archive writeArch;
    SW_EXPECT_TRUE( writeArch.isOk() );
    SW_EXPECT_FALSE( writeArch.isError() );
    SW_EXPECT_TRUE( static_cast<bool>( writeArch ) );

    writeArch << 12345 << sw::string( "Hello" );
    SW_EXPECT_TRUE( writeArch.isOk() );

    sw::Archive readArch( writeArch.getData(), writeArch.getSize() );
    SW_EXPECT_TRUE( readArch.isOk() );
    SW_EXPECT_EQUAL( writeArch.getSize(), readArch.getRemainingBytes() );
    SW_EXPECT_TRUE( readArch.hasBytesAvailable( sizeof( int32 ) ) );

    int32 value{ 0 };
    readArch >> value;
    SW_EXPECT_EQUAL( 12345, value );
    SW_EXPECT_TRUE( readArch.isOk() );

    // 남은 크기를 초과하는 데이터 읽기 시도 시 에러 플래그 설정 검증
    uint64 tooBig = 0;
    SW_EXPECT_FALSE( readArch.readBytes( &tooBig, 999999 ) );
    SW_EXPECT_TRUE( readArch.isError() );
    SW_EXPECT_FALSE( readArch.isOk() );
    SW_EXPECT_FALSE( static_cast<bool>( readArch ) );

    readArch.clearError();
    SW_EXPECT_TRUE( readArch.isOk() );
}

/**
 * @brief [ArchiveTest] Archive 섹션 및 서브 아카이브 분할 슬라이싱 검증
 */
SW_TEST_CASE( ArchiveTest, ArchiveSubArchiveAndSectionSlice )
{
    sw::Archive writeArch;

    // 1) 섹션 기록 (크기 접두사 + 페이로드)
    const sw::string sectionA = "HeaderSection_01";
    const sw::string sectionB = "PayloadBodySection_02_With_More_Data";

    writeArch.writeSection( sectionA.data(), sectionA.size() );
    writeArch.writeSection( nullptr, 0 ); // 빈 섹션
    writeArch.writeSection( sectionB.data(), sectionB.size() );

    sw::Archive readArch( writeArch.getData(), writeArch.getSize() );

    sw::vector<uint8> outSecA;
    SW_EXPECT_TRUE( readArch.readSection( outSecA ) );
    SW_EXPECT_EQUAL( sectionA.size(), outSecA.size() );
    SW_EXPECT_EQUAL( sectionA, sw::string( reinterpret_cast<const utf8*>( outSecA.data() ), outSecA.size() ) );

    sw::vector<uint8> outSecEmpty;
    SW_EXPECT_TRUE( readArch.readSection( outSecEmpty ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( outSecEmpty.size() ) );

    sw::vector<uint8> outSecB;
    SW_EXPECT_TRUE( readArch.readSection( outSecB ) );
    SW_EXPECT_EQUAL( sectionB.size(), outSecB.size() );
    SW_EXPECT_EQUAL( sectionB, sw::string( reinterpret_cast<const utf8*>( outSecB.data() ), outSecB.size() ) );

    // 2) 서브 아카이브 분할 검증
    sw::Archive packetArch;
    packetArch << 100 << 200 << 300;

    sw::Archive streamArch( packetArch.getData(), packetArch.getSize() );
    sw::Archive sub = streamArch.readSubArchive( sizeof( int32 ) * 2 );
    SW_EXPECT_TRUE( sub.isOk() );
    SW_EXPECT_EQUAL( sizeof( int32 ) * 2, sub.getSize() );

    int32 a{ 0 };
    int32 b{ 0 };
    sub >> a >> b;
    SW_EXPECT_EQUAL( 100, a );
    SW_EXPECT_EQUAL( 200, b );

    int32 c{ 0 };
    streamArch >> c;
    SW_EXPECT_EQUAL( 300, c );
}

/**
 * @brief [ArchiveTest] 결함: 기본 복사가 자기 버퍼를 가리키는 데이터 포인터를 그대로 베껴, 사본이 원본 버퍼를 읽었다(원본이 사라지면 매달림).
 *        복사는 컴파일에서 막히고, 이동 · 읽기 뷰 · 빌린 바이트에 쓰기 뒤에도 자기 바이트를 읽는지 검증
 */
SW_TEST_CASE( ArchiveTest, MoveAndReadViewReadOwnBytes )
{
    static_assert( std::is_copy_constructible_v<sw::Archive> == false && std::is_copy_assignable_v<sw::Archive> == false );

    sw::Archive moved;
    {
        sw::Archive owner;
        owner << int32{ 7 } << int32{ 8 };
        owner.setReadModeAndResetPosition( true );
        int32 first{ 0 };
        owner >> first;
        moved = std::move( owner );
        owner << int32{ 99 }; // 옮긴 뒤 원본에 쓰거나 원본이 사라져도 옮긴 쪽은 제 바이트를 읽는다
    }
    int32 second{ 0 };
    moved >> second;
    SW_EXPECT_EQUAL( 8, second );
    SW_EXPECT_TRUE( moved.isOk() );

    sw::Archive view = moved.createReadView();
    SW_EXPECT_EQUAL( moved.getOffset(), view.getOffset() );
    SW_EXPECT_TRUE( view.getData() == moved.getData() );
    (void)view.setOffset( 0 );
    int32 fromView{ 0 };
    view >> fromView;
    SW_EXPECT_EQUAL( 7, fromView );

    // 빌린 바이트에 쓰면 자기 버퍼로 옮긴 뒤 붙인다. 빌린 바이트를 잃지 않는다.
    sw::Archive borrowed( moved.getData(), moved.getSize() );
    borrowed << int32{ 9 };
    SW_EXPECT_TRUE( borrowed.getData() != moved.getData() );
    SW_EXPECT_EQUAL( moved.getSize() + sizeof( int32 ), borrowed.getSize() );
    int32 x{ 0 };
    int32 y{ 0 };
    int32 z{ 0 };
    borrowed >> x >> y >> z;
    SW_EXPECT_EQUAL( 7, x );
    SW_EXPECT_EQUAL( 8, y );
    SW_EXPECT_EQUAL( 9, z );
}

/**
 * @brief [ArchiveTest] 비밀 아카이브(`makeSecret`)는 버퍼를 직접 늘리므로, 같은 쓰기가 보통 아카이브와 같은 바이트를 내는지 본다(가변 정수로 여러 번 늘기 · 이동 대입 · 다시 쓰기)
 * @details 놓은 블록이 지워졌는지는 해제된 메모리를 읽어야 해 테스트하지 않는다.
 */
SW_TEST_CASE( ArchiveTest, SecretArchiveWritesSameBytes )
{
    const auto writeSample = []( sw::Archive& arch )
    {
        arch << uint32{ 7 } << sw::string_view( "password-hash" );
        for ( uint64 value = 0; value < 200; ++value )
        {
            arch.writeVarUint( value * 1000003u ); // 여러 번 늘게 한다
        }
        arch.writeVarInt( -5 );
    };
    sw::Archive plain;
    writeSample( plain );
    sw::Archive secret = sw::Archive::makeSecret();
    writeSample( secret );
    SW_REQUIRE_EQUAL( plain.getSize(), secret.getSize() );
    SW_EXPECT_TRUE( sw::Memory::compare( plain.getData(), secret.getData(), static_cast<size_t>( plain.getSize() ) ) == 0 );

    sw::Archive target = sw::Archive::makeSecret();
    target << uint32{ 1 };
    target = std::move( secret ); // 받는 쪽의 옛 바이트는 지우고 놓는다
    SW_REQUIRE_EQUAL( plain.getSize(), target.getSize() );
    SW_EXPECT_TRUE( sw::Memory::compare( plain.getData(), target.getData(), static_cast<size_t>( plain.getSize() ) ) == 0 );

    target.resetForWrite();
    SW_EXPECT_EQUAL( 0ull, target.getSize() );
    target << uint32{ 9 };
    sw::Archive reader( target.getData(), target.getSize() );
    uint32      value{ 0 };
    reader >> value;
    SW_EXPECT_EQUAL( 9u, value );
}

/**
 * @brief [ArchiveTest] 가변 길이 정수(VarInt / ZigZag) 경계값 및 압축율 전수 검증
 */
SW_TEST_CASE( ArchiveTest, VarIntAndZigZagBoundaryEncoding )
{
    sw::Archive writeArch;

    // 1) VarUInt 경계값
    const uint64 u0       = 0;
    const uint64 u1       = 1;
    const uint64 u127     = 127;
    const uint64 u128     = 128;
    const uint64 u16383   = 16383;
    const uint64 u16384   = 16384;
    const uint64 u32Max   = 0xFFFFFFFFull;
    const uint64 u64Large = 0x123456789ABCDEFull;
    const uint64 u64Max   = 0xFFFFFFFFFFFFFFFFull;

    writeArch.writeVarUint( u0 );
    writeArch.writeVarUint( u1 );
    writeArch.writeVarUint( u127 );
    writeArch.writeVarUint( u128 );
    writeArch.writeVarUint( u16383 );
    writeArch.writeVarUint( u16384 );
    writeArch.writeVarUint( u32Max );
    writeArch.writeVarUint( u64Large );
    writeArch.writeVarUint( u64Max );

    // 2) VarInt (ZigZag) 경계값 (음수 포함)
    const int64 i0           = 0;
    const int64 iNeg1        = -1;
    const int64 iNeg2        = -2;
    const int64 i63          = 63;
    const int64 iNeg64       = -64;
    const int64 iNeg128      = -128;
    const int64 iNeg32768    = -32768;
    const int64 iNeg2Billion = -2147483648ll;
    const int64 iNegLarge    = -9223372036854775807ll;

    writeArch.writeVarInt( i0 );
    writeArch.writeVarInt( iNeg1 );
    writeArch.writeVarInt( iNeg2 );
    writeArch.writeVarInt( i63 );
    writeArch.writeVarInt( iNeg64 );
    writeArch.writeVarInt( iNeg128 );
    writeArch.writeVarInt( iNeg32768 );
    writeArch.writeVarInt( iNeg2Billion );
    writeArch.writeVarInt( iNegLarge );

    // 3) 개별 바이트 수 검증
    sw::vector<uint8> testBuffer;
    testBuffer.clear();
    SW_EXPECT_EQUAL( 1ULL, sw::VarIntUtil::encodeVarUint64( 0, testBuffer ) );
    testBuffer.clear();
    SW_EXPECT_EQUAL( 1ULL, sw::VarIntUtil::encodeVarUint64( 127, testBuffer ) );
    testBuffer.clear();
    SW_EXPECT_EQUAL( 2ULL, sw::VarIntUtil::encodeVarUint64( 128, testBuffer ) );
    testBuffer.clear();
    SW_EXPECT_EQUAL( 2ULL, sw::VarIntUtil::encodeVarUint64( 16383, testBuffer ) );
    testBuffer.clear();
    SW_EXPECT_EQUAL( 3ULL, sw::VarIntUtil::encodeVarUint64( 16384, testBuffer ) );
    testBuffer.clear();
    SW_EXPECT_EQUAL( 1ULL, sw::VarIntUtil::encodeVarInt64( -1, testBuffer ) ); // ZigZag(-1) = 1 (1 byte!)

    // 4) 스트림 역직렬화 전수 일치 검증
    sw::Archive readArch( writeArch.getData(), writeArch.getSize() );

    uint64 outU0 = 99, outU1 = 99, outU127 = 99, outU128 = 99, outU16383 = 99, outU16384 = 99, outU32Max = 99, outU64Large = 99, outU64Max = 99;
    outU0       = readArch.readVarUint();
    outU1       = readArch.readVarUint();
    outU127     = readArch.readVarUint();
    outU128     = readArch.readVarUint();
    outU16383   = readArch.readVarUint();
    outU16384   = readArch.readVarUint();
    outU32Max   = readArch.readVarUint();
    outU64Large = readArch.readVarUint();
    outU64Max   = readArch.readVarUint();
    SW_EXPECT_FALSE( readArch.isError() );

    SW_EXPECT_EQUAL( u0, outU0 );
    SW_EXPECT_EQUAL( u1, outU1 );
    SW_EXPECT_EQUAL( u127, outU127 );
    SW_EXPECT_EQUAL( u128, outU128 );
    SW_EXPECT_EQUAL( u16383, outU16383 );
    SW_EXPECT_EQUAL( u16384, outU16384 );
    SW_EXPECT_EQUAL( u32Max, outU32Max );
    SW_EXPECT_EQUAL( u64Large, outU64Large );
    SW_EXPECT_EQUAL( u64Max, outU64Max );

    int64 outI0 = 99, outINeg1 = 99, outINeg2 = 99, outI63 = 99, outINeg64 = 99, outINeg128 = 99, outINeg32768 = 99, outINeg2Billion = 99, outINegLarge = 99;
    outI0           = readArch.readVarInt();
    outINeg1        = readArch.readVarInt();
    outINeg2        = readArch.readVarInt();
    outI63          = readArch.readVarInt();
    outINeg64       = readArch.readVarInt();
    outINeg128      = readArch.readVarInt();
    outINeg32768    = readArch.readVarInt();
    outINeg2Billion = readArch.readVarInt();
    outINegLarge    = readArch.readVarInt();
    SW_EXPECT_FALSE( readArch.isError() );

    SW_EXPECT_EQUAL( i0, outI0 );
    SW_EXPECT_EQUAL( iNeg1, outINeg1 );
    SW_EXPECT_EQUAL( iNeg2, outINeg2 );
    SW_EXPECT_EQUAL( i63, outI63 );
    SW_EXPECT_EQUAL( iNeg64, outINeg64 );
    SW_EXPECT_EQUAL( iNeg128, outINeg128 );
    SW_EXPECT_EQUAL( iNeg32768, outINeg32768 );
    SW_EXPECT_EQUAL( iNeg2Billion, outINeg2Billion );
    SW_EXPECT_EQUAL( iNegLarge, outINegLarge );
}

// 결함: 세이브 · 스냅숏의 NaN · 무한대를 그대로 읽어 키트마다 손으로 검사했고 빠뜨린 칸이 남았다 - 읽기 입구가 거절한다.
SW_TEST_CASE( ArchiveTest, NonFiniteFloatsAreRefused )
{
    const float32 nan      = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinite = std::numeric_limits<float32>::infinity();

    const auto refuses = []( auto written, auto read )
    {
        sw::Archive archive;
        archive << written;
        sw::Archive reading( archive.getData(), archive.getSize() );
        reading >> read;
        return reading.isError() && read == decltype( read ){};
    };
    SW_EXPECT_TRUE( refuses( nan, 1.0f ) );
    SW_EXPECT_TRUE( refuses( -infinite, 1.0f ) );
    SW_EXPECT_TRUE( refuses( std::numeric_limits<float64>::quiet_NaN(), 1.0 ) );
    SW_EXPECT_TRUE( refuses( sw::float2{ 1.0f, nan }, sw::float2{} ) );
    SW_EXPECT_TRUE( refuses( sw::float3{ 1.0f, 2.0f, infinite }, sw::float3{} ) );
    SW_EXPECT_TRUE( refuses( sw::float4{ nan, 2.0f, 3.0f, 4.0f }, sw::float4{} ) );

    // 오류는 끈적이다 - 뒤의 멀쩡한 값을 읽어도 풀리지 않는다.
    sw::Archive archive;
    archive << nan << 7.0f;
    sw::Archive reading( archive.getData(), archive.getSize() );
    float32     first  = 1.0f;
    float32     second = 0.0f;
    reading >> first >> second;
    SW_EXPECT_TRUE( reading.isError() );
}

// 유한한 값은 경계까지 그대로 읽는다.
SW_TEST_CASE( ArchiveTest, FiniteFloatsRoundTrip )
{
    sw::Archive archive;
    archive << std::numeric_limits<float32>::max() << std::numeric_limits<float32>::denorm_min() << -0.0f << sw::float3{ 1.0f, -2.0f, 3.0f };
    sw::Archive reading( archive.getData(), archive.getSize() );
    float32     largest = 0.0f;
    float32     tiny    = 0.0f;
    float32     zero    = 1.0f;
    sw::float3  vector{};
    reading >> largest >> tiny >> zero >> vector;
    SW_EXPECT_TRUE( reading.isOk() );
    SW_EXPECT_EQUAL( largest, std::numeric_limits<float32>::max() );
    SW_EXPECT_EQUAL( tiny, std::numeric_limits<float32>::denorm_min() );
    SW_EXPECT_EQUAL( vector._y, -2.0f );
}

/**
 * @brief [ArchiveTest] 풀 문자열은 풀 표를 함께 실어야 다른 아카이브가 읽는다 — 표를 먼저 싣고(`saveStringPool`) 번호를 쓰면, 읽는 쪽은 표를 읽은 뒤(`loadStringPool`) 번호로 같은 글을 얻는다
 * @details 같은 글은 표에 한 번만 든다(번호만 되풀이된다). 표가 잘린 아카이브는 읽기가 false 이고 오류 상태로 남는다.
 */
SW_TEST_CASE( ArchiveTest, PooledStringsReadBackThroughASavedPool )
{
    sw::Archive writeArch;
    (void)writeArch.getStringPool().internString( "knight" );
    (void)writeArch.getStringPool().internString( "rogue" );
    (void)writeArch.getStringPool().internString( "knight" );
    SW_REQUIRE_EQUAL( size_t{ 2 }, writeArch.getStringPool().getDynamicCount() );
    writeArch.saveStringPool();
    const uint64 poolBytes = writeArch.getSize();
    writeArch.writePooledString( "knight" );
    writeArch.writePooledString( "rogue" );
    writeArch.writePooledString( "knight" );

    sw::Archive readArch( writeArch.getData(), writeArch.getSize() );
    SW_REQUIRE_TRUE( readArch.loadStringPool() );
    SW_EXPECT_EQUAL( size_t{ 2 }, readArch.getStringPool().getDynamicCount() );
    const sw::string first  = readArch.readPooledString();
    const sw::string second = readArch.readPooledString();
    const sw::string third  = readArch.readPooledString();
    SW_REQUIRE_FALSE( readArch.isError() );
    SW_EXPECT_EQUAL( sw::string( "knight" ), first );
    SW_EXPECT_EQUAL( sw::string( "rogue" ), second );
    SW_EXPECT_EQUAL( sw::string( "knight" ), third );

    SW_REQUIRE_TRUE( poolBytes > 1 );
    sw::Archive truncated( writeArch.getData(), poolBytes - 1 );
    SW_EXPECT_FALSE( truncated.loadStringPool() );
    SW_EXPECT_TRUE( truncated.isError() );
}

/**
 * @brief [ArchiveTest] `resetForWrite` 뒤에 쓴 바이트는 새 아카이브에 쓴 바이트와 같다. 앞서 쓴 바이트 · 읽기 모드 · 오류 · 풀 문자열이 남지 않는다(상태 해시가 기대는 성질)
 */
SW_TEST_CASE( ArchiveTest, ResetForWriteMatchesFreshArchive )
{
    const auto writeSample = []( sw::Archive& arch )
    {
        arch << uint32{ 7 } << sw::string_view( "knight" );
        arch.writePooledString( "rogue" );
        arch.writePooledString( "rogue" );
        arch.writeVarUint( uint64{ 300 } );
    };
    sw::Archive fresh;
    writeSample( fresh );

    sw::Archive reused;
    writeSample( reused );
    reused.writePooledString( "bard" ); // 다음 쓰기에 남으면 풀 번호가 갈린다
    reused.setReadModeAndResetPosition( true );
    reused.setError();
    reused.resetForWrite();
    SW_EXPECT_EQUAL( uint64{ 0 }, reused.getSize() );
    SW_EXPECT_TRUE( reused.getStringPool().empty() );
    SW_EXPECT_FALSE( reused.isReadMode() );
    SW_EXPECT_TRUE( reused.isOk() );
    writeSample( reused );

    sw::vector<uint8> freshBytes;
    sw::vector<uint8> reusedBytes;
    fresh.writeData( freshBytes );
    reused.writeData( reusedBytes );
    SW_EXPECT_TRUE( freshBytes == reusedBytes );
    SW_EXPECT_EQUAL( fresh.getStringPool().getDynamicCount(), reused.getStringPool().getDynamicCount() );
}

/**
 * @brief [ArchiveBenchTest] 작은 상태(정수 몇 개 · 글 하나)를 쓰고 해시하는 비용을 새 아카이브와 `resetForWrite` 로 다시 쓰는 아카이브로 잽니다. 게임 모드 상태 해시(`GameModeComponent::foldStateHash`)의 틱마다 비용이다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=ArchiveBenchTest.*` 5 번, 중앙값. 값은 쓰기 1000 번의 ns 다.
 */
SW_TEST_CASE( ArchiveBenchTest, SmallStateWriteCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = sw::Duration::fromSeconds( 600 ) )
{
    static constexpr uint32 kRepeatCount = 100000;
    const auto              writeState   = []( sw::Archive& arch, uint32 round )
    {
        arch << round << uint32{ 3 } << 1.5f << sw::string_view( "Playing" );
    };
    uint64 checksum = 0;

    const sw::Stopwatch freshWatch;
    for ( uint32 round = 0; round < kRepeatCount; ++round )
    {
        sw::Archive arch;
        writeState( arch, round );
        checksum += sw::Hasher{}.add( arch.getData(), static_cast<size_t>( arch.getSize() ) ).finish();
    }
    const int64 freshNanos = freshWatch.getElapsed().toNanoseconds();

    sw::Archive         reused;
    const sw::Stopwatch reuseWatch;
    for ( uint32 round = 0; round < kRepeatCount; ++round )
    {
        reused.resetForWrite();
        writeState( reused, round );
        checksum += sw::Hasher{}.add( reused.getData(), static_cast<size_t>( reused.getSize() ) ).finish();
    }
    const int64 reuseNanos = reuseWatch.getElapsed().toNanoseconds();

    SW_LOG_INFO_ID( "ArchiveBenchTest.SmallStateWriteCost", "small state write: fresh Archive %# / resetForWrite %# ns per 1000 (checksum %#)", freshNanos * 1000 / kRepeatCount,
                    reuseNanos * 1000 / kRepeatCount, checksum );
    SW_EXPECT_TRUE( checksum != 0 );
}

SW_TEST_FILE_END()
