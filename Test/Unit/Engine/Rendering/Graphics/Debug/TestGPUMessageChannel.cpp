#include "pch.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/formatString.h"

#include "Engine/Rendering/Graphics/Debug/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/Debug/GPUPixelInspectorSubsystem.h"
#include "Engine/Rendering/Graphics/Debug/RenderTargetRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestGPUMessageChannel )

using namespace sw;

namespace
{
    struct GPUMessageTestUtil
    {
        /** @brief 링 사본에서 순번 @p sequence 의 칸에 기록 하나를 셰이더처럼 적습니다(gpu_message.hlsli `GPUMessage::write`). */
        static void writeRecord( vector<uint32>& listWord, uint32 sequence, uint32 id, uint32 x, uint32 y, uint32 argument0 )
        {
            const uint32 base                            = GPUMessageRingRead::kRecordBase + ( sequence % SW_GPU_MESSAGE_RING_CAPACITY ) * SW_GPU_MESSAGE_RECORD_UINTS;
            listWord[base + SW_GPU_MESSAGE_RECORD_ID]       = id;
            listWord[base + SW_GPU_MESSAGE_RECORD_X]        = x;
            listWord[base + SW_GPU_MESSAGE_RECORD_Y]        = y;
            listWord[base + SW_GPU_MESSAGE_RECORD_ARG0]     = argument0;
            listWord[base + SW_GPU_MESSAGE_RECORD_SEQUENCE] = sequence + 1u;
        }
    };
} // namespace

/**
 * @brief [GPUMessageTest] 링 읽기는 지난 카운터 뒤의 기록만 순번 순서로 꺼내고, 쓰다 만 칸은 버려진 수로 센다
 */
SW_TEST_CASE( GPUMessageTest, RingReadsNewRecordsInOrder )
{
    vector<uint32> words( SW_GPU_MESSAGE_BUFFER_UINTS, 0u );
    GPUMessageTestUtil::writeRecord( words, 0, 1000u, 10u, 20u, BitUtil::floatToBits( 0.5f ) );
    GPUMessageTestUtil::writeRecord( words, 1, 5u, 37u, SW_GPU_MESSAGE_NO_COORD, 9u );
    words[SW_GPU_MESSAGE_HEADER_COUNTER] = 3u; // 순번 2 는 쓰다 만 칸(순번 + 1 이 0)이다

    const GPUMessageRingRead first = GPUMessageRingRead::read( words.data(), static_cast<uint32>( words.size() ), 0u );
    SW_EXPECT_EQUAL( 3u, first._counter );
    SW_EXPECT_EQUAL( 1u, first._dropped );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( first._listRecord.size() ) );
    SW_EXPECT_EQUAL( 1000u, first._listRecord[0]._id );
    SW_EXPECT_TRUE( first._listRecord[0].isPixel() );
    SW_EXPECT_EQUAL( 20u, first._listRecord[0]._y );
    SW_EXPECT_EQUAL( 5u, first._listRecord[1]._id );
    SW_EXPECT_FALSE( first._listRecord[1].isPixel() );
    SW_EXPECT_EQUAL( 37u, first._listRecord[1]._x );

    // 같은 카운터를 다시 읽으면 새 기록이 없다.
    const GPUMessageRingRead again = GPUMessageRingRead::read( words.data(), static_cast<uint32>( words.size() ), first._counter );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( again._listRecord.size() ) );
    SW_EXPECT_EQUAL( 0u, again._dropped );

    // 사본이 링보다 작으면 아무것도 꺼내지 않고 카운터를 그대로 둔다.
    const GPUMessageRingRead small = GPUMessageRingRead::read( words.data(), 8u, 0u );
    SW_EXPECT_EQUAL( 0u, small._counter );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( small._listRecord.size() ) );
}

/**
 * @brief [GPUMessageTest] 한 바퀴 넘게 적었으면 넘은 수가 버려지고, 32 비트 카운터가 돌아도 차가 맞는다
 */
SW_TEST_CASE( GPUMessageTest, RingCountsOverflowAndWraps )
{
    vector<uint32> words( SW_GPU_MESSAGE_BUFFER_UINTS, 0u );
    const uint32   processed = 0xFFFFFFF0u; // 곧 32 비트가 돈다
    const uint32   written   = SW_GPU_MESSAGE_RING_CAPACITY + 20u;
    for ( uint32 offset = 0; offset < written; ++offset )
    {
        GPUMessageTestUtil::writeRecord( words, processed + offset, 7u, offset, SW_GPU_MESSAGE_NO_COORD, offset );
    }
    words[SW_GPU_MESSAGE_HEADER_COUNTER] = processed + written;

    const GPUMessageRingRead ring = GPUMessageRingRead::read( words.data(), static_cast<uint32>( words.size() ), processed );
    SW_EXPECT_EQUAL( 20u, ring._dropped );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_GPU_MESSAGE_RING_CAPACITY ), static_cast<uint32>( ring._listRecord.size() ) );
    SW_EXPECT_EQUAL( 20u, ring._listRecord[0]._arrArgument[0] ); // 가장 오래된 살아남은 기록
}

/**
 * @brief [GPUMessageTest] 서식은 쓰는 인자 칸만 종류대로 채우고, `%#` 수와 쓰는 칸 수가 다르면 등록되지 않는다
 */
SW_TEST_CASE( GPUMessageTest, FormatFillsTypedArgs )
{
    const GPUMessageFormat format{
        90001u,
        LogLevel::Info,
        "u %# i %# f %# h %#",
        { GPUMessageArgument::Uint, GPUMessageArgument::Int, GPUMessageArgument::Float, GPUMessageArgument::Hex },
        "test.hlsl"
    };
    SW_EXPECT_TRUE( format.isConsistent() );
    GPUMessageRecord record;
    record._arrArgument[0] = 7u;
    record._arrArgument[1] = static_cast<uint32>( -3 );
    record._arrArgument[2] = BitUtil::floatToBits( 0.5f );
    record._arrArgument[3] = 0xABu;
    utf8 arrText[128];
    format.formatArgs( record, arrText, sizeof( arrText ) );
    utf8 arrExpected[128];
    formatTruncated( arrExpected, sizeof( arrExpected ), "u 7 i -3 f %# h 0xab", 0.5f ); // 실수 표기는 로그와 같은 formatInto 의 것이다
    SW_EXPECT_TRUE( string_view( arrText ) == string_view( arrExpected ) );

    // 쓰지 않는 칸을 건너뛴다.
    const GPUMessageFormat sparse{
        90002u,
        LogLevel::Info,
        "only %#",
        { GPUMessageArgument::None, GPUMessageArgument::Uint, GPUMessageArgument::None, GPUMessageArgument::None },
        "test.hlsl"
    };
    record._arrArgument[1] = 42u;
    sparse.formatArgs( record, arrText, sizeof( arrText ) );
    SW_EXPECT_TRUE( string_view( arrText ) == "only 42" );

    // 잘리는 버퍼에도 끝 문자를 둔다.
    utf8 arrShort[6];
    format.formatArgs( record, arrShort, sizeof( arrShort ) );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( string_view( arrShort ).size() ) );

    SW_EXPECT_LOG( "Registration.NullItem" );
    const GPUMessageFormat mismatched{
        90003u,
        LogLevel::Error,
        "two %# %#",
        { GPUMessageArgument::Uint, GPUMessageArgument::None, GPUMessageArgument::None, GPUMessageArgument::None },
        "test.hlsl"
    };
    SW_EXPECT_FALSE( mismatched.isConsistent() );
    SW_EXPECT_FALSE( NamedEntryRegistry<GPUMessageFormat>::subscribeEntry( &mismatched ).isActive() );
    SW_EXPECT_TRUE( GPUMessageFormat::find( 90003u ) == nullptr );
}

/**
 * @brief [GPUMessageTest] 엔진 표의 id 는 찾을 수 있고, 같은 id 의 둘째 등록은 거절되며, 뺀 항목은 찾지 못한다
 */
SW_TEST_CASE( GPUMessageTest, RegistryRejectsDuplicateID )
{
    SW_EXPECT_TRUE( GPUMessageFormat::find( SW_GPU_ASSERT_ID_CULL_LOD_LEVEL ) != nullptr );
    SW_EXPECT_TRUE( GPUMessageFormat::find( SW_GPU_MESSAGE_ID_PRESENT_PIXEL ) != nullptr );
    // 표의 항목 수는 목록 자체에 묻는다(제품 코드는 세지 않는다).
    const auto countFormats = []() -> uint32
    {
        return GPUMessageFormat::getEntries().withLock( []( const RegistrationList<const GPUMessageFormat>& list )
        { return list.getCount(); } );
    };
    const uint32 before = countFormats();

    const GPUMessageFormat added{
        90010u,
        LogLevel::Warning,
        "value %#",
        { GPUMessageArgument::Uint, GPUMessageArgument::None, GPUMessageArgument::None, GPUMessageArgument::None },
        "test.hlsl"
    };
    Subscription addedBinding = NamedEntryRegistry<GPUMessageFormat>::subscribeEntry( &added );
    SW_EXPECT_TRUE( addedBinding.isActive() );
    SW_EXPECT_EQUAL( before + 1u, countFormats() );
    SW_EXPECT_TRUE( GPUMessageFormat::find( 90010u ) == &added );

    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const GPUMessageFormat duplicate{
        90010u,
        LogLevel::Error,
        "other %#",
        { GPUMessageArgument::Uint, GPUMessageArgument::None, GPUMessageArgument::None, GPUMessageArgument::None },
        "test.hlsl"
    };
    {
        const Subscription duplicateBinding = NamedEntryRegistry<GPUMessageFormat>::subscribeEntry( &duplicate );
        SW_EXPECT_FALSE( duplicateBinding.isActive() );
        SW_EXPECT_TRUE( GPUMessageFormat::find( 90010u ) == &added );
    }
    // 거절된 둘째의 구독이 풀려도 먼저 것은 남는다(같은 이름의 다른 객체는 건드리지 않는다).
    SW_EXPECT_TRUE( GPUMessageFormat::find( 90010u ) == &added );

    addedBinding.reset();
    SW_EXPECT_TRUE( GPUMessageFormat::find( 90010u ) == nullptr );
    SW_EXPECT_EQUAL( before, countFormats() );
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
 * @brief [GPUMessageTest] 픽셀 검사기의 선택은 한 벌로 읽힌다. 게임 스레드가 (n, n) 을 바꿔 쓰는 동안 렌더 스레드가 읽어도 x · y 가 어긋나지 않는다
 */
SW_TEST_CASE( GPUMessageTest, PixelSelectionReadsAsOneValue )
{
    GPUPixelInspectorSubsystem inspector;
    inspector.requestPixelInspection( 3u, 4u, "" );
    inspector.selectThread( 5u );
    const GPUMessageSelection picked = inspector.getSelection();
    SW_EXPECT_EQUAL( 3u, picked._pixelX );
    SW_EXPECT_EQUAL( 4u, picked._pixelY );
    SW_EXPECT_EQUAL( 5u, picked._thread );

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
