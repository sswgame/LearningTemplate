#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Dev/Tools/Client/Render/GPUTimingRow.h"

#include "Engine/Rendering/Renderer/Frame/Timeline/GPUPassTimeline.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUTimingRow )

using namespace sw;

/**
 * @brief [GPUTimingRowTest] GPU 패스 구간만 모아 느린 순서로 늘어놓으며, 나노초를 밀리초로 바꾼다(카운터 · CPU 구간은 빠진다)
 */
SW_TEST_CASE( GPUTimingRowTest, CollectsGPUScopesSlowestFirst )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    const uint32 slotLighting = pProfiler->registerScope( GPUPassTimeline::makePassScopeName( "Lighting" ).c_str(), &ProfileStatGroup::kGPUPass );
    const uint32 slotShadow   = pProfiler->registerScope( GPUPassTimeline::makePassScopeName( "Shadow" ).c_str(), &ProfileStatGroup::kGPUPass );
    const uint32 slotCPU      = pProfiler->registerScope( "RT.Frame" );
    const uint32 slotCounter  = pProfiler->registerScope( "GPU.Draws" );
    pProfiler->addSample( slotLighting, 1'500'000 );
    pProfiler->addSample( slotShadow, 4'000'000 );
    pProfiler->addSample( slotCPU, 9'000'000 );
    pProfiler->addCount( slotCounter, 12 );
    pProfiler->endFrame();

    const vector<GPUTimingRow> listRow = GPUTimingRow::collect( *pProfiler );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._name == GPUPassTimeline::makePassScopeName( "Shadow" ) );
    SW_EXPECT_NEAR( 4.0, listRow[0]._milliseconds, 1e-9 );
    SW_EXPECT_TRUE( listRow[1]._name == GPUPassTimeline::makePassScopeName( "Lighting" ) );
    SW_EXPECT_NEAR( 1.5, listRow[1]._milliseconds, 1e-9 );

    float64 milliseconds = 0;
    SW_EXPECT_TRUE( GPUTimingRow::tryGetMilliseconds( *pProfiler, "Lighting", milliseconds ) );
    SW_EXPECT_NEAR( 1.5, milliseconds, 1e-9 );
    SW_EXPECT_FALSE( GPUTimingRow::tryGetMilliseconds( *pProfiler, "Light", milliseconds ) ); // 이름 전체가 같아야 한다
    SW_EXPECT_FALSE( GPUTimingRow::tryGetMilliseconds( *pProfiler, "Draws", milliseconds ) ); // 카운터는 시간이 아니다
}

/**
 * @brief [GPUTimingRowTest] 프레임 합계 · 컴퓨트 합계는 패스 행에 들지 않고, 프레임 합계는 따로 읽는다
 */
SW_TEST_CASE( GPUTimingRowTest, FrameAndComputeTotalsStayOutOfPassRows )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    const uint32 slotPass    = pProfiler->registerScope( GPUPassTimeline::makePassScopeName( "Opaque" ).c_str(), &ProfileStatGroup::kGPUPass );
    const uint32 slotFrame   = pProfiler->registerScope( ProfileKey::kGPUFrame.c_str(), &ProfileStatGroup::kGPUFrame );
    const uint32 slotCompute = pProfiler->registerScope( "GPU.Compute", &ProfileStatGroup::kGPUCompute );
    pProfiler->addSample( slotPass, 1'000'000 );
    pProfiler->addSample( slotFrame, 4'000'000 );
    pProfiler->addSample( slotCompute, 2'000'000 );
    pProfiler->endFrame();

    const vector<GPUTimingRow> listRow = GPUTimingRow::collect( *pProfiler );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._name == GPUPassTimeline::makePassScopeName( "Opaque" ) );

    float64 milliseconds = 0;
    SW_EXPECT_FALSE( GPUTimingRow::tryGetMilliseconds( *pProfiler, "Frame", milliseconds ) );
    SW_EXPECT_FALSE( GPUTimingRow::tryGetMilliseconds( *pProfiler, "Compute", milliseconds ) );
    SW_REQUIRE_TRUE( GPUTimingRow::tryGetFrameMilliseconds( *pProfiler, milliseconds ) );
    SW_EXPECT_NEAR( 4.0, milliseconds, 1e-9 );
}

/**
 * @brief [GPUTimingRowTest] 분류는 등록할 때 넘긴 그룹만 본다. 이름을 바꿔도(앞머리가 없거나 CPU 구간이 GPU 꼴 이름이어도) 같은 행이 나온다. 장치는 그룹을 따른다
 */
SW_TEST_CASE( GPUTimingRowTest, ClassifiesByGroupNotByName )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    const uint32 slotPass = pProfiler->registerScope( "Opaque", &ProfileStatGroup::kGPUPass );
    const uint32 slotCPU  = pProfiler->registerScope( "GPU.Opaque" );
    const uint32 slotSame = pProfiler->registerScope( "Opaque" ); // 이름이 같아도 그룹이 다르면 다른 구간이다
    SW_EXPECT_TRUE( slotSame != slotPass );
    SW_EXPECT_TRUE( pProfiler->findScopeGroup( slotPass ) == &ProfileStatGroup::kGPUPass );
    SW_EXPECT_TRUE( pProfiler->findScopeGroup( slotCPU ) == nullptr );
    SW_EXPECT_TRUE( pProfiler->getScopeDevice( slotPass ) == ProcessorType::GPU );
    SW_EXPECT_TRUE( pProfiler->getScopeDevice( slotCPU ) == ProcessorType::CPU );
    SW_EXPECT_TRUE( NamedEntryRegistry<ProfileStatGroup>::getList().contains( &ProfileStatGroup::kGPUPass ) ); // 엔진 그룹은 등록 표에 오른다
    pProfiler->addSample( slotPass, 1'000'000 );
    pProfiler->addSample( slotCPU, 3'000'000 );
    pProfiler->addSample( slotSame, 5'000'000 );
    pProfiler->endFrame();

    const vector<GPUTimingRow> listRow = GPUTimingRow::collect( *pProfiler );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._name == "Opaque" );
    SW_EXPECT_NEAR( 1.0, listRow[0]._milliseconds, 1e-9 );
}

/**
 * @brief [GPUTimingRowTest] 구간이 옛 고정 상한(512)을 넘게 쌓인 뒤에 등록한 `GPU.Frame` 도 슬롯을 받아 값을 읽는다(감시 값 `GPU.FrameMs` 가 비던 결함)
 */
SW_TEST_CASE( GPUTimingRowTest, FrameScopeRegistersAfterManyScopes )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    constexpr uint32 kManyScope = 1000;
    for ( uint32 index = 0; index < kManyScope; ++index )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "Test.Scope.%#", index );
        SW_REQUIRE_TRUE( pProfiler->registerScope( name.c_str() ) != FrameProfilerSubsystem::kInvalidSlot );
    }
    const uint32 slotFrame = pProfiler->registerScope( ProfileKey::kGPUFrame.c_str(), &ProfileStatGroup::kGPUFrame );
    SW_REQUIRE_TRUE( slotFrame != FrameProfilerSubsystem::kInvalidSlot );
    SW_EXPECT_EQUAL( kManyScope, slotFrame );
    pProfiler->addSample( slotFrame, 2'500'000 );
    pProfiler->endFrame();

    float64 milliseconds = 0;
    SW_REQUIRE_TRUE( GPUTimingRow::tryGetFrameMilliseconds( *pProfiler, milliseconds ) );
    SW_EXPECT_NEAR( 2.5, milliseconds, 1e-9 );
}

SW_TEST_FILE_END()
