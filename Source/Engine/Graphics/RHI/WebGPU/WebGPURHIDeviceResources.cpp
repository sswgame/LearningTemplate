#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Graphics/RHI/RHICheckedBufferWrite.h"
#include "Engine/Graphics/RHI/RHICheckedTextureUpload.h"
#include "Engine/Graphics/RHI/RHICompiledGraphicsStages.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/RHI/RHIVertexAttributeFormat.h"
#include "Engine/Graphics/RHI/Transfer/RHITextureTransferUtil.h"
#include "Engine/Graphics/RHI/WebGPU/WebGPURHIDevice.h"
#include "Engine/Graphics/Shader/Compile/WebGPUShaderContainer.h"

namespace sw
{
    namespace
    {
        struct WebGPURHIDeviceResourcesInternal
        {
            static constexpr uint64 kCopyAlignment        = kRHIBufferCopyAlignment; ///< 큐 쓰기 · 버퍼 복사의 크기 · 오프셋 정렬(명세, 공용 입구와 같은 값)
            static constexpr uint64 kRowPitchAlignment    = 256;                     ///< 텍스처 → 버퍼 복사의 행 정렬(명세)
            static constexpr uint64 kUniformSizeAlignment = 16;                      ///< 상수 버퍼 크기(WGSL uniform 구조체 크기는 16 의 배수)

            /** @brief 블렌드를 섞을 수 있는 첨부 형식인지입니다. 32 비트 실수는 `float32-blendable` 없이 섞지 못한다 — 그 첨부는 덮어쓴다(Vulkan 백엔드와 같은 규칙). */
            static bool isBlendable( WGPUTextureFormat format )
            {
                return format != WGPUTextureFormat_R32Float && format != WGPUTextureFormat_RG32Float && format != WGPUTextureFormat_RGBA32Float;
            }

            static bool isDepthFormat( WGPUTextureFormat format )
            {
                return format == WGPUTextureFormat_Depth24PlusStencil8 || format == WGPUTextureFormat_Depth32FloatStencil8 || format == WGPUTextureFormat_Depth32Float ||
                       format == WGPUTextureFormat_Depth24Plus || format == WGPUTextureFormat_Depth16Unorm;
            }

            /** @brief 블록 압축의 물리 크기(블록 배수로 올린 밉 크기)입니다. 압축이 아니면 그대로입니다. */
            static uint32 toPhysicalExtent( uint32 extent, uint32 blockSize ) { return MathUtil::align( MathUtil::max( extent, 1u ), blockSize ); }

            /** @brief 큐가 지금까지 낸 일이 끝나면 부르는 콜백입니다. userdata1 은 전송 표지입니다. */
            static void onQueueWorkDone( WGPUQueueWorkDoneStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
            {
                (void)pUserdata2;
                WebGPUTransferFence* const pProbe = static_cast<WebGPUTransferFence*>( pUserdata1 );
                if ( status != WGPUQueueWorkDoneStatus_Success )
                {
                    // 종료가 인스턴스를 놓으면 남은 콜백이 CallbackCancelled 로 온다(`shutdownInternal`). 실패로만 적고 알리지 않는다.
                    if ( status != WGPUQueueWorkDoneStatus_CallbackCancelled )
                        SW_LOG_ERROR_ONCE_ID( "WebGPU.TransferWorkFailed", "WebGPU: a transfer submission did not complete (status %#): %#", static_cast<uint32>( status ), WebGPURHIUtil::fromStringView( message ) );
                    pProbe->_bFailed.store( SW_TRUE );
                }
                pProbe->_bDone.store( SW_TRUE );
            }

            /** @brief WGSL 저장 텍셀 형식 이름 하나입니다. */
            struct StorageTexelFormatRow
            {
                string_view       _name;
                WGPUTextureFormat _format;
            };
            /** @brief WGSL 저장 텍셀 형식(핵심 17 개 + `texture-formats-tier1`). https://www.w3.org/TR/WGSL/#storage-texel-formats */
            static constexpr StorageTexelFormatRow kArrStorageTexelFormat[] = {
                {   "rgba8unorm",    WGPUTextureFormat_RGBA8Unorm},
                {   "rgba8snorm",    WGPUTextureFormat_RGBA8Snorm},
                {    "rgba8uint",     WGPUTextureFormat_RGBA8Uint},
                {    "rgba8sint",     WGPUTextureFormat_RGBA8Sint},
                {   "rgba16uint",    WGPUTextureFormat_RGBA16Uint},
                {   "rgba16sint",    WGPUTextureFormat_RGBA16Sint},
                {  "rgba16float",   WGPUTextureFormat_RGBA16Float},
                {      "r32uint",       WGPUTextureFormat_R32Uint},
                {      "r32sint",       WGPUTextureFormat_R32Sint},
                {     "r32float",      WGPUTextureFormat_R32Float},
                {     "rg32uint",      WGPUTextureFormat_RG32Uint},
                {     "rg32sint",      WGPUTextureFormat_RG32Sint},
                {    "rg32float",     WGPUTextureFormat_RG32Float},
                {   "rgba32uint",    WGPUTextureFormat_RGBA32Uint},
                {   "rgba32sint",    WGPUTextureFormat_RGBA32Sint},
                {  "rgba32float",   WGPUTextureFormat_RGBA32Float},
                {   "bgra8unorm",    WGPUTextureFormat_BGRA8Unorm},
                {  "rgba16unorm",   WGPUTextureFormat_RGBA16Unorm},
                {  "rgba16snorm",   WGPUTextureFormat_RGBA16Snorm},
                {     "rg8unorm",      WGPUTextureFormat_RG8Unorm},
                {     "rg8snorm",      WGPUTextureFormat_RG8Snorm},
                {      "rg8uint",       WGPUTextureFormat_RG8Uint},
                {      "rg8sint",       WGPUTextureFormat_RG8Sint},
                {    "rg16unorm",     WGPUTextureFormat_RG16Unorm},
                {    "rg16snorm",     WGPUTextureFormat_RG16Snorm},
                {     "rg16uint",      WGPUTextureFormat_RG16Uint},
                {     "rg16sint",      WGPUTextureFormat_RG16Sint},
                {    "rg16float",     WGPUTextureFormat_RG16Float},
                {      "r8unorm",       WGPUTextureFormat_R8Unorm},
                {      "r8snorm",       WGPUTextureFormat_R8Snorm},
                {       "r8uint",        WGPUTextureFormat_R8Uint},
                {       "r8sint",        WGPUTextureFormat_R8Sint},
                {     "r16unorm",      WGPUTextureFormat_R16Unorm},
                {     "r16snorm",      WGPUTextureFormat_R16Snorm},
                {      "r16uint",       WGPUTextureFormat_R16Uint},
                {      "r16sint",       WGPUTextureFormat_R16Sint},
                {     "r16float",      WGPUTextureFormat_R16Float},
                { "rgb10a2unorm",  WGPUTextureFormat_RGB10A2Unorm},
                {  "rgb10a2uint",   WGPUTextureFormat_RGB10A2Uint},
                {"rg11b10ufloat", WGPUTextureFormat_RG11B10Ufloat},
            };

            static WGPUTextureViewDimension toViewDimension( WebGPUShaderBinding::Dimension dimension )
            {
                switch ( dimension )
                {
                    case WebGPUShaderBinding::Dimension::D1:
                        return WGPUTextureViewDimension_1D;
                    case WebGPUShaderBinding::Dimension::D2:
                        return WGPUTextureViewDimension_2D;
                    case WebGPUShaderBinding::Dimension::D2Array:
                        return WGPUTextureViewDimension_2DArray;
                    case WebGPUShaderBinding::Dimension::Cube:
                        return WGPUTextureViewDimension_Cube;
                    case WebGPUShaderBinding::Dimension::CubeArray:
                        return WGPUTextureViewDimension_CubeArray;
                    case WebGPUShaderBinding::Dimension::D3:
                        return WGPUTextureViewDimension_3D;
                }
                return WGPUTextureViewDimension_Undefined;
            }

            /**
             * @brief 표본 텍스처의 표본 형식입니다. 장치가 `float32-filterable` 을 요구해(`RHIDeviceFeatureTable`) f32 는 거르는 실수다. 다중 표본은 거르지 못한다(명세: float 금지).
             * @details https://www.w3.org/TR/webgpu/#bind-group-layout-creation
             */
            static WGPUTextureSampleType toSampleType( const WebGPUShaderBinding& binding )
            {
                switch ( binding._sampleKind )
                {
                    case WebGPUShaderBinding::SampleKind::SignedInt:
                        return WGPUTextureSampleType_Sint;
                    case WebGPUShaderBinding::SampleKind::UnsignedInt:
                        return WGPUTextureSampleType_Uint;
                    case WebGPUShaderBinding::SampleKind::Float:
                        break;
                }
                return binding._bMultisample != SW_FALSE ? WGPUTextureSampleType_UnfilterableFloat : WGPUTextureSampleType_Float;
            }

            static WGPUStorageTextureAccess toStorageAccess( WebGPUShaderBinding::Access access )
            {
                switch ( access )
                {
                    case WebGPUShaderBinding::Access::Read:
                        return WGPUStorageTextureAccess_ReadOnly;
                    case WebGPUShaderBinding::Access::Write:
                        return WGPUStorageTextureAccess_WriteOnly;
                    case WebGPUShaderBinding::Access::ReadWrite:
                        return WGPUStorageTextureAccess_ReadWrite;
                }
                return WGPUStorageTextureAccess_BindingNotUsed;
            }

            /** @brief WGSL 선언 하나를 단계 @p stage 가 보는 레이아웃 항목으로 옮깁니다. 저장 텍셀 형식을 모르면 false 입니다. */
            [[nodiscard]] static bool fillLayoutEntry( const WebGPUShaderBinding& binding, WGPUShaderStage stage, WGPUBindGroupLayoutEntry& outEntry )
            {
                using Kind          = WebGPUShaderBinding::Kind;
                outEntry            = WGPUBindGroupLayoutEntry{};
                outEntry.binding    = binding._binding;
                outEntry.visibility = stage;
                switch ( binding._kind )
                {
                    case Kind::UniformBuffer:
                    {
                        outEntry.buffer.type = WGPUBufferBindingType_Uniform;
                        return true;
                    }
                    case Kind::StorageBuffer:
                    {
                        outEntry.buffer.type = WGPUBufferBindingType_Storage;
                        return true;
                    }
                    case Kind::ReadOnlyStorageBuffer:
                    {
                        outEntry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
                        return true;
                    }
                    case Kind::Sampler:
                    {
                        outEntry.sampler.type = WGPUSamplerBindingType_Filtering; // 거르지 않는 정적 샘플러도 받는다(명세)
                        return true;
                    }
                    case Kind::ComparisonSampler:
                    {
                        outEntry.sampler.type = WGPUSamplerBindingType_Comparison;
                        return true;
                    }
                    case Kind::Texture:
                    case Kind::DepthTexture:
                    {
                        outEntry.texture.sampleType    = binding._kind == Kind::DepthTexture ? WGPUTextureSampleType_Depth : toSampleType( binding );
                        outEntry.texture.viewDimension = toViewDimension( binding._dimension );
                        outEntry.texture.multisampled  = binding._bMultisample != SW_FALSE;
                        return true;
                    }
                    case Kind::StorageTexture:
                    {
                        outEntry.storageTexture.access        = toStorageAccess( binding._access );
                        outEntry.storageTexture.viewDimension = toViewDimension( binding._dimension );
                        for ( const StorageTexelFormatRow& row : kArrStorageTexelFormat )
                        {
                            if ( row._name == binding._texelFormat )
                                outEntry.storageTexture.format = row._format;
                        }
                        return outEntry.storageTexture.format != WGPUTextureFormat_Undefined;
                    }
                }
                return false;
            }

            /** @brief 두 항목이 보이는 단계만 빼고 같은 선언인지 봅니다. */
            static bool isSameBindingType( const WGPUBindGroupLayoutEntry& left, const WGPUBindGroupLayoutEntry& right )
            {
                return left.buffer.type == right.buffer.type && left.sampler.type == right.sampler.type && left.texture.sampleType == right.texture.sampleType &&
                       left.texture.viewDimension == right.texture.viewDimension && left.texture.multisampled == right.texture.multisampled &&
                       left.storageTexture.access == right.storageTexture.access && left.storageTexture.format == right.storageTexture.format &&
                       left.storageTexture.viewDimension == right.storageTexture.viewDimension;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // 셰이더 · 파이프라인
    // ------------------------------------------------------------------------------
    WGPUShaderModule WebGPURHIDevice::createShaderModule( const vector<uint8>& bytecode, const utf8* pLabel, WGPUShaderStage stage, vector<WGPUBindGroupLayoutEntry>& ioListLayoutEntry )
    {
        using Internal = WebGPURHIDeviceResourcesInternal;
        string_view wgsl;
        if ( WebGPUShaderContainer::findWgsl( bytecode, wgsl ) == false )
        {
            SW_LOG_ERROR_ID( "WebGPU.NotShaderContainer", "WebGPU: '%#' is not a WebGPU shader container (cook the shaders for the WebGPU backend)", pLabel );
            return nullptr;
        }
        vector<WebGPUShaderBinding> listBinding;
        const expected<void>        collected = WebGPUShaderContainer::collectBindings( wgsl, listBinding );
        if ( collected.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WebGPU.ShaderBindingUnreadable", "WebGPU: '%#' - %# (%#)", pLabel, collected.error().messageText(), collected.error().detail() );
            return nullptr;
        }
        for ( const WebGPUShaderBinding& binding : listBinding )
        {
            WGPUBindGroupLayoutEntry entry{};
            if ( Internal::fillLayoutEntry( binding, stage, entry ) == false )
            {
                SW_LOG_ERROR_ID( "WebGPU.StorageTexelFormatUnknown", "WebGPU: '%#' binding %# uses the storage texel format '%#' the backend does not map", pLabel, binding._binding, binding._texelFormat );
                return nullptr;
            }
            WGPUBindGroupLayoutEntry* const pSame = VectorUtil::findIf( ioListLayoutEntry, [&entry]( const WGPUBindGroupLayoutEntry& other )
            { return other.binding == entry.binding; } );
            if ( pSame == nullptr )
            {
                ioListLayoutEntry.push_back( entry );
                continue;
            }
            // 정점 · 픽셀 셰이더가 같은 번호를 다르게 선언했으면 한 레이아웃 항목으로 합칠 수 없다(쿠커가 같은 binding_slots 로 굽는 한 생기지 않는다).
            if ( Internal::isSameBindingType( *pSame, entry ) == false )
            {
                SW_LOG_ERROR_ID( "WebGPU.StageBindingMismatch", "WebGPU: '%#' declares binding %# differently from the other stage of the pipeline", pLabel, binding._binding );
                return nullptr;
            }
            pSame->visibility |= stage;
        }
        VectorUtil::sort( ioListLayoutEntry, []( const WGPUBindGroupLayoutEntry& left, const WGPUBindGroupLayoutEntry& right )
        { return left.binding < right.binding; } );

        WGPUShaderSourceWGSL source{};
        source.chain.sType = WGPUSType_ShaderSourceWGSL;
        source.code        = WebGPURHIUtil::toStringView( wgsl );
        WGPUShaderModuleDescriptor desc{};
        desc.nextInChain = &source.chain;
        desc.label       = WebGPURHIUtil::toStringView( pLabel );
        return wgpuDeviceCreateShaderModule( _device, &desc );
    }

    WGPUPipelineLayout WebGPURHIDevice::createPipelineLayout( vector<WGPUBindGroupLayoutEntry>& listLayoutEntry, const utf8* pLabel, WebGPUPipelineRecord& ioRecord )
    {
        if ( listLayoutEntry.empty() )
            return nullptr;
        // 루트 상수 칸은 그리기마다 링 칸이 바뀐다 — 한도 안에 먼저 든다. 나머지 상수 버퍼(이름 바꾼 칸 · 페이지 구간)는 번호 차례로 남은 자리까지 둔다.
        uint32     dynamicCount = 0;
        const auto markDynamic  = [&dynamicCount]( WGPUBindGroupLayoutEntry& entry )
        {
            const bool bStaticUniform = entry.buffer.type == WGPUBufferBindingType_Uniform && entry.buffer.hasDynamicOffset == 0;
            if ( bStaticUniform == false || dynamicCount >= WebGPUPipelineRecord::kMaxDynamicUniformBuffers )
                return;
            entry.buffer.hasDynamicOffset = 1;
            ++dynamicCount;
        };
        const uint32                    rootBinding = shaderslot::wgpu::kBShift + shaderslot::kRootConstantEmulationSlot;
        WGPUBindGroupLayoutEntry* const pRoot       = VectorUtil::findIf( listLayoutEntry, [rootBinding]( const WGPUBindGroupLayoutEntry& entry )
              { return entry.binding == rootBinding; } );
        if ( pRoot != nullptr )
            markDynamic( *pRoot );
        for ( WGPUBindGroupLayoutEntry& entry : listLayoutEntry )
        {
            markDynamic( entry );
        }

        WGPUBindGroupLayoutDescriptor groupDesc{};
        groupDesc.label       = WebGPURHIUtil::toStringView( pLabel );
        groupDesc.entryCount  = listLayoutEntry.size();
        groupDesc.entries     = listLayoutEntry.data();
        ioRecord._groupLayout = wgpuDeviceCreateBindGroupLayout( _device, &groupDesc );
        ioRecord._listBinding.reserve( listLayoutEntry.size() );
        for ( const WGPUBindGroupLayoutEntry& entry : listLayoutEntry )
        {
            ioRecord._listBinding.push_back( WebGPUPipelineBinding{ entry.binding, static_cast<uint8>( entry.buffer.hasDynamicOffset != 0 ? SW_TRUE : SW_FALSE ) } );
        }
        WGPUPipelineLayoutDescriptor layoutDesc{};
        layoutDesc.label                = WebGPURHIUtil::toStringView( pLabel );
        layoutDesc.bindGroupLayoutCount = 1;
        layoutDesc.bindGroupLayouts     = &ioRecord._groupLayout;
        return wgpuDeviceCreatePipelineLayout( _device, &layoutDesc );
    }

    // 길이 유지(긴 함수 정리 기준): 셰이더 · 정점 입력 · 래스터 · 깊이 · 블렌드 · 생성의 순서가 곧 파이프라인 서술이라 나누지 않는다.
    RHIPipelineStateHandle WebGPURHIDevice::createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages )
    {
        using Internal = WebGPURHIDeviceResourcesInternal;
        if ( _bInitialized == SW_FALSE )
            return nullptr;
        // 컴파일 · 정점 리플렉션은 앞단이 끝냈고, 지오메트리 · 테셀레이션 요청은 앞단이 기동 능력(WebGPU 는 그 단계가 없다)으로 거절했다.
        if ( stages._bHasVertexShader == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "WebGPU.PipelineNoVertexShader", "WebGPU: a graphics PSO needs a vertex shader" );
            return nullptr;
        }

        WebGPUPipelineRecord             record{};
        vector<WGPUBindGroupLayoutEntry> listLayoutEntry;
        const WGPUShaderModule           vsModule      = createShaderModule( stages._vertex._bytecode, desc._vertexShaderPath.c_str(), WGPUShaderStage_Vertex, listLayoutEntry );
        const bool                       bPixel        = stages._bHasPixelShader != SW_FALSE;
        const WGPUShaderModule           psModule      = bPixel && vsModule != nullptr ? createShaderModule( stages._pixel._bytecode, desc._pixelShaderPath.c_str(), WGPUShaderStage_Fragment, listLayoutEntry ) : nullptr;
        const bool                       bPixelMissing = bPixel && psModule == nullptr;
        if ( vsModule == nullptr || bPixelMissing )
        {
            if ( vsModule != nullptr )
                wgpuShaderModuleRelease( vsModule );
            if ( psModule != nullptr )
                wgpuShaderModuleRelease( psModule );
            return nullptr;
        }

        // 정점 입력: 셰이더가 읽는 속성만, 슬롯마다 한 레이아웃(슬롯 번호 = 버퍼 자리). 원소 크기는 슬롯이 정한다 — WebGPU 는 보폭이 파이프라인에 박힌다.
        const uint32              attributeMask = stages._consumedAttributeMask;
        const RHIVertexAttribute* pAttribute    = constant::render::getMeshVertexAttributes( desc._meshVertexFormat );
        WGPUVertexAttribute       arrAttribute[constant::render::kVertexBufferSlotCount][constant::render::kVertexAttributeCount]{};
        uint32                    arrAttributeCount[constant::render::kVertexBufferSlotCount]{};
        WGPUVertexBufferLayout    arrBufferLayout[constant::render::kVertexBufferSlotCount]{};
        uint32                    bufferLayoutCount = 0;
        for ( uint32 attributeIndex = 0; attributeIndex < constant::render::kVertexAttributeCount; ++attributeIndex )
        {
            if ( ( attributeMask & ( 1u << attributeIndex ) ) == 0 )
                continue;
            const RHIVertexAttribute& source = pAttribute[attributeIndex];
            WGPUVertexAttribute&      target = arrAttribute[source._inputSlot][arrAttributeCount[source._inputSlot]++];
            target.format                    = WebGPURHIUtil::toVertexFormat( source._format );
            target.offset                    = source._byteOffset;
            target.shaderLocation            = source._location;
        }
        for ( uint32 slot = 0; slot < constant::render::kVertexBufferSlotCount; ++slot )
        {
            WGPUVertexBufferLayout& layout = arrBufferLayout[slot];
            if ( arrAttributeCount[slot] == 0 )
            {
                layout.stepMode = WGPUVertexStepMode_Undefined; // 안 쓰는 자리 = Undefined + 속성 0 개(webgpu-headers #439 — 옛 VertexBufferNotUsed). 뒤 슬롯이 쓰면 앞 자리를 비워 둔다
                continue;
            }
            const bool bInstance  = pAttribute[0]._inputSlot == slot ? false : constant::render::kInstanceSlotStreamSlot == slot;
            layout.stepMode       = bInstance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
            layout.arrayStride    = constant::render::getVertexSlotStride( desc._meshVertexFormat, slot );
            layout.attributeCount = arrAttributeCount[slot];
            layout.attributes     = arrAttribute[slot];
            bufferLayoutCount     = slot + 1;
            record._vertexLayout._slotMask |= 1u << slot;
        }
        record._vertexLayout._format = desc._meshVertexFormat;

        const RenderState&           state = desc._renderState;
        WGPURenderPipelineDescriptor pipelineDesc{};
        pipelineDesc.label                      = WebGPURHIUtil::toStringView( desc._vertexShaderPath.c_str() );
        const WGPUPipelineLayout pipelineLayout = createPipelineLayout( listLayoutEntry, desc._vertexShaderPath.c_str(), record );
        pipelineDesc.layout                     = pipelineLayout; // 바인딩이 없으면 nullptr(자동 레이아웃, 빈 그룹)
        pipelineDesc.vertex.module              = vsModule;
        pipelineDesc.vertex.entryPoint          = WebGPURHIUtil::toStringView( stages._vertex._entryPoint.c_str() );
        pipelineDesc.vertex.bufferCount         = bufferLayoutCount;
        pipelineDesc.vertex.buffers             = bufferLayoutCount > 0 ? arrBufferLayout : nullptr;
        pipelineDesc.primitive.topology         = WebGPURHIUtil::toTopology( desc._topology );
        pipelineDesc.primitive.cullMode         = WebGPURHIUtil::toCullMode( state._cullMode );
        pipelineDesc.primitive.frontFace        = WebGPURHIUtil::toFrontFace( state._frontFace );
        // 깊이 클립을 끄는 상태는 `depth-clip-control` 기능이 있어야 한다 — 없으면 클립한 채 그린다(그림자 팬케이크가 가까운 평면에서 잘린다, 로그 한 번).
        pipelineDesc.primitive.unclippedDepth = state._bEnableDepthClip == SW_FALSE && _bDepthClipControl != SW_FALSE;
        if ( state._bEnableDepthClip == SW_FALSE && _bDepthClipControl == SW_FALSE )
            SW_LOG_WARNING_ONCE_ID( "WebGPU.DepthClipControlMissing", "WebGPU: depth-clip-control is missing - PSOs that disable depth clip draw clipped" );
        pipelineDesc.multisample.count = 1;
        pipelineDesc.multisample.mask  = MathUtil::kMaxUInt32;

        WGPUDepthStencilState depthStencil{};
        const bool            bDepth = state._bEnableDepthTest != SW_FALSE && desc._depthStencilFormat != RHIFormat::Unknown;
        if ( bDepth )
        {
            depthStencil.format              = toTextureFormat( desc._depthStencilFormat );
            depthStencil.depthWriteEnabled   = state._bEnableDepthWrite != SW_FALSE ? WGPUOptionalBool_True : WGPUOptionalBool_False;
            depthStencil.depthCompare        = WebGPURHIUtil::toCompareFunction( state._depthCompare );
            depthStencil.depthBias           = state._depthBias;
            depthStencil.depthBiasSlopeScale = state._slopeScaledDepthBias;
            const auto makeFace              = [&state]( StencilOp fail, StencilOp depthFail, StencilOp pass, CompareOp compare )
            {
                WGPUStencilFaceState face{};
                const bool           bStencil = state._bEnableStencil != SW_FALSE;
                face.compare                  = bStencil ? WebGPURHIUtil::toCompareFunction( compare ) : WGPUCompareFunction_Always;
                face.failOp                   = bStencil ? WebGPURHIUtil::toStencilOperation( fail ) : WGPUStencilOperation_Keep;
                face.depthFailOp              = bStencil ? WebGPURHIUtil::toStencilOperation( depthFail ) : WGPUStencilOperation_Keep;
                face.passOp                   = bStencil ? WebGPURHIUtil::toStencilOperation( pass ) : WGPUStencilOperation_Keep;
                return face;
            };
            depthStencil.stencilFront     = makeFace( state._stencilFrontFail, state._stencilFrontDepthFail, state._stencilFrontPass, state._stencilFrontCompare );
            depthStencil.stencilBack      = makeFace( state._stencilBackFail, state._stencilBackDepthFail, state._stencilBackPass, state._stencilBackCompare );
            depthStencil.stencilReadMask  = state._bEnableStencil != SW_FALSE ? state._stencilReadMask : 0u;
            depthStencil.stencilWriteMask = state._bEnableStencil != SW_FALSE ? state._stencilWriteMask : 0u;
            pipelineDesc.depthStencil     = &depthStencil;
        }

        WGPUColorTargetState arrTarget[kMaxColorAttachments]{};
        WGPUBlendState       arrBlend[kMaxColorAttachments]{};
        WGPUFragmentState    fragment{};
        if ( bPixel )
        {
            const uint32 targetCount = MathUtil::min( stages._numRenderTargets, kMaxColorAttachments );
            for ( uint32 targetIndex = 0; targetIndex < targetCount; ++targetIndex )
            {
                const BlendTargetState& blend  = state._arrBlendTarget[targetIndex];
                WGPUColorTargetState&   target = arrTarget[targetIndex];
                target.format                  = toTextureFormat( desc._arrRTVFormat[targetIndex] );
                target.writeMask               = static_cast<WGPUColorWriteMask>( blend._colorWriteMask ); // 비트가 같다(R 1 · G 2 · B 4 · A 8)
                if ( blend._bEnableBlend != SW_FALSE && Internal::isBlendable( target.format ) )
                {
                    arrBlend[targetIndex].color = WGPUBlendComponent{ WebGPURHIUtil::toBlendOperation( blend._colorOp ), WebGPURHIUtil::toBlendFactor( blend._sourceColor ),
                                                                      WebGPURHIUtil::toBlendFactor( blend._destinationColor ) };
                    arrBlend[targetIndex].alpha = WGPUBlendComponent{ WebGPURHIUtil::toBlendOperation( blend._alphaOp ), WebGPURHIUtil::toBlendFactor( blend._sourceAlpha ),
                                                                      WebGPURHIUtil::toBlendFactor( blend._destinationAlpha ) };
                    target.blend                = &arrBlend[targetIndex];
                }
            }
            fragment.module       = psModule;
            fragment.entryPoint   = WebGPURHIUtil::toStringView( stages._pixel._entryPoint.c_str() );
            fragment.targetCount  = targetCount;
            fragment.targets      = arrTarget;
            pipelineDesc.fragment = &fragment;
        }

        record._renderPipeline = wgpuDeviceCreateRenderPipeline( _device, &pipelineDesc );
        wgpuShaderModuleRelease( vsModule );
        if ( psModule != nullptr )
            wgpuShaderModuleRelease( psModule );
        if ( pipelineLayout != nullptr )
            wgpuPipelineLayoutRelease( pipelineLayout ); // 파이프라인이 붙든다(명세)
        if ( record._renderPipeline == nullptr )
        {
            if ( record._groupLayout != nullptr )
                wgpuBindGroupLayoutRelease( record._groupLayout );
            return nullptr;
        }
        record._stencilRef = state._stencilRef;
        return _pipelines.insert( std::move( record ) );
    }

    RHIPipelineStateHandle WebGPURHIDevice::createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view shaderPath )
    {
        if ( _bInitialized == SW_FALSE )
            return nullptr;
        WebGPUPipelineRecord             record{};
        vector<WGPUBindGroupLayoutEntry> listLayoutEntry;
        const string                     label    = string( shaderPath );
        const WGPUShaderModule           csModule = createShaderModule( computeStage._bytecode, label.c_str(), WGPUShaderStage_Compute, listLayoutEntry );
        if ( csModule == nullptr )
            return nullptr;
        const WGPUPipelineLayout      pipelineLayout = createPipelineLayout( listLayoutEntry, label.c_str(), record );
        WGPUComputePipelineDescriptor desc{};
        desc.label              = WebGPURHIUtil::toStringView( label.c_str() );
        desc.layout             = pipelineLayout;
        desc.compute.module     = csModule;
        desc.compute.entryPoint = WebGPURHIUtil::toStringView( computeStage._entryPoint.c_str() );
        record._computePipeline = wgpuDeviceCreateComputePipeline( _device, &desc );
        wgpuShaderModuleRelease( csModule );
        if ( pipelineLayout != nullptr )
            wgpuPipelineLayoutRelease( pipelineLayout );
        if ( record._computePipeline == nullptr )
        {
            if ( record._groupLayout != nullptr )
                wgpuBindGroupLayoutRelease( record._groupLayout );
            return nullptr;
        }
        return _pipelines.insert( std::move( record ) );
    }

    bool WebGPURHIDevice::destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased )
    {
        WebGPUPipelineRecord record{};
        if ( _pipelines.take( pso, record ) == false )
            return false;
        WGPURenderPipeline  renderPipeline  = record._renderPipeline;
        WGPUComputePipeline computePipeline = record._computePipeline;
        WGPUBindGroupLayout layout          = record._groupLayout;
        outReleased._release                = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [renderPipeline, computePipeline, layout]()
                       {
            if ( layout != nullptr )
                wgpuBindGroupLayoutRelease( layout );
            if ( renderPipeline != nullptr )
                wgpuRenderPipelineRelease( renderPipeline );
            if ( computePipeline != nullptr )
                wgpuComputePipelineRelease( computePipeline );
        } );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 버퍼
    // ------------------------------------------------------------------------------
    RHIBufferHandle WebGPURHIDevice::createBufferOfKind( uint64 sizeBytes, uint32 elementSize, RHIBufferKind kind, const void* pData, const utf8* pLabel )
    {
        using Internal                   = WebGPURHIDeviceResourcesInternal;
        const uint64         alignedSize = MathUtil::align( MathUtil::max<uint64>( sizeBytes, Internal::kCopyAlignment ), Internal::kCopyAlignment );
        WGPUBufferDescriptor desc{};
        desc.label              = WebGPURHIUtil::toStringView( pLabel );
        desc.usage              = WebGPUBufferRecord::findUsage( kind );
        desc.size               = alignedSize;
        const WGPUBuffer buffer = wgpuDeviceCreateBuffer( _device, &desc );
        if ( buffer == nullptr )
        {
            SW_LOG_ERROR_ID( "WebGPU.CreateBufferFailed", "WebGPU: wgpuDeviceCreateBuffer failed (%# bytes, %#)", alignedSize, pLabel );
            return nullptr;
        }
        if ( pData != nullptr && sizeBytes > 0 )
        {
            // 큐 쓰기 크기는 4 의 배수다 — 끝을 0 으로 채운 사본으로 올린다(원본 뒤를 읽지 않는다).
            vector<uint8> padded( static_cast<size_t>( alignedSize ), 0 );
            Memory::copy( padded.data(), pData, static_cast<size_t>( sizeBytes ) );
            wgpuQueueWriteBuffer( _queue, buffer, 0, padded.data(), padded.size() );
        }
        WebGPUBufferRecord record{};
        record._buffer      = buffer;
        record._sizeBytes   = alignedSize;
        record._elementSize = elementSize;
        record._kind        = kind;
        return _buffers.insert( std::move( record ) );
    }

    RHIBufferHandle WebGPURHIDevice::createBufferNative( const RHIBufferDesc& desc )
    {
        switch ( desc._kind )
        {
            case RHIBufferKind::Constant:
            case RHIBufferKind::ConstantPage: // 균일 버퍼 하나를 구간이 나눠 쓴다(감사 R-4). 구간은 새로 받았을 때 한 번만 쓴다(`writeConstantBufferSlice`).
            {
                const uint64 aligned = MathUtil::align( static_cast<uint64>( desc._sizeBytes ), WebGPURHIDeviceResourcesInternal::kUniformSizeAlignment );
                return createBufferOfKind( aligned, 0, RHIBufferKind::Constant, nullptr, "SW Constant Buffer" );
            }
            case RHIBufferKind::Structured:
            {
                return uploadInitialContent(
                    createBufferOfKind( static_cast<uint64>( desc._elementSize ) * desc._elementCount, desc._elementSize, RHIBufferKind::Structured, nullptr, "SW Structured Buffer" ), desc );
            }
            case RHIBufferKind::Vertex:
            {
                return createBufferOfKind( desc._sizeBytes, 0, RHIBufferKind::Vertex, desc._pInitialData, "SW Vertex Buffer" );
            }
            case RHIBufferKind::GPUVertex:
            {
                // 내용 없이 만든 버퍼는 0 으로 시작한다(명세). 복사의 도착 · 원본(다시 꾸릴 때 옛 풀이 원본이다).
                return createBufferOfKind( desc._sizeBytes, 0, RHIBufferKind::GPUVertex, nullptr, "SW GPU Vertex Buffer" );
            }
            case RHIBufferKind::Index:
            {
                return createBufferOfKind( desc._sizeBytes, 0, RHIBufferKind::Index, desc._pInitialData, "SW Index Buffer" );
            }
            case RHIBufferKind::Readback:
            {
                return createBufferOfKind( static_cast<uint64>( desc._elementSize ) * desc._elementCount, desc._elementSize, RHIBufferKind::Readback, nullptr, "SW Readback Buffer" );
            }
        }
        return nullptr;
    }

    uint64 WebGPURHIDevice::findBufferAccessBytesNative( RHIBufferHandle buffer ) const
    {
        // 상수 버퍼도 칸이 하나다(기록 중 갱신은 상수 링의 새 칸으로 이름을 바꾼다).
        const WebGPUBufferRecord* const pRecord = findBuffer( buffer );
        return pRecord != nullptr ? pRecord->_sizeBytes : 0;
    }

    void WebGPURHIDevice::writeConstantBufferSliceNative( const RHICheckedBufferWrite& write )
    {
        WebGPUBufferRecord* const pRecord = findBuffer( write.getBuffer() );
        if ( pRecord == nullptr )
            return;
        const void* const pData  = write.getData();
        const uint32      offset = write.getOffset();
        // 큐 쓰기는 이번 프레임이 기록했지만 아직 내지 않은 명령보다 먼저 실행된다 — 새로 받은 구간이라 그 명령이 읽지 않으므로 앞 기록을 먼저 낼 까닭이 없다(`submitRecordedBeforeQueueWrite` 는
        // 같은 버퍼를 다시 쓰는 구조 버퍼 갱신의 것이다). https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer
        // 큐 쓰기 크기는 4 의 배수다 — 4 B 배수 앞부분은 원본에서 바로 쓰고, 남는 꼬리(머티리얼 바이트는 256 B 정렬이라 보통 없다)만 스택의 0 채운 4 B 로 쓴다(구간 오프셋은 256 배수).
        constexpr uint32 kCopyBytes = static_cast<uint32>( WebGPURHIDeviceResourcesInternal::kCopyAlignment );
        const uint32     writeBytes = write.getSize();
        const uint32     bodyBytes  = writeBytes - writeBytes % kCopyBytes;
        const uint32     tailBytes  = writeBytes - bodyBytes;
        if ( bodyBytes != 0 )
            wgpuQueueWriteBuffer( _queue, pRecord->_buffer, offset, pData, bodyBytes );
        if ( tailBytes != 0 && bodyBytes + kCopyBytes <= write.getCapacity() )
        {
            uint8 arrTail[kCopyBytes]{};
            Memory::copy( arrTail, static_cast<const uint8*>( pData ) + bodyBytes, tailBytes );
            wgpuQueueWriteBuffer( _queue, pRecord->_buffer, static_cast<uint64>( offset ) + bodyBytes, arrTail, kCopyBytes );
        }
    }

    RHISubmitResult WebGPURHIDevice::updateBufferRegionsNative( const RHICheckedBufferRegions& regions )
    {
        // 버퍼 종류는 입구가 봤다. 어느 종류든 큐 쓰기다.
        const WebGPUBufferRecord* const pRecord = findBuffer( regions.getBuffer() );
        if ( pRecord == nullptr )
            return RHISubmitResult::Rejected;
        // 범위 · 4 바이트 정렬(큐 쓰기 명세)은 입구가 봤다(`RHICheckedBufferRegions`).
        submitRecordedBeforeQueueWrite();
        for ( uint32 regionIndex = 0; regionIndex < regions.getRegionCount(); ++regionIndex )
        {
            const RHIBufferCopyRegion& region = regions.getRegion( regionIndex );
            if ( region._sizeBytes > 0 )
                wgpuQueueWriteBuffer( _queue, pRecord->_buffer, region._destinationOffset, regions.getRegionSource( regionIndex ), region._sizeBytes );
        }
        return RHISubmitResult::Accepted;
    }

    bool WebGPURHIDevice::destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased )
    {
        WebGPUBufferRecord record{};
        if ( _buffers.take( buffer, record ) == false )
            return false;
        {
            // 이 버퍼의 번호를 모두 놓는다(다섯 백엔드 같은 계약).
            UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
            const auto                   ignore = []( RHIDescriptorIndex ) {};
            _bufferTable.releaseBuffer( RHIBindlessReuse::Immediately, buffer, ignore );
            _uavTable.releaseBuffer( RHIBindlessReuse::Immediately, buffer, ignore );
            ++_resourceDestroySerial; // 빌린 번호가 이 버퍼를 가리켰을 수 있다(`findBindlessChangeSerial`)
        }
        const WGPUBuffer native = record._buffer;
        outReleased._release    = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [native]()
           {
            wgpuBufferDestroy( native );
            wgpuBufferRelease( native );
        } );
        return true;
    }

    bool WebGPURHIDevice::readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination )
    {
        const WebGPUBufferRecord* const pRecord = findBuffer( readback );
        if ( pRecord == nullptr )
            return false;
        // 종류 · 크기는 입구가 봤다(`IRHIDevice::readReadbackBuffer`).
        if ( pRecord->_bReadbackReady == SW_FALSE )
        {
            // 매핑이 끝나기 전이다 — 복사한 프레임의 완료 콜백 안에서만 부른다는 계약을 어겼다(프레임 완료는 그 프레임의 매핑까지 기다린다).
            SW_LOG_ERROR_ID( "WebGPU.ReadbackNotMapped", "WebGPU: readReadbackBuffer before the copy frame's mapping finished (%#)", readback.getPacked() );
            return false;
        }
        const void* const pMapped = wgpuBufferGetConstMappedRange( pRecord->_buffer, 0, pRecord->_sizeBytes );
        if ( pMapped == nullptr )
            return false;
        Memory::copy( pDestination, pMapped, sizeBytes );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 텍스처
    // ------------------------------------------------------------------------------
    // 길이 유지(긴 함수 정리 기준): 형식 · 용도 · 생성 · 샘플 뷰 · 면 뷰의 순서가 곧 의미라 나누지 않는다.
    RHITextureHandle WebGPURHIDevice::createTextureNative( const RHITextureDesc& desc )
    {
        using Internal                 = WebGPURHIDeviceResourcesInternal;
        const WGPUTextureFormat format = toTextureFormat( desc._format );
        if ( format == WGPUTextureFormat_Undefined )
        {
            SW_LOG_ERROR_ID( "WebGPU.TextureFormatUnsupported", "WebGPU: cannot create a %#x%# texture of RHIFormat %# on this device", desc._width, desc._height, static_cast<uint32>( desc._format ) );
            return nullptr;
        }
        const bool       bDepth    = Internal::isDepthFormat( format );
        const uint32     layers    = desc._arraySize;
        const uint32     mipLevels = desc._mipLevels;
        WGPUTextureUsage usage     = WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
        if ( desc._bIsShaderResource != SW_FALSE )
            usage |= WGPUTextureUsage_TextureBinding;
        if ( desc._bIsRenderTarget != SW_FALSE || desc._bIsDepthStencil != SW_FALSE )
            usage |= WGPUTextureUsage_RenderAttachment;
        if ( desc._bIsUnorderedAccess != SW_FALSE )
            usage |= WGPUTextureUsage_StorageBinding;

        WGPUTextureDescriptor textureDesc{};
        textureDesc.label         = WebGPURHIUtil::toStringView( "SW Texture" );
        textureDesc.usage         = usage;
        textureDesc.dimension     = WGPUTextureDimension_2D;
        textureDesc.size          = WGPUExtent3D{ desc._width, desc._height, layers };
        textureDesc.format        = format;
        textureDesc.mipLevelCount = mipLevels;
        textureDesc.sampleCount   = 1;
        WebGPUTextureRecord record{};
        record._texture = wgpuDeviceCreateTexture( _device, &textureDesc );
        if ( record._texture == nullptr )
            return nullptr;
        record._desc           = desc;
        record._wgpuFormat     = format;
        record._pUploadSerials = make_unique<RHITextureTransferSerials>();

        WGPUTextureViewDescriptor sampleDesc{};
        sampleDesc.format           = format;
        sampleDesc.dimension        = desc._dimension == RHITextureDimension::TextureCube ? WGPUTextureViewDimension_Cube
                                                                                          : ( desc._dimension == RHITextureDimension::Texture2DArray ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D );
        sampleDesc.baseMipLevel     = 0;
        sampleDesc.mipLevelCount    = mipLevels;
        sampleDesc.baseArrayLayer   = 0;
        sampleDesc.arrayLayerCount  = layers;
        sampleDesc.aspect           = bDepth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All; // 깊이를 샘플할 때는 깊이 측면만(스텐실과 함께 뷰할 수 없다)
        record._sampleView          = wgpuTextureCreateView( record._texture, &sampleDesc );
        const uint32 attachmentMips = ( desc._bIsRenderTarget != SW_FALSE || bDepth ) ? mipLevels : 1u;
        for ( uint32 viewIndex = 0; viewIndex < attachmentMips * layers; ++viewIndex )
        {
            const uint32              layer = viewIndex % layers;
            WGPUTextureViewDescriptor sliceDesc{};
            sliceDesc.format          = format;
            sliceDesc.dimension       = WGPUTextureViewDimension_2D;
            sliceDesc.baseMipLevel    = viewIndex / layers;
            sliceDesc.mipLevelCount   = 1;
            sliceDesc.baseArrayLayer  = layer;
            sliceDesc.arrayLayerCount = 1;
            sliceDesc.aspect          = WGPUTextureAspect_All;
            record._listSliceView.push_back( wgpuTextureCreateView( record._texture, &sliceDesc ) );
        }
        // 셰이더가 읽는 깊이는 R32 실수 사본으로 읽는다 — WGSL 은 깊이 텍스처를 `texture_depth_*` 로만 받는데 엔진 셰이더는 실수 텍스처로 읽는다(`createDepthSampleCopy`).
        const bool bSampledDepth = bDepth && desc._bIsShaderResource != SW_FALSE;
        if ( bSampledDepth && createDepthSampleCopy( record ) == false )
        {
            SW_LOG_ERROR_ID( "WebGPU.DepthSampleCopyFailed", "WebGPU: the R32 float copy of a %#x%# depth texture could not be created", desc._width, desc._height );
            WebGPUTextureRecord failed = std::move( record );
            releaseDepthSampleCopy( failed );
            for ( const WGPUTextureView view : failed._listSliceView )
            {
                if ( view != nullptr )
                    wgpuTextureViewRelease( view );
            }
            if ( failed._sampleView != nullptr )
                wgpuTextureViewRelease( failed._sampleView );
            wgpuTextureDestroy( failed._texture );
            wgpuTextureRelease( failed._texture );
            return nullptr;
        }
        return _textures.insert( std::move( record ) );
    }

    bool WebGPURHIDevice::destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased )
    {
        WebGPUTextureRecord record{};
        if ( _textures.take( texture, record ) == false )
            return false;
        // 그 텍스처의 번호를 모두 놓는다(다섯 백엔드 같은 계약 — `registerBindlessTexture`).
        {
            UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
            const auto                   ignore = []( RHIDescriptorIndex ) {};
            _textureTable.releaseTexture( RHIBindlessReuse::Immediately, texture, ignore );
            _uavTable.releaseTexture( RHIBindlessReuse::Immediately, texture, ignore );
            ++_resourceDestroySerial; // 빌린 번호가 이 텍스처를 가리켰을 수 있다(`findBindlessChangeSerial`)
        }
        releaseDepthSampleCopy( record );
        const WGPUTexture       native     = record._texture;
        const WGPUTextureView   sampleView = record._sampleView;
        vector<WGPUTextureView> listSlice  = std::move( record._listSliceView );
        outReleased._release               = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [native, sampleView, listSlice]()
                      {
            for ( const WGPUTextureView view : listSlice )
            {
                wgpuTextureViewRelease( view );
            }
            if ( sampleView != nullptr )
                wgpuTextureViewRelease( sampleView );
            wgpuTextureDestroy( native );
            wgpuTextureRelease( native );
        } );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 전송
    // ------------------------------------------------------------------------------
    uint64 WebGPURHIDevice::enqueueQueueFence()
    {
        unique_ptr<WebGPUTransferFence> probe  = make_unique<WebGPUTransferFence>();
        WebGPUTransferFence* const      pProbe = probe.get();
        const uint64                    serial = _transferQueue.enqueue( std::move( probe ) );
        WGPUQueueWorkDoneCallbackInfo   info{};
        info.mode      = WGPUCallbackMode_AllowSpontaneous;
        info.callback  = &WebGPURHIDeviceResourcesInternal::onQueueWorkDone;
        info.userdata1 = pProbe;
        (void)wgpuQueueOnSubmittedWorkDone( _queue, info );
        return serial;
    }

    RHITransferSubmit WebGPURHIDevice::submitTextureUploadNative( const RHICheckedTextureUpload& upload )
    {
        WebGPUTextureRecord* const pRecord = findTexture( upload.getTexture() );
        if ( pRecord == nullptr || isDeviceLost() )
            return RHITransferSubmit::rejected();
        // 형식 · 면 · 밉 · 바이트는 공용 입구가 봤다(RHICheckedTextureUpload).
        const RHIFormatBlockInfo block = RHIFormatInfo::getBlockInfo( upload.getInfo()._format );
        for ( uint32 spanIndex = 0; spanIndex < upload.getMipCount(); ++spanIndex )
        {
            const RHITextureMipSpan& span = upload.getMip( spanIndex );
            WGPUTexelCopyTextureInfo target{};
            target.texture  = pRecord->_texture;
            target.mipLevel = span._mip;
            target.origin   = WGPUOrigin3D{ 0, 0, upload.getArraySlice() };
            target.aspect   = WGPUTextureAspect_All;
            WGPUTexelCopyBufferLayout layout{};
            layout.bytesPerRow  = span._rowBytes;
            layout.rowsPerImage = span._sizeBytes / MathUtil::max( span._rowBytes, 1u );
            const WGPUExtent3D extent{ WebGPURHIDeviceResourcesInternal::toPhysicalExtent( span._width, block._blockWidth ),
                                       WebGPURHIDeviceResourcesInternal::toPhysicalExtent( span._height, block._blockHeight ), 1 };
            // 큐 쓰기는 데이터를 그 자리에서 복사한다(전송 계약 1) — 행 정렬(256)은 버퍼 복사의 규칙이라 여기에는 없다.
            wgpuQueueWriteTexture( _queue, &target, span._pData, span._sizeBytes, &layout, &extent );
        }
        const uint64 serial = enqueueQueueFence();
        pRecord->_pUploadSerials->recordWrite( serial );
        return _transferSerials.makeAccepted( serial );
    }

    RHITransferSubmit WebGPURHIDevice::submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload )
    {
        WebGPUTextureRecord* const pRecord = findTexture( upload.getTexture() );
        if ( pRecord == nullptr || isDeviceLost() )
            return RHITransferSubmit::rejected();
        // 형식 · 범위 · 바이트는 공용 입구가 봤다(RHICheckedTextureRegionUpload).
        const RHITextureRegionUploadDesc& desc = upload.getRegion();
        WGPUTexelCopyTextureInfo          target{};
        target.texture  = pRecord->_texture;
        target.mipLevel = desc._mip;
        target.origin   = WGPUOrigin3D{ desc._x, desc._y, desc._arraySlice };
        target.aspect   = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout{};
        layout.bytesPerRow  = upload.getRowBytes();
        layout.rowsPerImage = desc._height;
        const WGPUExtent3D extent{ desc._width, desc._height, 1 };
        wgpuQueueWriteTexture( _queue, &target, desc._pData, upload.getSizeBytes(), &layout, &extent );
        const uint64 serial = enqueueQueueFence();
        pRecord->_pUploadSerials->recordWrite( serial );
        return _transferSerials.makeAccepted( serial );
    }

    // 길이 유지(긴 함수 정리 기준): 검사 · 배치 · 읽기 버퍼 · 복사 제출 · 매핑 요청의 순서가 곧 의미라 나누지 않는다.
    RHITransferSubmit WebGPURHIDevice::submitTextureReadbackNative( const RHICheckedTextureReadback& checked )
    {
        using Internal                       = WebGPURHIDeviceResourcesInternal;
        const RHITextureMipSpan&   outLayout = checked.getLayout();
        WebGPUTextureRecord* const pRecord   = findTexture( checked.getTexture() );
        if ( pRecord == nullptr || isDeviceLost() )
            return RHITransferSubmit::rejected();
        // 밉 · 면 · 배치는 공용 입구가 봤다(RHICheckedTextureReadback). 깊이 형식이 복사 원본이 되는지는 이 백엔드의 제약이라 여기서 본다.
        const RHITextureDesc& textureDesc    = pRecord->_desc;
        const bool            bDepth         = checked.isDepth();
        const bool            bCopyableDepth = pRecord->_wgpuFormat == WGPUTextureFormat_Depth32FloatStencil8 || pRecord->_wgpuFormat == WGPUTextureFormat_Depth32Float;
        if ( bDepth && bCopyableDepth == false )
        {
            // depth24plus 는 복사 원본이 될 수 없다(명세) — 이 장치는 depth32float-stencil8 이 없다(docs/agents/Platform.md).
            SW_LOG_ERROR_ID( "WebGPU.DepthReadbackUnsupported", "WebGPU: depth readback needs depth32float-stencil8, which this device lacks" );
            return RHITransferSubmit::rejected();
        }
        const uint32 rowCount       = outLayout._sizeBytes / MathUtil::max( outLayout._rowBytes, 1u );
        const uint32 paddedRowBytes = static_cast<uint32>( MathUtil::align( static_cast<uint64>( outLayout._rowBytes ), Internal::kRowPitchAlignment ) );

        WGPUBufferDescriptor bufferDesc{};
        bufferDesc.label        = WebGPURHIUtil::toStringView( "SW Texture Readback" );
        bufferDesc.usage        = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
        bufferDesc.size         = static_cast<uint64>( paddedRowBytes ) * rowCount;
        const WGPUBuffer buffer = wgpuDeviceCreateBuffer( _device, &bufferDesc );
        if ( buffer == nullptr )
            return RHITransferSubmit::rejected();

        WGPUCommandEncoderDescriptor encoderDesc{};
        const WGPUCommandEncoder     encoder = wgpuDeviceCreateCommandEncoder( _device, &encoderDesc );
        WGPUTexelCopyTextureInfo     source{};
        source.texture  = pRecord->_texture;
        source.mipLevel = checked.getMip();
        source.origin   = WGPUOrigin3D{ 0, 0, checked.getArraySlice() };
        source.aspect   = bDepth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
        WGPUTexelCopyBufferInfo target{};
        target.layout.bytesPerRow      = paddedRowBytes;
        target.layout.rowsPerImage     = rowCount;
        target.buffer                  = buffer;
        const RHIFormatBlockInfo block = RHIFormatInfo::getBlockInfo( textureDesc._format );
        const WGPUExtent3D       extent{ Internal::toPhysicalExtent( outLayout._width, block._blockWidth ), Internal::toPhysicalExtent( outLayout._height, block._blockHeight ), 1 };
        wgpuCommandEncoderCopyTextureToBuffer( encoder, &source, &target, &extent );
        WGPUCommandBufferDescriptor commandDesc{};
        WGPUCommandBuffer           commands = wgpuCommandEncoderFinish( encoder, &commandDesc );
        // 따로 제출한다 — 앞서 제출된 프레임 뒤에 실행되고(순서 규칙 3d) 지금 기록 중인 프레임은 아직 큐에 없다.
        wgpuQueueSubmit( _queue, 1, &commands );
        wgpuCommandBufferRelease( commands );
        wgpuCommandEncoderRelease( encoder );

        WebGPUTextureReadback payload{};
        payload._buffer                        = buffer;
        payload._layout                        = outLayout;
        payload._paddedRowBytes                = paddedRowBytes;
        payload._bDepth                        = bDepth ? SW_TRUE : SW_FALSE;
        unique_ptr<WebGPUTransferFence> probe  = make_unique<WebGPUTransferFence>();
        WebGPUTransferFence* const      pProbe = probe.get();
        const uint64                    serial = _transferQueue.enqueue( std::move( probe ) );
        pProbe->_pDevice                       = this;
        pProbe->_serial                        = serial;
        _readbackTable.add( serial, std::move( payload ) );
        // 매핑 콜백이 결과를 담고 표지를 켠다(결과는 시리얼로 표에서 찾는다 — 버려졌으면 버퍼만 놓는다).
        WGPUBufferMapCallbackInfo mapInfo{};
        mapInfo.mode      = WGPUCallbackMode_AllowSpontaneous;
        mapInfo.callback  = &WebGPURHIDevice::onReadbackMapped;
        mapInfo.userdata1 = pProbe;
        (void)wgpuBufferMapAsync( buffer, WGPUMapMode_Read, 0, bufferDesc.size, mapInfo );
        return _transferSerials.makeAccepted( serial );
    }

    void WebGPURHIDevice::onReadbackMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        (void)pUserdata2;
        WebGPUTransferFence* const pProbe  = static_cast<WebGPUTransferFence*>( pUserdata1 );
        WebGPURHIDevice* const     pDevice = pProbe->_pDevice;
        const uint64               serial  = pProbe->_serial;
        WebGPUTextureReadback      payload{};
        const bool                 bFound         = pDevice->_readbackTable.take( serial, payload );
        const bool                 bLive          = bFound && payload._bDiscarded == SW_FALSE;
        bool                       bFailed        = status != WGPUMapAsyncStatus_Success;
        const bool                 bLiveMapFailed = bLive && bFailed && status != WGPUMapAsyncStatus_CallbackCancelled;
        if ( bLive && status == WGPUMapAsyncStatus_Success )
        {
            const RHITextureMipSpan& layout   = payload._layout;
            const uint32             rowCount = layout._sizeBytes / MathUtil::max( layout._rowBytes, 1u );
            const uint8* const       pMapped  = static_cast<const uint8*>( wgpuBufferGetConstMappedRange( payload._buffer, 0, static_cast<size_t>( payload._paddedRowBytes ) * rowCount ) );
            if ( pMapped != nullptr )
            {
                payload._bytes.resize( layout._sizeBytes );
                for ( uint32 row = 0; row < rowCount; ++row )
                {
                    Memory::copy( payload._bytes.data() + static_cast<size_t>( row ) * layout._rowBytes, pMapped + static_cast<size_t>( row ) * payload._paddedRowBytes, layout._rowBytes );
                }
            }
            else
            {
                // 매핑 범위를 못 받으면 0 으로 찬 이미지가 정상 결과로 나간다 — 실패로 돌린다.
                SW_LOG_ERROR_ID( "WebGPU.ReadbackRangeMissing", "WebGPU: readback mapping succeeded but the mapped range is null" );
                bFailed = true;
            }
            wgpuBufferUnmap( payload._buffer );
        }
        else if ( bLiveMapFailed ) // 취소는 종료가 인스턴스를 놓은 것이다(`shutdownInternal`)
        {
            SW_LOG_ERROR_ID( "WebGPU.ReadbackMapFailed", "WebGPU: readback mapping failed (status %#): %#", static_cast<uint32>( status ), WebGPURHIUtil::fromStringView( message ) );
        }
        if ( payload._buffer != nullptr )
        {
            wgpuBufferDestroy( payload._buffer );
            wgpuBufferRelease( payload._buffer );
            payload._buffer = nullptr;
        }
        if ( bLive )
            pDevice->_readbackTable.add( serial, std::move( payload ) ); // 버퍼는 놓았다 — 남은 것은 바이트뿐이다(`takeTextureReadback`)
        if ( bFailed )
            pProbe->_bFailed.store( SW_TRUE );
        pProbe->_bDone.store( SW_TRUE );
    }

    AsyncLoadState WebGPURHIDevice::pollTransfer( RHITransferTicket ticket )
    {
        return RHITextureTransferUtil::pollTransfer( _transferSerials, ticket, [this]()
        {
            processCompletions();
            return true;
        } );
    }

    bool WebGPURHIDevice::takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes )
    {
        // 매핑 콜백이 바이트를 이미 옮겨 담았다(`onReadbackMapped`).
        return RHITextureTransferUtil::takeReadback( pollTransfer( ticket ), _readbackTable, ticket, getBackendName(), [&outBytes]( WebGPUTextureReadback& payload )
        {
            outBytes = std::move( payload._bytes );
            return true;
        } );
    }

    void WebGPURHIDevice::discardTextureReadback( RHITransferTicket ticket )
    {
        // 결과만 버린다. 매핑이 아직이면 버린 표시를 달아 표에 되넣고, 콜백이 그것을 보고 버퍼를 놓는다. 버퍼를 여기서 놓으면 진행 중 매핑이 끝나지 않은 버퍼를 놓는다.
        RHITextureTransferUtil::discardReadback( _transferSerials, _readbackTable, ticket, [this, ticket]( WebGPUTextureReadback& payload )
        {
            if ( payload._buffer == nullptr )
                return;
            payload._bytes.clear();
            payload._bDiscarded = SW_TRUE;
            _readbackTable.add( ticket._serial, std::move( payload ) );
        } );
    }

    // ------------------------------------------------------------------------------
    // bindless
    // ------------------------------------------------------------------------------
    uint64 WebGPURHIDevice::findAllocationBytesNative( RHIBufferHandle buffer ) const
    {
        const WebGPUBufferRecord* const pRecord = findBuffer( buffer );
        return pRecord != nullptr ? pRecord->_sizeBytes : kRHIMemoryUnknownBytes; // 할당 크기를 물을 API 가 없다
    }

    uint64 WebGPURHIDevice::findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& desc ) const
    {
        return RHIMemoryTracker::computeTextureLogicalBytes( desc ); // 깊이의 R32 실수 사본은 원본에 딸려 생기고 사라져 따로 세지 않는다
    }

    bool WebGPURHIDevice::describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const
    {
        // 완료 이벤트는 돌리지 않는다(기록 중에도 불린다). 첫 업로드 워터마크는 pollTransfer 와 beginFrame 의 processCompletions 가 올린다.
        const WebGPUTextureRecord* const pRecord = findTexture( texture );
        if ( pRecord == nullptr )
            return false;
        const RHITextureDesc& desc    = pRecord->_desc;
        outInfo._format               = desc._bIsDepthStencil != SW_FALSE ? constant::render::kDepthStencilFormat : desc._format;
        outInfo._width                = desc._width;
        outInfo._height               = desc._height;
        outInfo._mipLevels            = desc._mipLevels;
        outInfo._arraySize            = desc._arraySize;
        outInfo._bRenderTarget        = desc._bIsRenderTarget != SW_FALSE && desc._bIsDepthStencil == SW_FALSE ? SW_TRUE : SW_FALSE;
        outInfo._bDepthStencil        = desc._bIsDepthStencil;
        outInfo._dimension            = pRecord->_desc._dimension;
        outInfo._bShaderResource      = pRecord->_desc._bIsShaderResource;
        outInfo._bUnorderedAccess     = pRecord->_desc._bIsUnorderedAccess;
        outInfo._bFirstUploadComplete = _transferSerials.isFirstUploadComplete( *pRecord->_pUploadSerials ) ? SW_TRUE : SW_FALSE;
        return true;
    }

    RHITextureSRVIndex WebGPURHIDevice::registerBindlessTextureNative( RHITextureHandle texture )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHITextureSRVIndex{ _textureTable.allocate( WebGPUBindlessEntry{ 0, texture } ) };
    }

    bool WebGPURHIDevice::rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        // 바인드 그룹은 기록 때 번호를 뷰로 풀어 그 뷰로 캐시한다(`WebGPUBindGroupCache` — 번호 키가 아니다). 등록표 값만 바꾸면 다음 그룹이 새 뷰를 쓴다.
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return _textureTable.rebind( index, WebGPUBindlessEntry{ 0, texture } );
    }

    RHITextureSRVIndex WebGPURHIDevice::reserveBindlessTextureIndexNative()
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHITextureSRVIndex{ _textureTable.reserveIndex() };
    }

    bool WebGPURHIDevice::activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return _textureTable.assign( index, WebGPUBindlessEntry{ 0, texture }, RHIBindlessLink::Borrowed ); // 예약한 번호는 받은 쪽의 것이다
    }

    bool WebGPURHIDevice::unregisterBindlessTextureNative( RHITextureSRVIndex index )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return _textureTable.release( index, RHIBindlessReuse::Immediately );
    }

    RHIBufferSRVIndex WebGPURHIDevice::registerBindlessBufferSRVNative( RHIBufferHandle buffer )
    {
        if ( findBuffer( buffer ) == nullptr )
            return kInvalidDescriptorIndex;
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHIBufferSRVIndex{ _bufferTable.allocate( WebGPUBindlessEntry{ buffer } ) };
    }

    RHIBufferSRVIndex WebGPURHIDevice::registerBindlessBufferSRVNative( const RHIBufferSlice& slice )
    {
        WebGPUBindlessEntry entry{};
        entry._buffer      = slice._buffer;
        entry._sliceOffset = slice._offset;
        entry._sliceSize   = slice._size;
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHIBufferSRVIndex{ _bufferTable.allocate( entry ) };
    }

    bool WebGPURHIDevice::unregisterBindlessResourceNative( RHIBufferSRVIndex index )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return _bufferTable.release( index, RHIBindlessReuse::Immediately );
    }

    RHIUnorderedAccessIndex WebGPURHIDevice::registerBindlessBufferUAVNative( RHIBufferHandle buffer )
    {
        if ( findBuffer( buffer ) == nullptr )
            return kInvalidDescriptorIndex;
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHIUnorderedAccessIndex{ _uavTable.allocate( WebGPUBindlessEntry{ buffer } ) };
    }

    RHIUnorderedAccessIndex WebGPURHIDevice::registerBindlessTextureUAVNative( RHITextureHandle texture )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return RHIUnorderedAccessIndex{ _uavTable.allocate( WebGPUBindlessEntry{ 0, texture } ) };
    }

    bool WebGPURHIDevice::unregisterBindlessUAVNative( RHIUnorderedAccessIndex index )
    {
        UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return _uavTable.release( index, RHIBindlessReuse::Immediately );
    }
} // namespace sw
