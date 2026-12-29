#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUPixelInspectorSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUMessageChannel )

using namespace sw;

namespace
{
    /** @struct GPUMessageRecordTestAccess @brief `GPUMessageRecord` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUMessageRecordTestAccess
    {
        static constexpr const utf8* kIsPixel = "isPixel";

        static bool isPixel( const GPUMessageRecord& self ) { return test::ReflectedMethod<bool()>::call( self, kIsPixel ); }
    };

    struct GPUMessageTestUtil
    {
        /** @brief 링 사본에서 순번 @p sequence 의 칸에 기록 하나를 셰이더처럼 적습니다(gpu_message.hlsli `GPUMessage::write`). */
        static void writeRecord( vector<uint32>& listWord, uint32 sequence, uint32 id, uint32 x, uint32 y, uint32 argument0 )
        {
            const uint32 base                            = GPUMessageRingRead::kRecordBase + ( sequence % SW_GPU_MESSAGE_RING_CAPACITY ) * SW_GPU_MESSAGE_RECORD_UINTS;
            listWord[base + SW_GPU_MESSAGE_RECORD_ID]       = id;
            listWord[base + SW_GPU_MESSAGE_RECORD_X]        = x;
            listWord[base + SW_GPU_MESSAGE_RECORD_Y]        = y;
            listWord[base + SW_GPU_MESSAGE_RECORD_ARGUMENT0]     = argument0;
            listWord[base + SW_GPU_MESSAGE_RECORD_SEQUENCE] = sequence + 1u;
        }
    };
} // namespace

/**
 * @brief [GPUMessageTest] 링 읽기는 지난 카운터 뒤의 기록만 순번 순서로 꺼내고, 쓰다 만 칸은 버려진 수로 센다
 */
SW_TEST_CASE( GPUMessageTest, RingReadsNewRecordsInOrder )
{
    vector<uint32> listWord( SW_GPU_MESSAGE_BUFFER_UINTS, 0u );
    GPUMessageTestUtil::writeRecord( listWord, 0, 1000u, 10u, 20u, BitUtil::floatToBits( 0.5f ) );
    GPUMessageTestUtil::writeRecord( listWord, 1, 5u, 37u, SW_GPU_MESSAGE_NO_COORD, 9u );
    listWord[SW_GPU_MESSAGE_HEADER_COUNTER] = 3u; // 순번 2 는 쓰다 만 칸(순번 + 1 이 0)이다

    const GPUMessageRingRead first = GPUMessageRingRead::read( listWord.data(), static_cast<uint32>( listWord.size() ), 0u );
    SW_EXPECT_EQUAL( 3u, first._counter );
    SW_EXPECT_EQUAL( 1u, first._dropped );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( first._listRecord.size() ) );
    SW_EXPECT_EQUAL( 1000u, first._listRecord[0]._id );
    SW_EXPECT_TRUE( GPUMessageRecordTestAccess::isPixel( first._listRecord[0] ) );
    SW_EXPECT_EQUAL( 20u, first._listRecord[0]._y );
    SW_EXPECT_EQUAL( 5u, first._listRecord[1]._id );
    SW_EXPECT_FALSE( GPUMessageRecordTestAccess::isPixel( first._listRecord[1] ) );
    SW_EXPECT_EQUAL( 37u, first._listRecord[1]._x );

    // 같은 카운터를 다시 읽으면 새 기록이 없다.
    const GPUMessageRingRead again = GPUMessageRingRead::read( listWord.data(), static_cast<uint32>( listWord.size() ), first._counter );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( again._listRecord.size() ) );
    SW_EXPECT_EQUAL( 0u, again._dropped );

    // 사본이 링보다 작으면 아무것도 꺼내지 않고 카운터를 그대로 둔다.
    const GPUMessageRingRead small = GPUMessageRingRead::read( listWord.data(), 8u, 0u );
    SW_EXPECT_EQUAL( 0u, small._counter );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( small._listRecord.size() ) );
}

/**
 * @brief [GPUMessageTest] 기록의 y 칸 표지가 스레드 · 정점 · 프리미티브 기록을 픽셀 기록과 가른다
 * @details 변이: `isPixel` 이 NO_COORD 만 거르면 정점 기록이 "pixel 7,4294967294" 로 나온다.
 */
SW_TEST_CASE( GPUMessageTest, RecordNamesTheStageItCameFrom )
{
    struct Row
    {
        uint32      _x;
        uint32      _y;
        const utf8* _pWhere;
    };
    const Row arrRow[] = {
        {                      3u,                         4u,     "pixel 3,4"},
        {                      7u,    SW_GPU_MESSAGE_Y_VERTEX,      "vertex 7"},
        {                      0u, SW_GPU_MESSAGE_Y_PRIMITIVE,   "primitive 0"},
        {                     37u,    SW_GPU_MESSAGE_NO_COORD,     "thread 37"},
        {SW_GPU_MESSAGE_NO_COORD,    SW_GPU_MESSAGE_NO_COORD,     "no thread"},
    };
    for ( const Row& row : arrRow )
    {
        GPUMessageRecord record;
        record._x = row._x;
        record._y = row._y;
        utf8 arrWhere[constant::buffer::kMax64];
        record.formatLocation( arrWhere, sizeof( arrWhere ) );
        SW_EXPECT_EQUAL( string( row._pWhere ), string( arrWhere ) );
    }
}

/**
 * @brief [GPUMessageTest] 한 바퀴 넘게 적었으면 넘은 수가 버려지고, 32 비트 카운터가 돌아도 차가 맞는다
 */
SW_TEST_CASE( GPUMessageTest, RingCountsOverflowAndWraps )
{
    vector<uint32> listWord( SW_GPU_MESSAGE_BUFFER_UINTS, 0u );
    const uint32   processed = 0xFFFFFFF0u; // 곧 32 비트가 돈다
    const uint32   written   = SW_GPU_MESSAGE_RING_CAPACITY + 20u;
    for ( uint32 offset = 0; offset < written; ++offset )
    {
        GPUMessageTestUtil::writeRecord( listWord, processed + offset, 7u, offset, SW_GPU_MESSAGE_NO_COORD, offset );
    }
    listWord[SW_GPU_MESSAGE_HEADER_COUNTER] = processed + written;

    const GPUMessageRingRead ring = GPUMessageRingRead::read( listWord.data(), static_cast<uint32>( listWord.size() ), processed );
    SW_EXPECT_EQUAL( 20u, ring._dropped );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_GPU_MESSAGE_RING_CAPACITY ), static_cast<uint32>( ring._listRecord.size() ) );
    SW_EXPECT_EQUAL( 20u, ring._listRecord[0]._arrArgument[0] ); // 가장 오래된 살아남은 기록
}

/**
 * @brief [GPUMessageTest] 첨부 읽기의 픽셀 풀기(`gpu.inspect` · 에디터 렌더 타깃 창이 함께 쓴다) — 8 비트 · 32 비트 실수 · 범위 밖
 */
SW_TEST_CASE( GPUMessageTest, ReadbackPixelDecodes )
{
    RHITextureMipSpan layout{};
    layout._width    = 2;
    layout._height   = 1;
    layout._rowBytes = 8;
    const vector<uint8> rgba{ 0, 0, 0, 0, 255, 0, 51, 255 };
    float4              value{};
    SW_EXPECT_TRUE( RenderTargetReadback::readPixel( rgba, layout, RHIFormat::R8G8B8A8_UNORM, false, 1, 0, value ) );
    SW_EXPECT_NEAR( 1.0f, value._x, 1e-6f );
    SW_EXPECT_NEAR( 0.2f, value._z, 1e-6f );
    SW_EXPECT_FALSE( RenderTargetReadback::readPixel( rgba, layout, RHIFormat::R8G8B8A8_UNORM, false, 2, 0, value ) );
    SW_EXPECT_EQUAL( 4u, RenderTargetReadback::getChannelCount( RHIFormat::R8G8B8A8_UNORM, false ) );
    SW_EXPECT_FALSE( RenderTargetReadback::isDecodableFormat( RHIFormat::BC1_UNORM, false ) );

    vector<uint8> depth( 8, 0 );
    const float32 depthValue = 0.25f;
    Memory::copy( depth.data() + 4, &depthValue, sizeof( depthValue ) );
    SW_EXPECT_TRUE( RenderTargetReadback::readPixel( depth, layout, RHIFormat::D24_UNORM_S8_UINT, true, 1, 0, value ) );
    SW_EXPECT_NEAR( 0.25f, value._x, 1e-6f );
}

/**
 * @brief [GPUMessageTest] 첨부가 되는 색 형식은 모두 풀 수 있다
 * @details 변이: 형식 목록(`SW_RHI_FORMAT_LIST`)에 첨부 형식을 더하고 `findTexelDecoder` 에 갈래를 빠뜨리면 렌더 타깃 창 · `gpu.inspect` 가 그 첨부를 읽지 못한다.
 */
SW_TEST_CASE( GPUMessageTest, RenderableColorFormatsDecode )
{
    for ( const RHIFormat format : EnumRange<RHIFormat>{} )
    {
        const bool bColorAttachment = RHIFormatInfo::isRenderable( format ) && RHIFormatInfo::isDepth( format ) == false;
        if ( bColorAttachment )
            SW_EXPECT_TRUE( RenderTargetReadback::isDecodableFormat( format, false ) );
    }
}

/**
 * @brief [GPUMessageTest] 픽셀 검사기의 선택은 한 벌로 읽힌다. 게임 스레드가 (n, n) 을 바꿔 쓰는 동안 렌더 스레드가 읽어도 x · y 가 어긋나지 않는다
 */
SW_TEST_CASE( GPUMessageTest, PixelSelectionReadsAsOneValue )
{
    GPUPixelInspectorSubsystem inspector;
    inspector.requestPixelInspection( 3u, 4u, "" );
    inspector.selectThread( 5u );
    inspector.selectVertex( 6u );
    inspector.selectPrimitive( 7u );
    const GPUMessageSelection picked = inspector.getSelection();
    SW_EXPECT_EQUAL( 3u, picked._pixelX );
    SW_EXPECT_EQUAL( 4u, picked._pixelY );
    SW_EXPECT_EQUAL( 5u, picked._thread );
    SW_EXPECT_EQUAL( 6u, picked._vertex );
    SW_EXPECT_EQUAL( 7u, picked._primitive );

    // 위의 (3, 4) 를 그대로 두면 쓰는 스레드가 뜨기 전의 읽기가 모두 어긋남으로 세어진다. 같은 값으로 두고 첫 쓰기 뒤에 읽기 시작한다.
    inspector.requestPixelInspection( 0u, 0u, "" );
    atomic<bool> bStarted{ false };
    atomic<bool> bStop{ false };
    thread  writer( ThreadTestAccess::getKey(), "TestWorker", [&inspector, &bStarted, &bStop]()
    {
        for ( uint32 value = 0; bStop.load() == false; ++value )
        {
            inspector.requestPixelInspection( value, value, "" );
            bStarted.store( true );
        }
    } );
    while ( bStarted.load() == false )
    {
        ThreadUtil::yield();
    }
    uint32 tornCount = 0;
    for ( uint32 read = 0; read < 20000u; ++read )
    {
        const GPUMessageSelection selection = inspector.getSelection();
        tornCount += selection._pixelX != selection._pixelY ? 1u : 0u;
    }
    bStop.store( true );
    writer.join();
    SW_EXPECT_EQUAL( 0u, tornCount );

    inspector.clearSelection();
    SW_EXPECT_EQUAL( SW_GPU_MESSAGE_NO_COORD, inspector.getSelection()._thread );
}

SW_TEST_FILE_END()
