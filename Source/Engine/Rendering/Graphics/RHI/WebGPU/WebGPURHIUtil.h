/**
 * @file WebGPURHIUtil.h
 * @brief WebGPU 백엔드 조각들이 함께 쓰는 변환 표 · 글 뷰 도우미입니다(형식 · 블렌드 · 비교 · 스텐실 · 위상 · 정점 형식).
 * @details 헤더는 `webgpu/webgpu.h`(webgpu-headers — Dawn 과 Emscripten 의 emdawnwebgpu 포트가 같은 헤더를 낸다)다. 판은 붙일 때 고정한다(docs/agents/Platform.md):
 *          콜백 모양(콜백 정보 구조체 + userdata 둘)과 `WGPUStringView` 는 2025 년 판 기준이다(기억). 판이 바뀌면 이 파일과 콜백을 받는 자리만 고친다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHIVertexAttributeFormat.h"

#include <webgpu/webgpu.h>

namespace sw
{
    /**
     * @brief WebGPU 핸들 하나의 참조를 놓습니다(`WebGPUOwned` 의 해제자). 핸들 종류마다 놓는 함수가 달라 오버로드 한 벌로 모았다 — `unique_ptr` 는 널을 해제자에 넘기지 않으므로 널 검사가 없다.
     * @details 참조 세기 규칙(AddRef · Release)과 "장치의 마지막 참조를 놓으면 `wgpuDeviceDestroy` 도 한다" 는 webgpu.h 의 `WGPUDevice` 주석을 따른다
     *          (https://raw.githubusercontent.com/webgpu-native/webgpu-headers/main/webgpu.h). 패스 인코더는 닫지 않고 놓으면 명령 인코더가 무효가 되므로(https://www.w3.org/TR/webgpu/#dom-gpurenderpassencoder-end)
     *          놓기가 닫기를 겸한다 — 열린 채 놓는 길이 없다. 버퍼 · 텍스처의 `Destroy`(메모리를 바로 돌려줌)는 쓰는 자리가 다르므로 부르는 쪽이 놓기 앞에서 한다.
     */
    struct WebGPUHandleRelease
    {
        void operator()( WGPUAdapter handle ) const { wgpuAdapterRelease( handle ); }
        void operator()( WGPUBindGroup handle ) const { wgpuBindGroupRelease( handle ); }
        void operator()( WGPUBindGroupLayout handle ) const { wgpuBindGroupLayoutRelease( handle ); }
        void operator()( WGPUBuffer handle ) const { wgpuBufferRelease( handle ); }
        void operator()( WGPUCommandBuffer handle ) const { wgpuCommandBufferRelease( handle ); }
        void operator()( WGPUCommandEncoder handle ) const { wgpuCommandEncoderRelease( handle ); }
        void operator()( WGPUComputePassEncoder handle ) const
        {
            wgpuComputePassEncoderEnd( handle );
            wgpuComputePassEncoderRelease( handle );
        }
        void operator()( WGPUComputePipeline handle ) const { wgpuComputePipelineRelease( handle ); }
        void operator()( WGPUDevice handle ) const { wgpuDeviceRelease( handle ); }
        void operator()( WGPUInstance handle ) const { wgpuInstanceRelease( handle ); }
        void operator()( WGPUPipelineLayout handle ) const { wgpuPipelineLayoutRelease( handle ); }
        void operator()( WGPUQuerySet handle ) const { wgpuQuerySetRelease( handle ); }
        void operator()( WGPUQueue handle ) const { wgpuQueueRelease( handle ); }
        void operator()( WGPURenderPassEncoder handle ) const
        {
            wgpuRenderPassEncoderEnd( handle );
            wgpuRenderPassEncoderRelease( handle );
        }
        void operator()( WGPURenderPipeline handle ) const { wgpuRenderPipelineRelease( handle ); }
        void operator()( WGPUSampler handle ) const { wgpuSamplerRelease( handle ); }
        void operator()( WGPUShaderModule handle ) const { wgpuShaderModuleRelease( handle ); }
        void operator()( WGPUSurface handle ) const { wgpuSurfaceRelease( handle ); }
        void operator()( WGPUTexture handle ) const { wgpuTextureRelease( handle ); }
        void operator()( WGPUTextureView handle ) const { wgpuTextureViewRelease( handle ); }
    };

    /**
     * @brief 참조 하나를 쥔 WebGPU 핸들입니다(이동만 된다). 놓기는 소멸 · `reset` · 대입이 한다. 네이티브 호출에는 `.get()` 으로 넘기고, 남에게 소유를 넘길 때만 `release()` 를 쓴다.
     * @details 지연 해제 델리게이트(`RHIResourceReleaseDelegate`)는 복사할 수 있는 함수 객체만 받는다 — 소유 핸들은 `shared_ptr` 묶음이나 `release()` 로 꺼낸 핸들을 람다 안에서 다시 감싸 넘긴다.
     */
    template <typename THandle>
    using WebGPUOwned = unique_ptr<std::remove_pointer_t<THandle>, WebGPUHandleRelease>;

    /** @brief WebGPU 백엔드의 순수 변환입니다. 장치 상태를 모른다 — 장치가 고르는 대체(R16G16_SNORM · 깊이)는 `WebGPURHIDevice::toTextureFormat` 이 한다. */
    struct WebGPURHIUtil
    {
        /** @brief 스텐실 측면이 있는 깊이 형식입니다. */
        [[nodiscard]] static bool hasStencilAspect( WGPUTextureFormat format )
        {
            return format == WGPUTextureFormat_Depth24PlusStencil8 || format == WGPUTextureFormat_Depth32FloatStencil8;
        }

        /** @brief 깊이 형식입니다(스텐실 겸용 포함). */
        [[nodiscard]] static bool isDepthFormat( WGPUTextureFormat format )
        {
            return hasStencilAspect( format ) || format == WGPUTextureFormat_Depth32Float || format == WGPUTextureFormat_Depth24Plus || format == WGPUTextureFormat_Depth16Unorm;
        }

        /** @brief RHIFormat 하나의 WebGPU 형식입니다. 없는 형식은 `Undefined` 다(`supportsTextureFormat` 이 거짓). */
        struct TextureFormatRow
        {
            WGPUTextureFormat _wgpuFormat;
            WGPUFeatureName   _requiredFeature; ///< 이 형식에 필요한 장치 기능(없으면 `WGPUFeatureName_Force32` 을 "필요 없음" 으로 쓴다)
        };

        static constexpr WGPUFeatureName kNoFeature = WGPUFeatureName_Force32;

        // R16G16_SNORM 은 코어에 없다 — `texture-formats-tier1` 이 있으면 그대로, 없으면 장치가 RG16Float 로 만든다(`WebGPURHIDevice::toTextureFormat`).
        // D24S8 은 복사 원본이 될 수 없어 장치가 Depth32FloatStencil8 을 먼저 고른다. R32G32B32_FLOAT 는 텍스처 형식이 없다(Texture2D 가 네 채널로 편다).
        static constexpr auto kArrTextureFormatRow = EnumArray<RHIFormat, TextureFormatRow>::makeKeyed( {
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
        static const TextureFormatRow& getTextureFormatRow( RHIFormat format )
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

        static constexpr auto kArrBlendFactor      = EnumArray<BlendFactor, WGPUBlendFactor>::makeKeyed( {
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
        static constexpr auto kArrBlendOperation   = EnumArray<BlendOp, WGPUBlendOperation>::makeKeyed( {
            {            BlendOp::Add,             WGPUBlendOperation_Add},
            {       BlendOp::Subtract,        WGPUBlendOperation_Subtract},
            {BlendOp::ReverseSubtract, WGPUBlendOperation_ReverseSubtract},
            {            BlendOp::Min,             WGPUBlendOperation_Min},
            {            BlendOp::Max,             WGPUBlendOperation_Max},
        } );
        static constexpr auto kArrCompareFunction  = EnumArray<CompareOp, WGPUCompareFunction>::makeKeyed( {
            {       CompareOp::Never,        WGPUCompareFunction_Never},
            {        CompareOp::Less,         WGPUCompareFunction_Less},
            {       CompareOp::Equal,        WGPUCompareFunction_Equal},
            {   CompareOp::LessEqual,    WGPUCompareFunction_LessEqual},
            {     CompareOp::Greater,      WGPUCompareFunction_Greater},
            {    CompareOp::NotEqual,     WGPUCompareFunction_NotEqual},
            {CompareOp::GreaterEqual, WGPUCompareFunction_GreaterEqual},
            {      CompareOp::Always,       WGPUCompareFunction_Always},
        } );
        static constexpr auto kArrStencilOperation = EnumArray<StencilOp, WGPUStencilOperation>::makeKeyed( {
            {          StencilOp::Keep,           WGPUStencilOperation_Keep},
            {          StencilOp::Zero,           WGPUStencilOperation_Zero},
            {       StencilOp::Replace,        WGPUStencilOperation_Replace},
            {StencilOp::IncrementClamp, WGPUStencilOperation_IncrementClamp},
            {StencilOp::DecrementClamp, WGPUStencilOperation_DecrementClamp},
            {        StencilOp::Invert,         WGPUStencilOperation_Invert},
            { StencilOp::IncrementWrap,  WGPUStencilOperation_IncrementWrap},
            { StencilOp::DecrementWrap,  WGPUStencilOperation_DecrementWrap},
        } );
        static constexpr auto kArrCullMode         = EnumArray<CullMode, WGPUCullMode>::makeKeyed( {
            { CullMode::None,  WGPUCullMode_None},
            {CullMode::Front, WGPUCullMode_Front},
            { CullMode::Back,  WGPUCullMode_Back},
        } );
        /** @brief 패치 리스트는 WebGPU 에 없다 — 테셀레이션 PSO 는 만들기 전에 거른다(`WebGPURHIDevice::createPipelineState`). 표 칸은 삼각형 리스트로 둔다. */
        static constexpr auto kArrTopology     = EnumArray<RHIPrimitiveTopology, WGPUPrimitiveTopology>::makeKeyed( {
            {RHIPrimitiveTopology::TriangleList, WGPUPrimitiveTopology_TriangleList},
            {    RHIPrimitiveTopology::LineList,     WGPUPrimitiveTopology_LineList},
            {   RHIPrimitiveTopology::PointList,    WGPUPrimitiveTopology_PointList},
            {  RHIPrimitiveTopology::PatchList3, WGPUPrimitiveTopology_TriangleList},
        } );
        static constexpr auto kArrVertexFormat = EnumArray<RHIVertexAttributeFormat, WGPUVertexFormat>::makeKeyed( {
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

        /** @brief 텍스처의 셰이더 샘플 뷰 차원입니다(큐브 · 2D 배열 · 2D). 깊이 사본의 샘플 뷰와 일반 텍스처의 샘플 뷰가 같은 규칙을 쓴다. */
        [[nodiscard]] static WGPUTextureViewDimension toSampleViewDimension( RHITextureDimension dimension )
        {
            if ( dimension == RHITextureDimension::TextureCube )
                return WGPUTextureViewDimension_Cube;
            return dimension == RHITextureDimension::Texture2DArray ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D;
        }

        static void addRef( WGPUBindGroupLayout handle ) { wgpuBindGroupLayoutAddRef( handle ); }
        static void addRef( WGPUBuffer handle ) { wgpuBufferAddRef( handle ); }
        static void addRef( WGPUSampler handle ) { wgpuSamplerAddRef( handle ); }
        static void addRef( WGPUTextureView handle ) { wgpuTextureViewAddRef( handle ); }

        /** @brief @p handle 의 참조를 하나 더 쥔 소유 핸들입니다(캐시가 키 핸들을 붙든다). 널이면 빈 소유 핸들입니다. */
        template <typename THandle>
        [[nodiscard]] static WebGPUOwned<THandle> share( THandle handle )
        {
            if ( handle != nullptr )
                addRef( handle );
            return WebGPUOwned<THandle>{ handle };
        }
    };
} // namespace sw
