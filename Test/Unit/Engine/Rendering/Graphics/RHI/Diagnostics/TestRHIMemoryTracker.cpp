/**
 * @file TestRHIMemoryTracker.cpp
 * @brief GPU 자원 추적기(`RHIMemoryTracker`) 테스트 — 키 공간, 텍스처 줄 · 논리 크기, 정렬, "엔진 밖" 계산, 드라이버 값 갱신, 보고 글입니다.
 */
#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHIMemoryTracker )

using namespace sw;

namespace
{
    /** @struct RHIMemoryTrackerTestAccess @brief `RHIMemoryTracker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHIMemoryTrackerTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kDriverBudgetField = "_driverBudget";
        static constexpr const utf8* kClassifyTexture = "classifyTexture";
        static constexpr const utf8* kCollectAllocatorStatsNames = "collectAllocatorStatsNames";

        static RHIMemoryBudget getDriverBudget( const RHIMemoryTracker& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<RHIMemoryBudget>( self, kDriverBudgetField );
        }
        static RHIMemoryType  classifyTexture( const RHITextureDesc& desc ) { return test::ReflectedMethod<RHIMemoryType( const RHITextureDesc& )>::callStatic<RHIMemoryTracker>( kClassifyTexture, desc ); }
        static vector<string> collectAllocatorStatsNames( const utf8* pStatsJSON ) { return test::ReflectedMethod<vector<string>( const utf8* )>::callStatic<RHIMemoryTracker>( kCollectAllocatorStatsNames, pStatsJSON ); }
    };
} // namespace

/**
 * @brief [RHIMemoryTrackerTest] 힙 조각화는 빈 바이트 가운데 가장 큰 빈 구간에 들지 못한 몫이다
 * @details 빈 곳이 한 덩어리면 0, 빈 바이트가 없으면(블록을 다 썼거나 블록이 없다) 0, 빈 100 바이트 중 가장 큰 구간이 25 바이트면 0.75 다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, HeapFragmentationIsFreeBytesOutsideTheLargestRange )
{
    RHIMemoryHeapStats heap{};
    SW_EXPECT_EQUAL( 0.0f, heap.computeFragmentation() );
    heap._blockBytes            = 300;
    heap._allocationBytes       = 200;
    heap._largestFreeRangeBytes = 100;
    SW_EXPECT_EQUAL( 0.0f, heap.computeFragmentation() );
    heap._largestFreeRangeBytes = 25;
    SW_EXPECT_NEAR( 0.75f, heap.computeFragmentation(), 1.0e-6f );
    heap._allocationBytes = 300;
    SW_EXPECT_EQUAL( 0.0f, heap.computeFragmentation() );
}

/**
 * @brief [RHIMemoryTrackerTest] 추적기는 올린 키의 크기를 기억했다가 내릴 때 그대로 빼고, 크기 모름은 바이트가 아니라 따로 센다
 * @details 버퍼 핸들과 텍스처 핸들은 다른 표라 같은 정수가 둘 다에 있다 — 키 공간이 가르지 않으면 텍스처를 내릴 때 버퍼가 빠진다.
 *          올리지 않은 키를 내리는 것(추적기보다 먼저 만든 자원)은 아무것도 바꾸지 않는다. 같은 키를 다시 올리면(해제를 빠뜨림) 옛 값을 빼고 바꾼다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, FreeSubtractsWhatTheSameKeyAdded )
{
    SW_EXPECT_LOG( "RHI.MemoryKeyRecordedTwice" );
    RHIMemoryTracker tracker;
    constexpr uint64 kSharedHandle = 0x100000001ull;
    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ kSharedHandle } ), RHIMemoryType::Buffer, 1000 );
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ kSharedHandle } ), RHIMemoryType::RenderTarget, 4096 );
    int32 poolStandIn{ 0 };
    tracker.recordAllocation( RHIMemoryKey::makeDeviceObject( &poolStandIn ), RHIMemoryType::Descriptor, kRHIMemoryUnknownBytes );

    SW_EXPECT_EQUAL( 1000ull, tracker.getStats( RHIMemoryType::Buffer )._liveBytes );
    SW_EXPECT_EQUAL( 4096ull, tracker.getStats( RHIMemoryType::RenderTarget )._liveBytes );
    SW_EXPECT_EQUAL( 0ull, tracker.getStats( RHIMemoryType::Descriptor )._liveBytes );
    SW_EXPECT_EQUAL( 0u, tracker.getStats( RHIMemoryType::Descriptor )._liveCount );
    SW_EXPECT_EQUAL( 1u, tracker.getStats( RHIMemoryType::Descriptor )._unknownSizeCount );
    SW_EXPECT_EQUAL( 5096ull, tracker.getTrackedBytes() );

    tracker.recordFree( RHIMemoryKey::makeTexture( RHITextureHandle{ kSharedHandle } ) );
    SW_EXPECT_EQUAL( 0ull, tracker.getStats( RHIMemoryType::RenderTarget )._liveBytes );
    SW_EXPECT_EQUAL( 1000ull, tracker.getStats( RHIMemoryType::Buffer )._liveBytes );

    tracker.recordFree( RHIMemoryKey::makeTexture( RHITextureHandle{ kSharedHandle } ) );
    tracker.recordFree( RHIMemoryKey::makeBuffer( RHIBufferHandle{ 0x7777ull } ) );
    SW_EXPECT_EQUAL( 1000ull, tracker.getTrackedBytes() );

    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ kSharedHandle } ), RHIMemoryType::Buffer, 300 ); // 같은 키를 다시 올린다 — 경고와 함께 바꾼다
    SW_EXPECT_EQUAL( 300ull, tracker.getStats( RHIMemoryType::Buffer )._liveBytes );
    SW_EXPECT_EQUAL( 1u, tracker.getStats( RHIMemoryType::Buffer )._liveCount );

    tracker.recordFree( RHIMemoryKey::makeDeviceObject( &poolStandIn ) );
    tracker.recordFree( RHIMemoryKey::makeBuffer( RHIBufferHandle{ kSharedHandle } ) );
    for ( uint32 typeIndex = 0; typeIndex < kEnumCount<RHIMemoryType>; ++typeIndex )
    {
        const RHIMemoryTypeStats stats = tracker.getStats( static_cast<RHIMemoryType>( typeIndex ) );
        SW_EXPECT_EQUAL( 0ull, stats._liveBytes );
        SW_EXPECT_EQUAL( 0u, stats._liveCount );
        SW_EXPECT_EQUAL( 0u, stats._unknownSizeCount );
    }
}

/**
 * @brief [RHIMemoryTrackerTest] 텍스처 서술의 줄과 논리 크기 — 네 백엔드가 같은 판정을 쓴다
 * @details 트랜지언트 풀 표시가 렌더 타깃보다 먼저다. 논리 크기는 밉 전부 × 면 수이고, BC 는 4x4 블록, 깊이는 D24S8 한 칸(4 바이트)이다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, TextureDescPicksTheTypeAndLogicalSize )
{
    RHITextureDesc sampled{};
    sampled._width  = 256;
    sampled._height = 256;
    sampled._format = RHIFormat::R8G8B8A8_UNORM;
    SW_EXPECT_TRUE( RHIMemoryTrackerTestAccess::classifyTexture( sampled ) == RHIMemoryType::Texture );
    SW_EXPECT_EQUAL( 256ull * 256ull * 4ull, RHIMemoryTracker::computeTextureLogicalBytes( sampled ) );

    RHITextureDesc mipped = sampled;
    mipped._mipLevels     = 9;
    uint64 expectedMipBytes{ 0 };
    for ( uint32 size = 256; size >= 1; size /= 2 )
    {
        expectedMipBytes += static_cast<uint64>( size ) * size * 4ull;
    }
    SW_EXPECT_EQUAL( expectedMipBytes, RHIMemoryTracker::computeTextureLogicalBytes( mipped ) );

    RHITextureDesc compressed{};
    compressed._width  = 6;
    compressed._height = 6;
    compressed._format = RHIFormat::BC1_UNORM;
    SW_EXPECT_EQUAL( 2ull * 2ull * 8ull, RHIMemoryTracker::computeTextureLogicalBytes( compressed ) );

    RHITextureDesc cube{};
    cube._width     = 32;
    cube._height    = 32;
    cube._arraySize = kCubeFaceCount;
    cube._dimension = RHITextureDimension::TextureCube;
    cube._format    = RHIFormat::R16G16B16A16_FLOAT;
    SW_EXPECT_EQUAL( 32ull * 32ull * 8ull * kCubeFaceCount, RHIMemoryTracker::computeTextureLogicalBytes( cube ) );

    RHITextureDesc depth{};
    depth._width           = 64;
    depth._height          = 32;
    depth._format          = RHIFormat::D24_UNORM_S8_UINT;
    depth._bIsDepthStencil = SW_TRUE;
    SW_EXPECT_TRUE( RHIMemoryTrackerTestAccess::classifyTexture( depth ) == RHIMemoryType::RenderTarget );
    SW_EXPECT_EQUAL( 64ull * 32ull * 4ull, RHIMemoryTracker::computeTextureLogicalBytes( depth ) );

    RHITextureDesc multisample = depth;
    multisample._sampleCount   = kMultisampleCount;
    SW_EXPECT_EQUAL( 64ull * 32ull * 4ull * 4ull, RHIMemoryTracker::computeTextureLogicalBytes( multisample ) ); // 샘플마다 한 칸

    RHITextureDesc transient = depth;
    transient._bIsTransient  = SW_TRUE;
    SW_EXPECT_TRUE( RHIMemoryTrackerTestAccess::classifyTexture( transient ) == RHIMemoryType::TransientPool );

    RHITextureDesc unknownFormat = sampled;
    unknownFormat._format        = RHIFormat::Unknown;
    SW_EXPECT_EQUAL( kRHIMemoryUnknownBytes, RHIMemoryTracker::computeTextureLogicalBytes( unknownFormat ) );
}

/**
 * @brief [RHIMemoryTrackerTest] 줄 이름은 enum 값마다 열거자 이름이고, 정렬은 바이트가 큰 줄부터다(같으면 enum 순서)
 */
SW_TEST_CASE( RHIMemoryTrackerTest, TypeNamesAndOrderByLiveBytes )
{
    for ( uint32 typeIndex = 0; typeIndex < kEnumCount<RHIMemoryType>; ++typeIndex )
    {
        SW_EXPECT_TRUE( string_view( EnumNameCache::getEnumName( static_cast<RHIMemoryType>( typeIndex ) ) ) != EnumNameCache::kUnknownName );
    }
    SW_EXPECT_EQUAL( string( "RenderTarget" ), string( EnumNameCache::getEnumName( RHIMemoryType::RenderTarget ) ) );

    RHIMemoryTracker tracker;
    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ 1 } ), RHIMemoryType::Buffer, 10 );
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 1 } ), RHIMemoryType::TransientPool, 30 );
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 2 } ), RHIMemoryType::Texture, 20 );
    const array<RHIMemoryType, kEnumCount<RHIMemoryType>> arrOrder = tracker.makeTypeOrderByLiveBytes();
    SW_EXPECT_TRUE( arrOrder[0] == RHIMemoryType::TransientPool );
    SW_EXPECT_TRUE( arrOrder[1] == RHIMemoryType::Texture );
    SW_EXPECT_TRUE( arrOrder[2] == RHIMemoryType::Buffer );
    SW_EXPECT_TRUE( arrOrder[3] == RHIMemoryType::RenderTarget );
}

/**
 * @brief [RHIMemoryTrackerTest] "엔진 밖" 은 이 프로세스의 드라이버 사용량이 있을 때만 사용량 − 추적기 합으로 계산한다
 * @details 드라이버 값을 모르면(새 추적기) 계산하지 않는다 — 0 으로 지어내지 않는다. 디바이스 전체 사용량(GL NVX)은 다른 프로세스 몫이 섞여 빼지 않는다.
 *          추적기가 논리 크기라 사용량보다 클 수 있어 결과는 부호가 있다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, SummaryComputesOutsideOnlyForProcessUsage )
{
    RHIMemoryTracker tracker;
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 1 } ), RHIMemoryType::Texture, 300 );
    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ 1 } ), RHIMemoryType::Buffer, kRHIMemoryUnknownBytes );

    const RHIMemorySummary unknown = tracker.makeSummary();
    SW_EXPECT_TRUE( unknown._budget._bUsageKnown == SW_FALSE && unknown._budget._bBudgetKnown == SW_FALSE );
    SW_EXPECT_TRUE( unknown._bOutsideKnown == SW_FALSE );
    SW_EXPECT_EQUAL( 300ull, unknown._trackedBytes );
    SW_EXPECT_EQUAL( 1u, unknown._unknownSizeCount );

    RHIMemoryBudget processBudget{};
    processBudget._usageBytes  = 1000;
    processBudget._bUsageKnown = SW_TRUE;
    processBudget._scope       = RHIMemoryScope::Process;
    tracker.setDriverBudget( processBudget );
    const RHIMemorySummary process = tracker.makeSummary();
    SW_EXPECT_TRUE( process._bOutsideKnown == SW_TRUE );
    SW_EXPECT_EQUAL( 700ll, process._outsideBytes );

    processBudget._usageBytes = 100;
    tracker.setDriverBudget( processBudget );
    SW_EXPECT_EQUAL( -200ll, tracker.makeSummary()._outsideBytes );

    RHIMemoryBudget deviceBudget = processBudget;
    deviceBudget._scope          = RHIMemoryScope::Device;
    tracker.setDriverBudget( deviceBudget );
    SW_EXPECT_TRUE( tracker.makeSummary()._bOutsideKnown == SW_FALSE );
}

/**
 * @brief [RHIMemoryTrackerTest] 드라이버에게 물을 수 없는 백엔드는 `refreshGPUMemoryBudget` 뒤에도 모든 칸이 "모름" 이다
 * @details 앞서 적힌 값이 있어도 이번에 묻지 못하면 지운다 — 옛 숫자를 지금 값처럼 보여 주지 않는다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, RefreshWithoutDriverQueryLeavesEveryFieldUnknown )
{
    test::FakeRHIDevice device;
    RHIMemoryBudget     stale{};
    stale._usageBytes  = 4096;
    stale._bUsageKnown = SW_TRUE;
    device.getMemoryTracker().setDriverBudget( stale );

    device.refreshGPUMemoryBudget();
    const RHIMemoryBudget budget = RHIMemoryTrackerTestAccess::getDriverBudget( device.getMemoryTracker() );
    SW_EXPECT_TRUE( budget._bUsageKnown == SW_FALSE && budget._bBudgetKnown == SW_FALSE && budget._bAvailableKnown == SW_FALSE );
    SW_EXPECT_EQUAL( 0ull, budget._usageBytes );
}

#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
/**
 * @brief [RHIMemoryTrackerTest] `-gv_profileFrames` 의 GPU 표는 머리 · 쓰인 줄 · 드라이버 줄 · 엔진 밖 줄을 내고, 모르는 값은 "모름" 으로 찍는다
 * @details 추적기에 값이 있는 줄(크기 모름만 있는 줄 포함)만 내고 빈 줄은 내지 않는다. 드라이버 사용량이 디바이스 전체 값이면 엔진 밖은 계산하지 않는다.
 *          Info 로그가 컴파일되는 구성에서만 짓는다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, ReportPrintsUsedTypesAndUnknownDriverValues )
{
    RHIMemoryTracker tracker;
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 1 } ), RHIMemoryType::TransientPool, 3ull * 1024ull * 1024ull );
    int32 poolStandIn{ 0 };
    tracker.recordAllocation( RHIMemoryKey::makeDeviceObject( &poolStandIn ), RHIMemoryType::Descriptor, kRHIMemoryUnknownBytes );
    RHIMemoryBudget deviceBudget{};
    deviceBudget._availableBytes  = 8ull * 1024ull * 1024ull;
    deviceBudget._bAvailableKnown = SW_TRUE;
    deviceBudget._scope           = RHIMemoryScope::Device;
    tracker.setDriverBudget( deviceBudget );

    mutex          lineMutex;
    vector<string> listLine;
    Subscription   subscription = Logger::registerGlobalListener( SW_DELEGATE_LAMBDA( LogWrittenDelegate, [&lineMutex, &listLine]( const LogEntry& entry )
      {
        if ( entry._message.find( "[Profile]" ) == string::npos )
            return;
        scoped_lock<mutex> lock{ lineMutex };
        listLine.push_back( entry._message );
    } ) );
    tracker.report( "FakeBackend" );
    subscription.reset();

    string joined;
    for ( const string& line : listLine )
    {
        joined += line;
        joined += '\n';
    }
    const string_view text{ joined.c_str(), joined.size() };
    SW_EXPECT_TRUE_MSG( text.find( "GPU memory by type (live, FakeBackend · Allocation size)  3.0 MB in 1 resources  + 1 of unknown size" ) != string_view::npos, joined.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "TransientPool  3.0 MB  100.0%  1 resources" ) != string_view::npos, joined.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "Descriptor  0.0 MB  0.0%  0 resources  + 1 of unknown size" ) != string_view::npos, joined.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "Buffer" ) == string_view::npos, joined.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "usage unknown  budget unknown  available 8.0 MB" ) != string_view::npos, joined.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "unknown - no driver usage for this process" ) != string_view::npos, joined.c_str() );
}
#endif

/**
 * @brief [RHIMemoryTrackerTest] 자원 목록은 텍스처의 모양(서술) · 디버그 이름 · 바이트를 줄마다 내고, 내린 자원은 목록에서 빠진다
 * @details 메모리 스냅숏의 GPU 자원 표와 렌더링 디버그의 RT 목록이 이 한 면(`collectResources`)을 읽는다 — 백엔드마다 따로 맞추지 않는다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, CollectResourcesListsShapeAndLabel )
{
    RHIMemoryTracker tracker;
    const RHITextureDesc target  = RHITextureDesc::makeColorTarget( 128, 64, RHIFormat::R16G16B16A16_FLOAT );
    constexpr uint64     kHandle = 7;
    tracker.recordTexture( RHITextureHandle{ kHandle }, target, 65536 );
    tracker.setLabel( RHIMemoryKey::makeTexture( RHITextureHandle{ kHandle } ), "SceneColor" );
    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ 3 } ), RHIMemoryType::Buffer, 256 );
    tracker.setLabel( RHIMemoryKey::makeTexture( RHITextureHandle{ 99 } ), "NotRecorded" ); // 올리지 않은 키는 무시한다

    vector<RHIMemoryTracker::ResourceEntry> listEntry;
    tracker.collectResources( listEntry );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEntry.size() );
    const RHIMemoryTracker::ResourceEntry* pTexture = listEntry[0]._key._space == RHIMemoryKeySpace::Texture ? &listEntry[0] : &listEntry[1];
    SW_EXPECT_TRUE( pTexture->_type == RHIMemoryType::RenderTarget );
    SW_EXPECT_EQUAL( 65536ull, pTexture->_bytes );
    SW_EXPECT_EQUAL( 128u, pTexture->_shape._width );
    SW_EXPECT_EQUAL( 64u, pTexture->_shape._height );
    SW_EXPECT_TRUE( pTexture->_shape._format == RHIFormat::R16G16B16A16_FLOAT );
    SW_EXPECT_EQUAL( string( "SceneColor" ), pTexture->_label );

    tracker.recordFree( RHIMemoryKey::makeTexture( RHITextureHandle{ kHandle } ) );
    tracker.collectResources( listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._key._space == RHIMemoryKeySpace::Buffer );
    SW_EXPECT_TRUE( listEntry[0]._label.empty() );
}

/**
 * @brief [RHIMemoryTrackerTest] 할당기 통계 JSON 에서 할당마다 적힌 이름만 나온 차례로 모으고, 이름 없는 할당 · 다른 칸의 글자는 모으지 않는다
 * @details 변이: `"Name"` 이 아닌 글자 칸(`"GPU"` · `"Type"`)까지 모으면 수가 어긋난다.
 */
SW_TEST_CASE( RHIMemoryTrackerTest, CollectsAllocatorStatsNamesOnly )
{
    const utf8* const pStats =
        "{ \"General\": { \"API\": \"Vulkan\", \"GPU\": \"Any\" }, \"DefaultPools\": { \"Type 0\": { \"Blocks\": { \"0\": { \"Suballocations\": ["
        "{\"Offset\": 0, \"Type\": \"BUFFER\", \"Size\": 256, \"Usage\": 18, \"Name\": \"ConstantBuffer\"},"
        "{\"Offset\": 256, \"Type\": \"FREE\", \"Size\": 1024}] } }, \"DedicatedAllocations\": ["
        "{\"Type\": \"IMAGE_OPTIMAL\", \"Size\": 8294400, \"Usage\": 23},\n"
        "{\"Type\": \"IMAGE_OPTIMAL\", \"Size\": 8294400, \"Usage\": 23, \"Name\" : \"RenderTarget\"}] } } }";
    const vector<string> listName = RHIMemoryTrackerTestAccess::collectAllocatorStatsNames( pStats );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_TRUE( listName[0] == "ConstantBuffer" );
    SW_EXPECT_TRUE( listName[1] == "RenderTarget" );

    SW_EXPECT_TRUE( RHIMemoryTrackerTestAccess::collectAllocatorStatsNames( nullptr ).empty() );
    SW_EXPECT_TRUE( RHIMemoryTrackerTestAccess::collectAllocatorStatsNames( "\"Name\": \"cut" ).empty() ); // 잘린 글에서 멈춘다
}

SW_TEST_FILE_END()
