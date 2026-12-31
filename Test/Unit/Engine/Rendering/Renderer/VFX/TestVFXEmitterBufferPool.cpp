#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Renderer/VFX/VFXEmitterBufferPool.h"

#include "shared/effects/vfx_simulate.hlsli"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestVFXEmitterBufferPool )

// GPU 방출기의 버퍼 페이지 — 방출기 수가 늘어도 버퍼(= 프레임 그래프 등록 · 전이 · 바인딩) 수가 따라 늘지 않고, 셰이더가 자기 구간의 시작을 더해 읽는다.

using namespace sw;

namespace
{
    constexpr uint32 kSmallPool      = 64;
    constexpr uint32 kSmallArgsWords = SW_VFX_ARGS_WORD_GROUP_FIRST( kSmallPool );
    constexpr uint32 kBuffersPerPage = 3; // 상태 · 렌더 입력 · 인자
} // namespace

/**
 * @brief [VFXEmitterBufferPoolTest] 방출기 256 개(부하 시나리오 x128 의 수)가 페이지 하나 · 버퍼 셋에 들고 구간이 겹치지 않는다
 * @details 변이: 방출기마다 버퍼를 따로 만들면 만든 수가 768 이고 렌더 스레드의 등록 · 전이 · 바인딩이 그만큼 는다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, ManyEmittersShareOnePage )
{
    test::FakeRHIDevice    device;
    VFXEmitterBufferPool   pool;
    vector<VFXEmitterSpan> listSpan( 256 );
    for ( VFXEmitterSpan& emitterSpan : listSpan )
    {
        SW_REQUIRE_TRUE( pool.tryAllocate( device, kSmallPool, kSmallArgsWords, emitterSpan ) );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, pool.getPages().size() );
    SW_EXPECT_EQUAL( kBuffersPerPage, device._structuredCreateCount );

    for ( size_t first = 0; first < listSpan.size(); ++first )
    {
        const VFXEmitterSpan& a = listSpan[first];
        SW_EXPECT_TRUE( a._particleFirst + a._particleCount <= VFXEmitterBufferPool::kPageParticleCount );
        for ( size_t second = first + 1; second < listSpan.size(); ++second )
        {
            const VFXEmitterSpan& b                 = listSpan[second];
            const bool            bParticlesOverlap = a._particleFirst < b._particleFirst + b._particleCount && b._particleFirst < a._particleFirst + a._particleCount;
            const bool            bArgsOverlap      = a._argsFirst < b._argsFirst + b._argsWordCount && b._argsFirst < a._argsFirst + a._argsWordCount;
            SW_REQUIRE_FALSE( bParticlesOverlap || bArgsOverlap );
        }
    }
    pool.release( &device );
    SW_EXPECT_EQUAL( size_t{ kBuffersPerPage }, device._listDestroyedBuffer.size() );
}

/**
 * @brief [VFXEmitterBufferPoolTest] 뜨고 지는 효과가 돌려준 구간을 다시 쓰고, 빈 페이지 하나는 남아 버퍼를 다시 만들지 않는다
 * @details 변이: `releaseEmptyPages` 가 보통 페이지까지 놓으면 만든 수가 프레임마다 셋씩 는다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, FreedSpansAreReused )
{
    test::FakeRHIDevice  device;
    VFXEmitterBufferPool pool;
    for ( uint32 run = 0; run < 8; ++run )
    {
        VFXEmitterSpan emitterSpan{};
        SW_REQUIRE_TRUE( pool.tryAllocate( device, kSmallPool, kSmallArgsWords, emitterSpan ) );
        SW_EXPECT_EQUAL( 0u, emitterSpan._particleFirst );
        SW_EXPECT_EQUAL( 0u, emitterSpan._argsFirst );
        pool.free( emitterSpan );
        SW_EXPECT_TRUE( emitterSpan._pPage == nullptr );
        pool.free( emitterSpan ); // 받지 않은 구간은 아무 일도 하지 않는다
        pool.releaseEmptyPages( device );
    }
    SW_EXPECT_EQUAL( kBuffersPerPage, device._structuredCreateCount );
    SW_EXPECT_TRUE( device._listDestroyedBuffer.empty() );
    pool.release( &device );
}

/**
 * @brief [VFXEmitterBufferPoolTest] 한 페이지에 들지 않는 풀은 제 크기의 페이지를 받고, 비면 그 페이지만 놓는다
 * @details 변이: 보통 크기를 가리지 않고 남기면 큰 효과가 끝난 뒤에도 그 메모리가 남는다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, OversizedPoolGetsOwnPage )
{
    constexpr uint32     kLargePool = VFXEmitterBufferPool::kPageParticleCount * 5u;
    test::FakeRHIDevice  device;
    VFXEmitterBufferPool pool;
    VFXEmitterSpan       largeSpan{};
    VFXEmitterSpan       smallSpan{};
    SW_REQUIRE_TRUE( pool.tryAllocate( device, kSmallPool, kSmallArgsWords, smallSpan ) );
    SW_REQUIRE_TRUE( pool.tryAllocate( device, kLargePool, SW_VFX_ARGS_WORD_GROUP_FIRST( kLargePool ), largeSpan ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, pool.getPages().size() );
    SW_EXPECT_FALSE( largeSpan._pPage == smallSpan._pPage );
    SW_EXPECT_EQUAL( kLargePool, largeSpan._pPage->_particleBuffer._capacityElements );
    SW_EXPECT_EQUAL( kLargePool * SW_VFX_STATE_HALF_COUNT, largeSpan._pPage->_stateBuffer._capacityElements );

    pool.free( largeSpan );
    pool.free( smallSpan );
    pool.releaseEmptyPages( device );
    SW_REQUIRE_TRUE( pool.getPages().size() == 1 );
    SW_EXPECT_EQUAL( VFXEmitterBufferPool::kPageParticleCount, pool.getPages()[0]->_particleSpans.getCapacity() );
    SW_EXPECT_EQUAL( size_t{ kBuffersPerPage }, device._listDestroyedBuffer.size() );
    pool.release( &device );
}

/**
 * @brief [VFXEmitterBufferPoolTest] 버퍼 하나라도 만들지 못하면 페이지를 더하지 않고 만든 버퍼를 놓으며, 입자가 없는 요청은 페이지를 만들지 않는다
 * @details 변이: 반쪽 페이지를 남기면 다음 방출기가 없는 버퍼의 구간을 받는다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, FailedPageIsReleased )
{
    SW_EXPECT_LOG( "RHIStructuredBuffer.FailedCreateStructuredBuffer" );
    test::FakeRHIDevice  device;
    VFXEmitterBufferPool pool;
    VFXEmitterSpan       emitterSpan{};
    SW_EXPECT_FALSE( pool.tryAllocate( device, 0u, kSmallArgsWords, emitterSpan ) );
    SW_EXPECT_EQUAL( 0u, device._structuredCreateCount );

    device._failStructuredElementCount = VFXEmitterBufferPool::kPageParticleCount; // 렌더 입력만 실패한다(상태는 두 배, 인자는 단어 수)
    SW_EXPECT_FALSE( pool.tryAllocate( device, kSmallPool, kSmallArgsWords, emitterSpan ) );
    SW_EXPECT_TRUE( emitterSpan._pPage == nullptr );
    SW_EXPECT_TRUE( pool.getPages().empty() );
    SW_EXPECT_EQUAL( size_t{ kBuffersPerPage - 1u }, device._listDestroyedBuffer.size() );
}

/**
 * @brief [VFXEmitterBufferPoolTest] 표 칸은 시뮬레이션하는 페이지끼리, 읽기만 하는 페이지끼리 0 부터 센다
 * @details 변이: 한 줄로 세면 `IdleParticles` 의 칸 0 이 비어 그래프가 없는 등록을 본다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, FrameSlotsCountPerUse )
{
    test::FakeRHIDevice  device;
    VFXEmitterBufferPool pool;
    VFXEmitterSpan       arrSpan[4]{};
    for ( VFXEmitterSpan& emitterSpan : arrSpan )
    {
        SW_REQUIRE_TRUE( pool.tryAllocate( device, VFXEmitterBufferPool::kPageParticleCount, kSmallArgsWords, emitterSpan ) );
    }
    arrSpan[0]._pPage->_bRead      = SW_TRUE;
    arrSpan[1]._pPage->_bSimulated = SW_TRUE;
    arrSpan[1]._pPage->_bRead      = SW_TRUE; // 시뮬레이션한 페이지를 정렬이 읽어도 시뮬레이션 쪽이다
    arrSpan[3]._pPage->_bSimulated = SW_TRUE;
    pool.assignFrameSlots();
    SW_EXPECT_EQUAL( 0u, arrSpan[0]._pPage->_frameSlot );
    SW_EXPECT_EQUAL( 0u, arrSpan[1]._pPage->_frameSlot );
    SW_EXPECT_EQUAL( constant::InvalidIndex::kUint32, arrSpan[2]._pPage->_frameSlot );
    SW_EXPECT_EQUAL( 1u, arrSpan[3]._pPage->_frameSlot );
    pool.resetFrameUse();
    SW_EXPECT_EQUAL( constant::InvalidIndex::kUint32, arrSpan[1]._pPage->_frameSlot );
    pool.release( &device );
}

/**
 * @brief [VFXEmitterBufferPoolTest] 매개변수의 시작 위치 행이 다른 행과 겹치지 않고, 버퍼를 읽는 셰이더가 모두 그 시작을 더한다
 * @details 변이: 시작을 더하지 않는 셰이더가 하나라도 있으면 페이지의 첫 방출기 입자가 모든 방출기 자리에 나온다.
 */
SW_TEST_CASE( VFXEmitterBufferPoolTest, ShadersAddSpanStart )
{
    SW_EXPECT_TRUE( SW_VFX_PARAM_ROW_BUFFER < SW_VFX_PARAM_ROW_FIRST_STEP );
    SW_EXPECT_TRUE( SW_VFX_SORT_ROW_AXIS < SW_VFX_SORT_ROWS );
    SW_EXPECT_TRUE( SW_VFX_MESH_ROW_WORLD + 4u <= SW_VFX_MESH_ROW_BUFFER && SW_VFX_MESH_ROW_BUFFER < SW_VFX_MESH_ROW_FIRST_SLOT );

    const string simulateText = test::EngineShaderText::read( "effects/vfx_simulate.hlsl" );
    const string sortText     = test::EngineShaderText::read( "effects/vfx_particle_sort.hlsl" );
    const string meshText     = test::EngineShaderText::read( "effects/vfx_mesh_instance.hlsl" );
    const string drawText     = test::EngineShaderText::read( "surface/particle.hlsl" );
    SW_REQUIRE_FALSE( simulateText.empty() || sortText.empty() || meshText.empty() || drawText.empty() );
    SW_EXPECT_TRUE( StringUtil::contains( simulateText, "loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).x + stateHalf * poolSize" ) );
    SW_EXPECT_TRUE( StringUtil::contains( simulateText, "g_VFXParticlesRW[renderFirst + outputIndex]" ) );
    SW_EXPECT_FALSE( StringUtil::contains( simulateText, "currentHalf * poolSize" ) );
    SW_EXPECT_TRUE( StringUtil::contains( sortText, "g_VFXParticles[particleFirst + loadIndex]" ) );
    SW_EXPECT_TRUE( StringUtil::contains( sortText, "groupID.x * SW_VFX_SORT_ROWS" ) );
    SW_EXPECT_TRUE( StringUtil::contains( meshText, "g_VFXParticles[bufferRow.x + thread]" ) );
    SW_EXPECT_TRUE( StringUtil::contains( drawText, "g_SwParticles[draw._particleFirst + local]" ) );
}

SW_TEST_FILE_END()
