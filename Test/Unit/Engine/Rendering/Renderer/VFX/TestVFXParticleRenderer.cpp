#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "shared/effects/vfx_simulate.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"

SW_TEST_FILE_BEGIN( TestVFXParticleRenderer )

// 입자 그리기의 셰이더 계약 — 순서 목록 슬롯이 띠(t4..)와 겹치지 않고, 플래그 칸의 순서 구간 비트가 C++ 과 particle.hlsl 에서 같다.

using namespace sw;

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
    // 담기 · 풀기는 C++ 와 셰이더가 함께 컴파일한다(vfx_simulate.h). 묶은 값이 되돌아오고 셰이더가 그 풀기를 부르는지 본다.
    using Packing                    = shadermath::ParticleFlagPacking;
    constexpr uint32 kLastOrderStart = 0xFFFFFFFFu >> SW_PARTICLE_ORDER_SHIFT;
    const uint32     flags           = Packing::pack( SW_PARTICLE_FLAG_RIBBON, SW_PARTICLE_ALIGNMENT_MASK, kLastOrderStart );
    SW_EXPECT_EQUAL( SW_PARTICLE_FLAG_RIBBON, flags & ( SW_PARTICLE_FLAG_ADDITIVE | SW_PARTICLE_FLAG_RIBBON ) );
    SW_EXPECT_EQUAL( SW_PARTICLE_ALIGNMENT_MASK, Packing::unpackAlignment( flags ) );
    SW_EXPECT_EQUAL( kLastOrderStart, Packing::unpackOrderStart( flags ) );
    SW_EXPECT_TRUE( Packing::canPackOrderStart( kLastOrderStart ) );
    SW_EXPECT_FALSE( Packing::canPackOrderStart( kLastOrderStart + 1u ) );
    SW_EXPECT_TRUE( particleText.find( "ParticleFlagPacking::unpackOrderStart(" ) != string::npos );
}

/** @brief [VFXParticleRendererTest] GPU 정렬 한도(C++ 로드 검사)와 정렬 셰이더의 워크그룹 크기가 같고, 셰이더의 모드 값이 VFXSortMode 와 같다(정렬 셰이더 계약). */
SW_TEST_CASE( VFXParticleRendererTest, GPUSortLimitMatchesShader )
{
    const string sortText = test::EngineShaderText::read( "effects/vfx_particle_sort.hlsl" );
    SW_REQUIRE_FALSE( sortText.empty() );
    // 한도는 C++ 와 셰이더가 binding_slots.h 의 같은 정의를 받는다. 정렬 셰이더가 그 정의를 넘기는지만 본다.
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

SW_TEST_FILE_END()
