#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/WebGPUShaderContainer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWebGPUShaderContainer )

using namespace sw;

// WebGPU 셰이더 꾸러미(WebGPUShaderContainer) — 손으로 짠 바이트와 WGSL 글로 본다. Tint · 장치 없음.

/**
 * @brief [WebGPUShaderContainerTest] 묶은 SPIR-V 와 WGSL 을 그대로 다시 찾고, 꾸러미가 아닌 바이트 · 잘린 꾸러미는 거절한다
 */
SW_TEST_CASE( WebGPUShaderContainerTest, PackRoundTripsAndRejectsTruncatedBytes )
{
    const uint8       arrSPIRV[] = { 0x03, 0x02, 0x23, 0x07, 0x11, 0x22, 0x33, 0x44 };
    const string_view wgsl       = "@vertex fn VSMain() -> @builtin(position) vec4f { return vec4f(); }";
    vector<uint8>     container;
    WebGPUShaderContainer::pack( arrSPIRV, wgsl, container );

    vector_reference<const uint8> spirv;
    string_view                   foundWgsl;
    SW_REQUIRE_TRUE( WebGPUShaderContainer::tryGetSPIRV( container, spirv ) );
    SW_REQUIRE_TRUE( WebGPUShaderContainer::tryGetWgsl( container, foundWgsl ) );
    SW_EXPECT_EQUAL( sizeof( arrSPIRV ), spirv.size() );
    SW_EXPECT_TRUE( spirv[0] == 0x03 && spirv[7] == 0x44 );
    SW_EXPECT_TRUE( foundWgsl == wgsl );

    vector<uint8> truncated( container.begin(), container.end() - 1 );
    SW_EXPECT_FALSE( WebGPUShaderContainer::tryGetWgsl( truncated, foundWgsl ) );
    SW_EXPECT_FALSE( WebGPUShaderContainer::tryGetSPIRV( vector<uint8>( arrSPIRV, arrSPIRV + sizeof( arrSPIRV ) ), spirv ) );
}

/**
 * @brief [WebGPUShaderContainerTest] 그룹 0 의 바인딩 번호만 오름차순 · 중복 없이 모으고, 다른 그룹과 깨진 속성은 건너뛴다
 */
SW_TEST_CASE( WebGPUShaderContainerTest, CollectBindingsReadsGroupZeroOnly )
{
    const string_view wgsl = "@group(0) @binding(68) var<storage, read> g_SwInstances : S;\n"
                             "@group( 0 ) @binding( 2 ) var<uniform> SwRootConstants : R;\n"
                             "@group(1) @binding(5) var other : texture_2d<f32>;\n"
                             "@group(0) @binding(137) var g_SwSampler0 : sampler;\n"
                             "@group(0) @binding(68) var<storage, read> again : S;\n"
                             "@group(0) @binding() var broken : sampler;\n";
    vector<WebGPUShaderContainer::Binding> listBinding;
    SW_REQUIRE_TRUE( WebGPUShaderContainer::collectBindings( wgsl, listBinding ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listBinding.size() );
    SW_EXPECT_EQUAL( 2u, listBinding[0]._binding );
    SW_EXPECT_EQUAL( 68u, listBinding[1]._binding );
    SW_EXPECT_EQUAL( 137u, listBinding[2]._binding );
}

/**
 * @brief [WebGPUShaderContainerTest] 선언의 주소 공간 · 접근 · 텍스처 형식을 레이아웃 종류로 읽고, 모르는 선언은 오류로 멈춘다
 */
SW_TEST_CASE( WebGPUShaderContainerTest, CollectBindingsReadsDeclarationTypes )
{
    using Binding          = WebGPUShaderContainer::Binding;
    const string_view wgsl = "@group(0) @binding(0) var<uniform> x_12 : PassCB;\n"
                             "@group(0) @binding(4) var<storage> x_20 : S;\n"
                             "@group(0) @binding(5) var<storage, read_write> x_21 : S;\n"
                             "@group(0) @binding(32) var t_albedo : texture_2d_array<f32>;\n"
                             "@group(0) @binding(33) var t_index : texture_2d<u32>;\n"
                             "@group(0) @binding(34) var t_shadow : texture_depth_2d;\n"
                             "@group(0) @binding(35) var t_msaa : texture_multisampled_2d<f32>;\n"
                             "@group(0) @binding(48) var s_shadow : sampler_comparison;\n"
                             "@group(0) @binding(70) var u_image : texture_storage_2d<rgba16float, write>;\n";
    vector<Binding>   listBinding;
    SW_REQUIRE_TRUE( WebGPUShaderContainer::collectBindings( wgsl, listBinding ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 9 }, listBinding.size() );
    SW_EXPECT_TRUE( listBinding[0]._type == Binding::Type::UniformBuffer );
    SW_EXPECT_TRUE( listBinding[1]._type == Binding::Type::ReadOnlyStorageBuffer );
    SW_EXPECT_TRUE( listBinding[2]._type == Binding::Type::StorageBuffer );
    SW_EXPECT_TRUE( listBinding[3]._type == Binding::Type::Texture && listBinding[3]._dimension == Binding::Dimension::D2Array && listBinding[3]._sampleType == Binding::SampleType::Float );
    SW_EXPECT_TRUE( listBinding[4]._type == Binding::Type::Texture && listBinding[4]._sampleType == Binding::SampleType::UnsignedInt );
    SW_EXPECT_TRUE( listBinding[5]._type == Binding::Type::DepthTexture && listBinding[5]._dimension == Binding::Dimension::D2 );
    SW_EXPECT_TRUE( listBinding[6]._type == Binding::Type::Texture && listBinding[6]._bMultisample != SW_FALSE );
    SW_EXPECT_TRUE( listBinding[7]._type == Binding::Type::ComparisonSampler );
    SW_EXPECT_TRUE( listBinding[8]._type == Binding::Type::StorageTexture && listBinding[8]._access == Binding::Access::Write );
    SW_EXPECT_TRUE( listBinding[8]._texelFormat == "rgba16float" );

    SW_EXPECT_FALSE( WebGPUShaderContainer::collectBindings( "@group(0) @binding(1) var t : texture_external;\n", listBinding ).has_value() );
    SW_EXPECT_FALSE( WebGPUShaderContainer::collectBindings( "@group(0) @binding(1) var<workgroup> w : f32;\n", listBinding ).has_value() );
}

/**
 * @brief [WebGPUShaderContainerTest] 읽고 쓰는 저장 텍스처는 r32 형식만 통과하고, 쓰기만 · 읽기만 하는 것은 형식을 가리지 않는다
 */
SW_TEST_CASE( WebGPUShaderContainerTest, ReadWriteStorageTextureRequiresR32Format )
{
    SW_EXPECT_TRUE( WebGPUShaderContainer::validateStorageAccess( "@group(0) @binding(70) var a : texture_storage_2d<r32float, read_write>;\n"
                                                                  "@group(0) @binding(71) var b : texture_storage_2d<rgba16float, write>;\n"
                                                                  "@group(0) @binding(72) var c : texture_storage_2d<rgba32float, read>;\n" )
                        .has_value() );
    SW_EXPECT_FALSE( WebGPUShaderContainer::validateStorageAccess( "@group(0) @binding(70) var a : texture_storage_2d<rgba16float, read_write>;\n" ).has_value() );
}

SW_TEST_FILE_END()
