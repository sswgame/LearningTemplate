/**
 * @file WebGPURHIUtil.h
 * @brief WebGPU 백엔드 조각들이 함께 쓰는 변환 표 · 글 뷰 도우미입니다(형식 · 블렌드 · 비교 · 스텐실 · 위상 · 정점 형식).
 * @details 헤더는 `webgpu/webgpu.h`(webgpu-headers — Dawn 과 Emscripten 의 emdawnwebgpu 포트가 같은 헤더를 낸다)다. 판은 붙일 때 고정한다(docs/agents/Platform.md):
 *          콜백 모양(콜백 정보 구조체 + userdata 둘)과 `WGPUStringView` 는 2025 년 판 기준이다(기억). 판이 바뀌면 이 파일과 콜백을 받는 자리만 고친다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/RHIFormat.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/RHI/RHIVertexAttributeFormat.h"
#include "Engine/Graphics/RenderState/RenderState.h"

#include <webgpu/webgpu.h>

namespace sw
{
    /** @brief WebGPU 백엔드의 순수 변환입니다. 장치 상태를 모른다 — 장치가 고르는 대체(R16G16_SNORM · 깊이)는 `WebGPURHIDevice::toTextureFormat` 이 한다. */
    struct WebGPURHIUtil
    {
        /** @brief RHIFormat 하나의 WebGPU 형식입니다. 없는 형식은 `Undefined` 다(`supportsTextureFormat` 이 거짓). */
        struct TextureFormatRow
        {
            WGPUTextureFormat _wgpuFormat;
            WGPUFeatureName   _requiredFeature; ///< 이 형식에 필요한 장치 기능(없으면 `WGPUFeatureName_Force32` 을 "필요 없음" 으로 쓴다)
        };

        static constexpr WGPUFeatureName kNoFeature = WGPUFeatureName_Force32;

        // R16G16_SNORM 은 코어에 없다 — `texture-formats-tier1` 이 있으면 그대로, 없으면 장치가 RG16Float 로 만든다(`WebGPURHIDevice::toTextureFormat`).
        // D24S8 은 복사 원본이 될 수 없어 장치가 Depth32FloatStencil8 을 먼저 고른다. R32G32B32_FLOAT 는 텍스처 형식이 없다(Texture2D 가 네 채널로 편다).
        static constexpr auto kArrTextureFormatRow = makeKeyedEnumTable<RHIFormat, TextureFormatRow>( {
            {       RHIFormat::R8G8B8A8_UNORM,                                     { WGPUTextureFormat_RGBA8Unorm, kNoFeature }},
            {       RHIFormat::B8G8R8A8_UNORM,                                     { WGPUTextureFormat_BGRA8Unorm, kNoFeature }},
            {   RHIFormat::R16G16B16A16_FLOAT,                                    { WGPUTextureFormat_RGBA16Float, kNoFeature }},
            {    RHIFormat::D24_UNORM_S8_UINT,                            { WGPUTextureFormat_Depth24PlusStencil8, kNoFeature }},
            {      RHIFormat::R32G32B32_FLOAT,                                      { WGPUTextureFormat_Undefined, kNoFeature }},
            {         RHIFormat::R32G32_FLOAT,                                      { WGPUTextureFormat_RG32Float, kNoFeature }},
            {            RHIFormat::R32_FLOAT,                                       { WGPUTextureFormat_R32Float, kNoFeature }},
            {              RHIFormat::Unknown,                                      { WGPUTextureFormat_Undefined, kNoFeature }},
            {            RHIFormat::BC1_UNORM,         { WGPUTextureFormat_BC1RGBAUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC2_UNORM,         { WGPUTextureFormat_BC2RGBAUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC3_UNORM,         { WGPUTextureFormat_BC3RGBAUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC4_UNORM,            { WGPUTextureFormat_BC4RUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC5_UNORM,           { WGPUTextureFormat_BC5RGUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC7_UNORM,         { WGPUTextureFormat_BC7RGBAUnorm, WGPUFeatureName_TextureCompressionBC }},
            {            RHIFormat::BC6H_UF16,        { WGPUTextureFormat_BC6HRGBUfloat, WGPUFeatureName_TextureCompressionBC }},
            {             RHIFormat::R8_UNORM,                                        { WGPUTextureFormat_R8Unorm, kNoFeature }},
            {         RHIFormat::R16G16_SNORM,             { WGPUTextureFormat_RG16Snorm, WGPUFeatureName_TextureFormatsTier1 }},
            {       RHIFormat::ASTC_4x4_UNORM,       { WGPUTextureFormat_ASTC4x4Unorm, WGPUFeatureName_TextureCompressionASTC }},
            {     RHIFormat::ETC2_RGBA8_UNORM,     { WGPUTextureFormat_ETC2RGBA8Unorm, WGPUFeatureName_TextureCompressionETC2 }},
            {        RHIFormat::EAC_R11_UNORM,        { WGPUTextureFormat_EACR11Unorm, WGPUFeatureName_TextureCompressionETC2 }},
            {       RHIFormat::EAC_RG11_UNORM,       { WGPUTextureFormat_EACRG11Unorm, WGPUFeatureName_TextureCompressionETC2 }},
            {   RHIFormat::R32G32B32A32_FLOAT,                                    { WGPUTextureFormat_RGBA32Float, kNoFeature }},
            {         RHIFormat::R16G16_FLOAT,                                      { WGPUTextureFormat_RG16Float, kNoFeature }},
            {    RHIFormat::R10G10B10A2_UNORM,                                   { WGPUTextureFormat_RGB10A2Unorm, kNoFeature }},
            // sRGB 짝은 선형 짝과 같은 기능이 연다(WebGPU 명세 GPUTextureFormat 의 texture-compression-bc · etc2 · astc 묶음). 기능이 없으면 Undefined 라 변형을 고르지 않는다.
            {  RHIFormat::R8G8B8A8_UNORM_SRGB,                                 { WGPUTextureFormat_RGBA8UnormSrgb, kNoFeature }},
            {  RHIFormat::B8G8R8A8_UNORM_SRGB,                                 { WGPUTextureFormat_BGRA8UnormSrgb, kNoFeature }},
            {       RHIFormat::BC1_UNORM_SRGB,     { WGPUTextureFormat_BC1RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC }},
            {       RHIFormat::BC2_UNORM_SRGB,     { WGPUTextureFormat_BC2RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC }},
            {       RHIFormat::BC3_UNORM_SRGB,     { WGPUTextureFormat_BC3RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC }},
            {       RHIFormat::BC7_UNORM_SRGB,     { WGPUTextureFormat_BC7RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC }},
            {  RHIFormat::ASTC_4x4_UNORM_SRGB,   { WGPUTextureFormat_ASTC4x4UnormSrgb, WGPUFeatureName_TextureCompressionASTC }},
            {RHIFormat::ETC2_RGBA8_UNORM_SRGB, { WGPUTextureFormat_ETC2RGBA8UnormSrgb, WGPUFeatureName_TextureCompressionETC2 }},
        } );
        static_assert( RHIFormatInfo::isEverySRGBRowDistinct( kArrTextureFormatRow, &TextureFormatRow::_wgpuFormat, WGPUTextureFormat_Undefined ), "kArrTextureFormatRow: an sRGB row reuses its linear WGPUTextureFormat" );

        /** @brief 표의 줄입니다. 범위 밖이면 `Unknown` 줄입니다. */
        static const TextureFormatRow& findTextureFormatRow( RHIFormat format )
        {
            return format < RHIFormat::Count ? kArrTextureFormatRow[format] : kArrTextureFormatRow[RHIFormat::Unknown];
        }

        /** @brief 널 종료 글을 WebGPU 글 뷰로 만듭니다. */
        static WGPUStringView toStringView( const utf8* pText ) { return WGPUStringView{ pText, WGPU_STRLEN }; }
        /** @brief 글 뷰를 그대로 넘깁니다(길이를 아는 글). */
        static WGPUStringView toStringView( string_view text ) { return WGPUStringView{ text.data(), text.size() }; }
        /** @brief WebGPU 가 준 글 뷰를 엔진 글로 읽습니다. */
        static string_view fromStringView( WGPUStringView view )
        {
            if ( view.data == nullptr )
                return {};
            return view.length == WGPU_STRLEN ? string_view( view.data ) : string_view( view.data, view.length );
        }

        static constexpr auto kArrBlendFactor      = makeKeyedEnumTable<BlendFactor, WGPUBlendFactor>( {
            {               BlendFactor::Zero,              WGPUBlendFactor_Zero},
            {                BlendFactor::One,               WGPUBlendFactor_One},
            {           BlendFactor::SrcColor,               WGPUBlendFactor_Src},
            {     BlendFactor::InvSourceColor,       WGPUBlendFactor_OneMinusSrc},
            {           BlendFactor::SrcAlpha,          WGPUBlendFactor_SrcAlpha},
            {     BlendFactor::InvSourceAlpha,  WGPUBlendFactor_OneMinusSrcAlpha},
            {           BlendFactor::DstColor,               WGPUBlendFactor_Dst},
            {BlendFactor::InvDestinationColor,       WGPUBlendFactor_OneMinusDst},
            {           BlendFactor::DstAlpha,          WGPUBlendFactor_DstAlpha},
            {BlendFactor::InvDestinationAlpha,  WGPUBlendFactor_OneMinusDstAlpha},
            {   BlendFactor::SrcAlphaSaturate, WGPUBlendFactor_SrcAlphaSaturated},
        } );
        static constexpr auto kArrBlendOperation   = makeKeyedEnumTable<BlendOp, WGPUBlendOperation>( {
            {            BlendOp::Add,             WGPUBlendOperation_Add},
            {       BlendOp::Subtract,        WGPUBlendOperation_Subtract},
            {BlendOp::ReverseSubtract, WGPUBlendOperation_ReverseSubtract},
            {            BlendOp::Min,             WGPUBlendOperation_Min},
            {            BlendOp::Max,             WGPUBlendOperation_Max},
        } );
        static constexpr auto kArrCompareFunction  = makeKeyedEnumTable<CompareOp, WGPUCompareFunction>( {
            {       CompareOp::Never,        WGPUCompareFunction_Never},
            {        CompareOp::Less,         WGPUCompareFunction_Less},
            {       CompareOp::Equal,        WGPUCompareFunction_Equal},
            {   CompareOp::LessEqual,    WGPUCompareFunction_LessEqual},
            {     CompareOp::Greater,      WGPUCompareFunction_Greater},
            {    CompareOp::NotEqual,     WGPUCompareFunction_NotEqual},
            {CompareOp::GreaterEqual, WGPUCompareFunction_GreaterEqual},
            {      CompareOp::Always,       WGPUCompareFunction_Always},
        } );
        static constexpr auto kArrStencilOperation = makeKeyedEnumTable<StencilOp, WGPUStencilOperation>( {
            {          StencilOp::Keep,           WGPUStencilOperation_Keep},
            {          StencilOp::Zero,           WGPUStencilOperation_Zero},
            {       StencilOp::Replace,        WGPUStencilOperation_Replace},
            {StencilOp::IncrementClamp, WGPUStencilOperation_IncrementClamp},
            {StencilOp::DecrementClamp, WGPUStencilOperation_DecrementClamp},
            {        StencilOp::Invert,         WGPUStencilOperation_Invert},
            { StencilOp::IncrementWrap,  WGPUStencilOperation_IncrementWrap},
            { StencilOp::DecrementWrap,  WGPUStencilOperation_DecrementWrap},
        } );
        static constexpr auto kArrCullMode         = makeKeyedEnumTable<CullMode, WGPUCullMode>( {
            { CullMode::None,  WGPUCullMode_None},
            {CullMode::Front, WGPUCullMode_Front},
            { CullMode::Back,  WGPUCullMode_Back},
        } );
        /** @brief 패치 리스트는 WebGPU 에 없다 — 테셀레이션 PSO 는 만들기 전에 거른다(`WebGPURHIDevice::createPipelineState`). 표 칸은 삼각형 리스트로 둔다. */
        static constexpr auto kArrTopology     = makeKeyedEnumTable<RHIPrimitiveTopology, WGPUPrimitiveTopology>( {
            {RHIPrimitiveTopology::TriangleList, WGPUPrimitiveTopology_TriangleList},
            {    RHIPrimitiveTopology::LineList,     WGPUPrimitiveTopology_LineList},
            {   RHIPrimitiveTopology::PointList,    WGPUPrimitiveTopology_PointList},
            {  RHIPrimitiveTopology::PatchList3, WGPUPrimitiveTopology_TriangleList},
        } );
        static constexpr auto kArrVertexFormat = makeKeyedEnumTable<RHIVertexAttributeFormat, WGPUVertexFormat>( {
            {  RHIVertexAttributeFormat::Float2, WGPUVertexFormat_Float32x2},
            {  RHIVertexAttributeFormat::Float3, WGPUVertexFormat_Float32x3},
            {  RHIVertexAttributeFormat::Float4, WGPUVertexFormat_Float32x4},
            {   RHIVertexAttributeFormat::Uint1,    WGPUVertexFormat_Uint32},
            {RHIVertexAttributeFormat::Snorm8x4,  WGPUVertexFormat_Snorm8x4},
            {   RHIVertexAttributeFormat::Half4, WGPUVertexFormat_Float16x4},
        } );

        static WGPUBlendFactor      toBlendFactor( BlendFactor factor ) { return kArrBlendFactor[factor]; }
        static WGPUBlendOperation   toBlendOperation( BlendOp op ) { return kArrBlendOperation[op]; }
        static WGPUCompareFunction  toCompareFunction( CompareOp func ) { return kArrCompareFunction[func]; }
        static WGPUStencilOperation toStencilOperation( StencilOp op ) { return kArrStencilOperation[op]; }
        static WGPUCullMode         toCullMode( CullMode mode ) { return kArrCullMode[mode]; }

        /** @brief 앞면 감기입니다. WebGPU 의 NDC · 프레임버퍼는 D3D 와 같은 방향이라 그대로 옮긴다(GL 처럼 뒤집지 않는다). */
        static WGPUFrontFace toFrontFace( FrontFace face ) { return face == FrontFace::Clockwise ? WGPUFrontFace_CW : WGPUFrontFace_CCW; }

        static WGPUPrimitiveTopology toTopology( RHIPrimitiveTopology topology ) { return kArrTopology[topology]; }
        static WGPUVertexFormat      toVertexFormat( RHIVertexAttributeFormat format ) { return kArrVertexFormat[format]; }

        static WGPULoadOp toLoadOp( RHIRenderPassLoadOp op )
        {
            // WebGPU 에는 DontCare 가 없다 — 지우는 것이 가장 싸다(타일 GPU 가 이전 내용을 읽지 않는다).
            return op == RHIRenderPassLoadOp::Load ? WGPULoadOp_Load : WGPULoadOp_Clear;
        }

        static WGPUStoreOp toStoreOp( RHIRenderPassStoreOp op ) { return op == RHIRenderPassStoreOp::Store ? WGPUStoreOp_Store : WGPUStoreOp_Discard; }
    };
} // namespace sw
