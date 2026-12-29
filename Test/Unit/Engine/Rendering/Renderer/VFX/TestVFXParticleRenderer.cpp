#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Renderer/VFX/VFXParticleRenderer.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestVFXParticleRenderer )

// 입자 그리기의 셰이더 계약(PS-2) — 순서 목록 슬롯이 띠(t4..)와 겹치지 않고, 플래그 칸의 순서 구간 비트가 C++ 과 particle.hlsl 에서 같다.

using namespace sw;

namespace
{
    /** @struct VFXParticleRendererTestAccess @brief `VFXParticleRenderer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VFXParticleRendererTestAccess
    {
        static constexpr const utf8* kComputeCPUInstanceCount = "computeCPUInstanceCount";
        static constexpr const utf8* kCopyCPUParticles = "copyCPUParticles";

        static uint32 computeCPUInstanceCount( bool bRibbon, uint32 particleCount ) { return test::ReflectedMethod<uint32( bool, uint32 )>::callStatic<VFXParticleRenderer>( kComputeCPUInstanceCount, bRibbon, particleCount ); }
        static void   copyCPUParticles( const vector<GPUParticleBatch>& listBatch, const vector<uint32>& listBatchBase, GPUParticle* pDestination ) { test::ReflectedMethod<void( const vector<GPUParticleBatch>&, const vector<uint32>&, GPUParticle* )>::callStatic<VFXParticleRenderer>( kCopyCPUParticles, listBatch, listBatchBase, pDestination ); }
    };
} // namespace

/** @brief [VFXParticleRendererTest] 순서 목록은 비어 있던 t0..t3 의 칸이고, particle.hlsl 이 그 슬롯 · 이름으로 선언하고 같은 비트에서 구간을 읽는다. */
SW_TEST_CASE( VFXParticleRendererTest, ShaderReadsOrderRangeFromFlags )
{
    SW_EXPECT_TRUE( shaderslot::kParticleOrderBuffer < shaderslot::kInstanceBuffer );
    SW_EXPECT_TRUE( shaderslot::kParticleOrderBuffer < shaderslot::kSRVSlotCount );

    const string particleText = test::EngineShaderText::read( "surface/particle.hlsl" );
    SW_REQUIRE_FALSE( particleText.empty() );
    fixed_string<constant::buffer::kMax128> declaration;
    formatstring( declaration, "SW_DECLARE_STRUCTURED_BUFFER( uint, %#, SW_SLOT_PARTICLE_ORDER_SRV );", shaderslot::resname::kParticleOrder );
    SW_EXPECT_TRUE( particleText.find( declaration.c_str() ) != string::npos );
    // 비트 값은 C++ 와 셰이더가 binding_slots.hlsli 의 같은 정의를 받는다. 셰이더 상수가 그 정의를 읽는지만 본다.
    SW_EXPECT_TRUE_MSG( test::EngineShaderText::findTokenAfter(particleText, "static const uint kParticleOrderShift" ) == "SW_PARTICLE_ORDER_SHIFT",
                        "particle.hlsl kParticleOrderShift must read SW_PARTICLE_ORDER_SHIFT like VFXParticleRenderer::kRootFlagOrderShift" );
}

/** @brief [VFXParticleRendererTest] GPU 정렬 한도(C++ 로드 검사)와 정렬 셰이더의 워크그룹 크기가 같고, 셰이더의 모드 값이 VFXSortMode 와 같다(PS-3 계약). */
SW_TEST_CASE( VFXParticleRendererTest, GPUSortLimitMatchesShader )
{
    const string sortText = test::EngineShaderText::read( "effects/vfx_particle_sort.hlsl" );
    SW_REQUIRE_FALSE( sortText.empty() );
    // 한도는 C++ 와 셰이더가 binding_slots.hlsli 의 같은 정의를 받는다. 정렬 셰이더가 그 정의를 넘기는지만 본다.
    SW_EXPECT_TRUE( test::EngineShaderText::findTokenAfter(sortText, "#define SW_SORT_MAX_ELEMENTS" ) == "SW_GPU_SORT_GROUP_ELEMENTS" );
    fixed_string<constant::buffer::kMax32> expected;
    formatstring( expected, "%#u", static_cast<uint32>( VFXSortMode::ViewDepth ) );
    SW_EXPECT_TRUE( test::EngineShaderText::findTokenAfter(sortText, "static const uint kVFXSortViewDepth" ) == expected.view() );
    formatstring( expected, "%#u", static_cast<uint32>( VFXSortMode::OldestFirst ) );
    SW_EXPECT_TRUE( test::EngineShaderText::findTokenAfter(sortText, "static const uint kVFXSortOldestFirst" ) == expected.view() );
    formatstring( expected, "%#u", static_cast<uint32>( VFXSortMode::YoungestFirst ) );
    SW_EXPECT_TRUE( test::EngineShaderText::findTokenAfter(sortText, "static const uint kVFXSortYoungestFirst" ) == expected.view() );
    // 입자 번호 칸(9 비트)이 한도를 담는다.
    SW_EXPECT_TRUE( VFXEmitterDef::kMaxGPUSortedParticles <= ( 1u << 9u ) );
}

/** @brief [VFXParticleRendererTest] 입자가 둘 못 되는 띠는 인스턴스 0 이다(`count - 1` 언더플로로 2^32 - 1 인스턴스를 그리지 않는다). */
SW_TEST_CASE( VFXParticleRendererTest, RibbonWithFewParticlesDrawsNothing )
{
    SW_EXPECT_EQUAL( VFXParticleRendererTestAccess::computeCPUInstanceCount( true, 0u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRendererTestAccess::computeCPUInstanceCount( true, 1u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRendererTestAccess::computeCPUInstanceCount( true, 5u ), 4u );
    SW_EXPECT_EQUAL( VFXParticleRendererTestAccess::computeCPUInstanceCount( false, 0u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRendererTestAccess::computeCPUInstanceCount( false, 5u ), 5u );
}

/**
 * @brief [VFXParticleRendererTest] CPU 방출기의 입자는 넘겨받은 그 방출기의 시작 칸에 쓰이고 GPU 방출기는 쓰지 않는다 — 시작 칸은 그리기 기록을 만든 쪽 하나가 정한다
 * @details 업로드 메모리에 바로 쓰는 본문(`RHIStructuredBuffer::fill`)이라 이어 붙인 사본이 따로 없다. 변이: 쓰는 쪽이 시작 칸을 다시 누적하면 방출기 차례로 놓여 그리기 기록의 구간과 어긋난다.
 */
SW_TEST_CASE( VFXParticleRendererTest, CPUParticlesAreCopiedToTheirBatchBase )
{
    // 입자마다 위치 x 에 제 번호를 적는다
    const auto makeCPUBatch = []( uint32 firstNumber, uint32 count )
    {
        vector<GPUParticle> listParticle( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            listParticle[index]._positionSize._x = static_cast<float32>( firstNumber + index );
        }
        GPUParticleBatch batch;
        batch._source = GPUParticleBatch::Source{ make_shared<const vector<GPUParticle>>( listParticle ) };
        return batch;
    };
    vector<GPUParticleBatch> listBatch;
    listBatch.push_back( makeCPUBatch( 0u, 2u ) );
    GPUParticleBatch gpuBatch;
    gpuBatch._source = GPUParticleBatch::Source{ VFXGPUEmitterRequest{} };
    listBatch.push_back( gpuBatch );
    listBatch.push_back( makeCPUBatch( 2u, 3u ) );

    constexpr uint32    kParticleCount = 5u;
    vector<GPUParticle> listCopied( kParticleCount + 1u ); // 끝 칸은 넘겨 쓰는지 본다
    listCopied[kParticleCount]._positionSize._x = -1.0f;
    // 방출기 차례와 다른 시작 칸: 첫 방출기는 3 부터, 셋째는 0 부터다
    vector<uint32> listBatchBase;
    listBatchBase.push_back( 3u );
    listBatchBase.push_back( constant::invalid_index::kUint32 );
    listBatchBase.push_back( 0u );
    VFXParticleRendererTestAccess::copyCPUParticles( listBatch, listBatchBase, listCopied.data() );
    const uint32 arrExpected[kParticleCount] = { 2u, 3u, 4u, 0u, 1u };
    for ( uint32 index = 0; index < kParticleCount; ++index )
    {
        SW_EXPECT_EQUAL( arrExpected[index], static_cast<uint32>( listCopied[index]._positionSize._x ) );
    }
    SW_EXPECT_TRUE( listCopied[kParticleCount]._positionSize._x < 0.0f );
}

SW_TEST_FILE_END()
