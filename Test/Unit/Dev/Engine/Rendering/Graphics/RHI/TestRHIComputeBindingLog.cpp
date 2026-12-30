/**
 * @file TestRHIComputeBindingLog.cpp
 * @brief 컴퓨트 바인딩 기록(`RHIComputeBindingLog`) 테스트 — 디스패치 순간의 PSO 로 적고, 앞 디스패치가 건 번호는 다음 PSO 의 것이 되지 않는다.
 */
#include "pch.h"

#include "Dev/Engine/Rendering/Graphics/RHI/RHIComputeBindingLog.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/Rendering/Graphics/RHI/IRHIUsageSink.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIComputeBindingLog )

using namespace sw;

namespace
{
    /** @brief 받은 점유 보고를 셉니다. */
    class CountingUsageSink final : public IRHIUsageSink
    {
    public:
        mutable uint32 _occupancyCount{ 0 };

        void onComputeDispatch( const IRHIDevice&, const RHIRecordingBindings& ) const override {}
        void onFrameBindlessOccupancy( const RHIBindlessSpaceOccupancy& ) const override { ++_occupancyCount; }
    };
} // namespace

/** @brief [RHIComputeBindingLogTest] 디스패치 순간의 PSO 로 적고, 다음 PSO 의 디스패치는 새로 건 번호만 적는다. 변이: PSO 를 바꿀 때 컴퓨트 슬롯을 비우지 않으면 앞 번호가 둘째 PSO 로 바뀌고, 등록 줄이나 디스패치의 `SW_DEV_CALL` 을 빼면 기록이 비어 진다. */
SW_TEST_CASE( RHIComputeBindingLogTest, DispatchRecordsTheBindingsMadeForItsPipeline )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    test::FakeRHIDevice         otherDevice;
    test::FakeRHICommandContext otherContext{ otherDevice };
    RHIComputeBindingLog&       log = RHIComputeBindingLog::get();
    log.setDevice( &device );

    context.setComputePipelineState( RHIPipelineStateHandle{ 100 } );
    RHICommandListTestAccess::bindComputeStructuredBuffer( context, RHIBufferSRVIndex{ 11 }, 0 );
    RHICommandListTestAccess::bindComputeUAV( context, RHIUnorderedAccessIndex{ 11 }, 2 );
    context.dispatchCompute( 1, 1, 1 );
    context.setComputePipelineState( RHIPipelineStateHandle{ 200 } );
    RHICommandListTestAccess::bindComputeStructuredBuffer( context, RHIBufferSRVIndex{ 12 }, 1 );
    context.dispatchCompute( 1, 1, 1 );
    // 번호는 장치마다 따로다. 고르지 않은 장치의 디스패치가 섞이면 같은 번호의 PSO 가 바뀐다.
    otherContext.setComputePipelineState( RHIPipelineStateHandle{ 300 } );
    RHICommandListTestAccess::bindComputeStructuredBuffer( otherContext, RHIBufferSRVIndex{ 12 }, 1 );
    otherContext.dispatchCompute( 1, 1, 1 );

    const optional<RHIComputeBindingLog::Binding> srv = log.find( RHIDescriptorIndex{ 11 }, false );
    SW_REQUIRE_TRUE( srv.has_value() );
    SW_EXPECT_TRUE( srv->_pso == RHIPipelineStateHandle{ 100 } );
    SW_EXPECT_EQUAL( 0u, srv->_slot );
    const optional<RHIComputeBindingLog::Binding> uav = log.find( RHIDescriptorIndex{ 11 }, true );
    SW_REQUIRE_TRUE( uav.has_value() );
    SW_EXPECT_EQUAL( 2u, uav->_slot );
    SW_EXPECT_TRUE( log.find( RHIDescriptorIndex{ 12 }, false )->_pso == RHIPipelineStateHandle{ 200 } );

    log.setDevice( nullptr );
    SW_EXPECT_FALSE( log.find( RHIDescriptorIndex{ 11 }, false ).has_value() );
    context.dispatchCompute( 1, 1, 1 );
    SW_EXPECT_FALSE( log.find( RHIDescriptorIndex{ 12 }, false ).has_value() );
}

/** @brief [RHIComputeBindingLogTest] bindless 점유는 프레임 시작에 등록된 구현으로 한 번 간다. 변이: `reportResourceCounts` 의 `SW_DEV_CALL` 을 빼면 센 수가 0 이다. */
SW_TEST_CASE( RHIComputeBindingLogTest, FrameStartReportsBindlessOccupancy )
{
    SW_EXPECT_NOT_NULL( EngineDevTable::s_table._rhiUsage.get() ); // EngineDev 가 걸었다
    const decltype( EngineDevTable::_rhiUsage )::Suspension                suspension{ EngineDevTable::s_table._rhiUsage };
    const CountingUsageSink                                                sink;
    const EngineDevRegistration<&EngineDevTable::_rhiUsage>::AutoRegister autoRegister{ &sink };
    test::FakeRHIDevice                                                    device;
    device.beginFrame();
    SW_EXPECT_EQUAL( 1u, sink._occupancyCount );
}

SW_TEST_FILE_END()
