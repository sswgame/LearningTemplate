#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Renderer/VFX/VFXParticleRenderer.h"
#include "Engine/VFX/VFXEffectDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVFXParticleRenderer )

// 입자 그리기의 셰이더 계약(PS-2) — 순서 목록 슬롯이 띠(t4..)와 겹치지 않고, 플래그 칸의 순서 구간 비트가 C++ 과 particle.hlsl 에서 같다.

using namespace sw;

namespace
{
    /** @brief @p text 에서 @p name 뒤의 값(공백 다음 첫 토큰 — `#define 이름 값` · `이름 = 값u;`)을 읽습니다. 정렬 공백은 포매터가 바꾸므로 토큰만 본다. */
    string findTokenAfter( const string& text, const string& name )
    {
        const size_t namePosition = text.find( name );
        if ( namePosition == string::npos )
            return string{};
        size_t cursor = namePosition + name.size();
        const auto isSeparator = []( utf8 character )
        { return character == ' ' || character == '='; };
        const auto isValueChar = []( utf8 character )
        { return character > ' ' && character != ';'; };
        while ( cursor < text.size() && isSeparator( text[cursor] ) )
        {
            ++cursor;
        }
        size_t end = cursor;
        while ( end < text.size() && isValueChar( text[end] ) ) // 공백 · 줄 끝(제어 문자)에서 멈춘다
        {
            ++end;
        }
        return text.substr( cursor, end - cursor );
    }

    string readEngineShader( const utf8* pFileName )
    {
        const AbsolutePath projectRoot = ProcessRoots::get()._project;
        string             text;
        if ( projectRoot.empty() == false )
            std::ignore = FileUtil::readTextFile( projectRoot.join( "Content/engine/shaders" ).join( pFileName ), text ).has_value();
        return text;
    }
} // namespace

/** @brief [VFXParticleRendererTest] 순서 목록은 비어 있던 t0..t3 의 칸이고, particle.hlsl 이 그 슬롯 · 이름으로 선언하고 같은 비트에서 구간을 읽는다. */
SW_TEST_CASE( VFXParticleRendererTest, ShaderReadsOrderRangeFromFlags )
{
    SW_EXPECT_TRUE( shaderslot::kParticleOrderBuffer < shaderslot::kInstanceBuffer );
    SW_EXPECT_TRUE( shaderslot::kParticleOrderBuffer < shaderslot::kSRVSlotCount );

    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    SW_REQUIRE_FALSE( projectRoot.empty() );
    string particleText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( projectRoot.join( "Content/engine/shaders/particle.hlsl" ), particleText ).has_value() );
    fixed_string<constant::buffer::kMax128> declaration;
    declaration.assignFormatTruncated( "SW_DECLARE_STRUCTURED_BUFFER( uint, %#, SW_SLOT_PARTICLE_ORDER_SRV );", shaderslot::resname::kParticleOrder );
    SW_EXPECT_TRUE( particleText.find( declaration.c_str() ) != string::npos );
    // 비트 값은 C++ 와 셰이더가 binding_slots.hlsli 의 같은 정의를 받는다. 셰이더 상수가 그 정의를 읽는지만 본다.
    SW_EXPECT_TRUE_MSG( findTokenAfter( particleText, "static const uint kParticleOrderShift" ) == "SW_PARTICLE_ORDER_SHIFT",
                        "particle.hlsl kParticleOrderShift must read SW_PARTICLE_ORDER_SHIFT like VFXParticleRenderer::kRootFlagOrderShift" );
}

/** @brief [VFXParticleRendererTest] GPU 정렬 한도(C++ 로드 검사)와 정렬 셰이더의 워크그룹 크기가 같고, 셰이더의 모드 값이 VFXSortMode 와 같다(PS-3 계약). */
SW_TEST_CASE( VFXParticleRendererTest, GPUSortLimitMatchesShader )
{
    const string sortText = readEngineShader( "vfx_particle_sort.hlsl" );
    SW_REQUIRE_FALSE( sortText.empty() );
    // 한도는 C++ 와 셰이더가 binding_slots.hlsli 의 같은 정의를 받는다. 정렬 셰이더가 그 정의를 넘기는지만 본다.
    SW_EXPECT_TRUE( findTokenAfter( sortText, "#define SW_SORT_MAX_ELEMENTS" ) == "SW_GPU_SORT_GROUP_ELEMENTS" );
    fixed_string<constant::buffer::kMax32> expected;
    expected.assignFormat( "%#u", static_cast<uint32>( VFXSortMode::ViewDepth ) );
    SW_EXPECT_TRUE( findTokenAfter( sortText, "static const uint kVFXSortViewDepth" ) == expected.view() );
    expected.assignFormat( "%#u", static_cast<uint32>( VFXSortMode::OldestFirst ) );
    SW_EXPECT_TRUE( findTokenAfter( sortText, "static const uint kVFXSortOldestFirst" ) == expected.view() );
    expected.assignFormat( "%#u", static_cast<uint32>( VFXSortMode::YoungestFirst ) );
    SW_EXPECT_TRUE( findTokenAfter( sortText, "static const uint kVFXSortYoungestFirst" ) == expected.view() );
    // 입자 번호 칸(9 비트)이 한도를 담는다.
    SW_EXPECT_TRUE( VFXEmitterDef::kMaxGPUSortedParticles <= ( 1u << 9u ) );
}

/** @brief [VFXParticleRendererTest] 입자가 둘 못 되는 띠는 인스턴스 0 이다(`count - 1` 언더플로로 2^32 - 1 인스턴스를 그리지 않는다). */
SW_TEST_CASE( VFXParticleRendererTest, RibbonWithFewParticlesDrawsNothing )
{
    SW_EXPECT_EQUAL( VFXParticleRenderer::computeCPUInstanceCount( true, 0u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRenderer::computeCPUInstanceCount( true, 1u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRenderer::computeCPUInstanceCount( true, 5u ), 4u );
    SW_EXPECT_EQUAL( VFXParticleRenderer::computeCPUInstanceCount( false, 0u ), 0u );
    SW_EXPECT_EQUAL( VFXParticleRenderer::computeCPUInstanceCount( false, 5u ), 5u );
}

SW_TEST_FILE_END()
