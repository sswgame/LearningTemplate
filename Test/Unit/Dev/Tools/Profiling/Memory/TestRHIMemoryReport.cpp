#include "pch.h"

#include "Core/Log/Logger.h"

#include "Dev/Tools/Profiling/Memory/RHIMemoryReport.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIMemoryReport )

using namespace sw;

/** @brief [RHIMemoryReportTest] 표의 줄은 바이트가 큰 항목부터다(같으면 enum 순서) */
SW_TEST_CASE( RHIMemoryReportTest, TypeOrderFollowsLiveBytes )
{
    RHIMemoryTracker tracker;
    tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ 1 } ), RHIMemoryType::Buffer, 10 );
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 1 } ), RHIMemoryType::TransientPool, 30 );
    tracker.recordAllocation( RHIMemoryKey::makeTexture( RHITextureHandle{ 2 } ), RHIMemoryType::Texture, 20 );
    const array<RHIMemoryType, kEnumCount<RHIMemoryType>> arrOrder = RHIMemoryReport::makeTypeOrderByLiveBytes( tracker );
    SW_EXPECT_TRUE( arrOrder[0] == RHIMemoryType::TransientPool );
    SW_EXPECT_TRUE( arrOrder[1] == RHIMemoryType::Texture );
    SW_EXPECT_TRUE( arrOrder[2] == RHIMemoryType::Buffer );
    SW_EXPECT_TRUE( arrOrder[3] == RHIMemoryType::RenderTarget );
}

#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
/**
 * @brief [RHIMemoryReportTest] `-gv_profileFrames` 의 GPU 표는 머리 · 쓰인 줄 · 드라이버 줄 · 엔진 밖 줄을 내고, 모르는 값은 "모름" 으로 찍는다
 * @details 추적기에 값이 있는 줄(크기 모름만 있는 줄 포함)만 내고 빈 줄은 내지 않는다. 드라이버 사용량이 디바이스 전체 값이면 엔진 밖은 계산하지 않는다.
 *          Info 로그가 컴파일되는 구성에서만 짓는다.
 */
SW_TEST_CASE( RHIMemoryReportTest, ReportPrintsUsedTypesAndUnknownDriverValues )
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
    RHIMemoryReport::logTypeTable( tracker, "FakeBackend" );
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

SW_TEST_FILE_END()
