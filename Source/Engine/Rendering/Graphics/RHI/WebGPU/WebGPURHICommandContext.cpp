#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPURHICommandContext.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"
#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPURHIDevice.h"

namespace sw
{
    IRHIDevice& WebGPURHICommandContext::getContextDevice() const
    {
        return *_pDevice;
    }

    bool WebGPURHICommandContext::hasNativeStream() const
    {
        // `getEncoder` 는 프레임 인코더를 쓴 것으로 표시하므로 부르지 않는다. 프레임 인코더는 프레임 밖이면 없다.
        if ( _pDevice == nullptr )
            return false;
        return _bOwnEncoder != SW_FALSE ? _ownEncoder != nullptr : _pDevice->getFrameEncoder() != nullptr;
    }

    namespace
    {
        struct WebGPURHICommandContextInternal
        {
            /** @brief 그룹 항목 하나에 버퍼 전체를 겁니다. */
            static WGPUBindGroupEntry makeBufferEntry( uint32 binding, WGPUBuffer buffer, uint64 offset, uint64 size )
            {
                WGPUBindGroupEntry entry{};
                entry.binding = binding;
                entry.buffer  = buffer;
                entry.offset  = offset;
                entry.size    = size;
                return entry;
            }

            static WGPUBindGroupEntry makeTextureEntry( uint32 binding, WGPUTextureView view )
            {
                WGPUBindGroupEntry entry{};
                entry.binding     = binding;
                entry.textureView = view;
                return entry;
            }

            static WGPUBindGroupEntry makeSamplerEntry( uint32 binding, WGPUSampler sampler )
            {
                WGPUBindGroupEntry entry{};
                entry.binding = binding;
                entry.sampler = sampler;
                return entry;
            }
        };
    } // namespace

    WebGPURHICommandContext::WebGPURHICommandContext( WebGPURHIDevice* pDevice, bool bOwnEncoder )
        : _pDevice{ pDevice }
        , _ownEncoder{ nullptr }
        , _finishedCommandBuffer{ nullptr }
        , _state{}
        , _listDebugGroupTarget{}
        , _listDeferredTimestampSlot{}
        , _deferredDebugGroupPopCount{ 0 }
        , _bOwnEncoder{ static_cast<uint8>( bOwnEncoder ? SW_TRUE : SW_FALSE ) }
        , _reserved{ 0 }
    {
        if ( _bOwnEncoder != SW_FALSE && _pDevice != nullptr )
            _pDevice->_liveCommandLists.add( this );
    }

    WebGPURHICommandContext::~WebGPURHICommandContext()
    {
        if ( _bOwnEncoder != SW_FALSE && _pDevice != nullptr )
            _pDevice->_liveCommandLists.remove( this );
        detachFromDevice();
    }

    void WebGPURHICommandContext::detachFromDevice()
    {
        // 패스 인코더는 놓기가 닫기를 겸한다. 패스 → 인코더 → 커맨드 버퍼 차례다.
        _state._computePass.reset();
        _state._renderPass.reset();
        _ownEncoder.reset();
        _finishedCommandBuffer.reset();
        _pDevice = nullptr;
    }

    WGPUCommandEncoder WebGPURHICommandContext::getEncoder() const
    {
        if ( _bOwnEncoder != SW_FALSE )
            return _ownEncoder.get();
        if ( _pDevice == nullptr )
            return nullptr;
        _pDevice->markFrameEncoderUsed();
        return _pDevice->getFrameEncoder();
    }

    void WebGPURHICommandContext::beginCommandList()
    {
        if ( _bOwnEncoder == SW_FALSE || _pDevice == nullptr )
            return;
        // 넘기지 않은 지난 기록이 있으면 다시 기록하며 버린다(다른 백엔드도 리스트를 다시 열면 앞 기록을 버린다).
        _finishedCommandBuffer.reset();
        WGPUCommandEncoderDescriptor desc{};
        desc.label = WebGPURHIUtil::toStringView( "SW Command List" );
        _ownEncoder.reset( wgpuDeviceCreateCommandEncoder( _pDevice->_device.get(), &desc ) );
        _state = RecordingState{};
        // 표지 · 미룬 일은 인코더마다다 — 지난 기록에 남은 것은 새 인코더에 짝이 없다.
        _listDebugGroupTarget.clear();
        _listDeferredTimestampSlot.clear();
        _deferredDebugGroupPopCount = 0;
        resetBindings();
    }

    void WebGPURHICommandContext::endCommandListNative()
    {
        if ( _bOwnEncoder == SW_FALSE || _ownEncoder == nullptr )
            return;
        endComputePass();
        WGPUCommandBufferDescriptor desc{};
        _finishedCommandBuffer.reset( wgpuCommandEncoderFinish( _ownEncoder.get(), &desc ) );
        _ownEncoder.reset();
    }

    WebGPUOwned<WGPUCommandBuffer> WebGPURHICommandContext::takeFinishedCommandBuffer()
    {
        return std::move( _finishedCommandBuffer );
    }

    void WebGPURHICommandContext::endComputePass()
    {
        _state._computePass.reset(); // 놓기가 패스를 닫는다
    }

    WGPUComputePassEncoder WebGPURHICommandContext::ensureComputePass()
    {
        if ( _state._computePass != nullptr )
            return _state._computePass.get();
        const WGPUCommandEncoder encoder = getEncoder();
        if ( encoder == nullptr )
            return nullptr;
        WGPUComputePassDescriptor desc{};
        _state._computePass.reset( wgpuCommandEncoderBeginComputePass( encoder, &desc ) );
        _state._boundComputePSO                                           = nullptr; // 새 패스 인코더는 파이프라인 · 그룹이 비어 있다
        _state._arrSetGroup[static_cast<uint32>( RHIBindPoint::Compute )] = BoundGroup{};
        return _state._computePass.get();
    }

    // ------------------------------------------------------------------------------
    // 렌더 패스
    // ------------------------------------------------------------------------------
    // 길이 유지(긴 함수 정리 기준): 컬러 첨부 · 깊이 첨부 · 패스 시작 · 기본 뷰포트의 순서가 곧 의미라 나누지 않는다.
    RHIRenderPassBeginResult WebGPURHICommandContext::beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent )
    {
        endComputePass();
        const WGPUCommandEncoder encoder = getEncoder();

        WGPURenderPassColorAttachment arrColor[kMaxColorAttachments]{};
        uint32                        colorCount = 0;
        if ( beginInfo._bBindColor != SW_FALSE )
        {
            for ( uint32 attachment = 0; attachment < beginInfo.getBoundColorCount(); ++attachment )
            {
                WGPUTextureView        view   = nullptr;
                const RHITextureHandle handle = beginInfo._arrColorTarget[attachment];
                if ( handle == kRHIBackBufferTexture && attachment == 0 )
                {
                    // 백버퍼는 이 프레임에 받은 스왑체인 텍스처다(메인 창은 여기서 처음 받는다). 없으면(최소화 · 다시 구성) 이 패스의 그리기를 알리지 않고 버린다.
                    const WebGPURHIDevice::SwapChain* pSwapChain = _pDevice->useSwapChain( beginInfo._pSwapChain );
                    if ( pSwapChain == nullptr )
                        return RHIRenderPassBeginResult::NoBackBuffer;
                    view            = pSwapChain->getCurrentView();
                    outTargetExtent = pSwapChain->getImageExtent();
                }
                else
                {
                    const WebGPURHIDevice::TextureRecord* pTexture = _pDevice->findTexture( handle );
                    const uint32                          slice    = beginInfo._arrColorTargetSlice[attachment];
                    const uint32                          mip      = beginInfo._arrColorTargetMip[attachment];
                    view                                           = pTexture != nullptr ? pTexture->findAttachmentView( slice, mip ) : nullptr;
                    // 첨부 하나라도 뷰가 없으면 패스를 열지 않는다. 첨부를 줄여 열면 셰이더의 출력 칸과 맞지 않는 MRT 로 그린다.
                    if ( view == nullptr )
                        return RHIRenderPassBeginResult::Failed;
                    if ( attachment == 0 )
                        outTargetExtent = RHIPhysicalExtent{ MathUtil::getMipExtent( pTexture->_desc._width, mip ), MathUtil::getMipExtent( pTexture->_desc._height, mip ) };
                }
                WGPURenderPassColorAttachment& color = arrColor[colorCount++];
                const float4&                  clear = beginInfo._arrClearColor[attachment];
                color.view                           = view;
                color.depthSlice                     = WGPU_DEPTH_SLICE_UNDEFINED;
                color.loadOp                         = WebGPURHIUtil::toLoadOp( beginInfo._arrLoadOp[attachment] );
                color.storeOp                        = WebGPURHIUtil::toStoreOp( beginInfo._arrStoreOp[attachment] );
                color.clearValue                     = WGPUColor{ clear._x, clear._y, clear._z, clear._w };
            }
        }

        WGPURenderPassDepthStencilAttachment depth{};
        bool                                 bDepth = false;
        if ( beginInfo._depthTarget != nullptr )
        {
            WebGPURHIDevice::TextureRecord* const pDepth    = _pDevice->findTexture( beginInfo._depthTarget );
            const WGPUTextureView                 depthView = pDepth != nullptr ? pDepth->findAttachmentView( beginInfo._depthTargetSlice, beginInfo._depthTargetMip ) : nullptr;
            if ( depthView == nullptr )
                return RHIRenderPassBeginResult::Failed;
            ++pDepth->_depthWriteCount; // 셰이더가 읽는 R32 사본을 낡았다고 적는다(encodeDepthSampleCopy 가 다음 읽기 전에 옮긴다)
            bDepth                  = true;
            depth.view              = depthView;
            depth.depthLoadOp       = WebGPURHIUtil::toLoadOp( beginInfo._depthLoadOp );
            depth.depthStoreOp      = WebGPURHIUtil::toStoreOp( beginInfo._depthStoreOp );
            depth.depthClearValue   = beginInfo._clearDepth;
            depth.stencilLoadOp     = depth.depthLoadOp; // 스텐실이 있는 형식은 두 칸을 다 적어야 한다(없는 형식에 적으면 검증 오류라 아래에서 지운다)
            depth.stencilStoreOp    = depth.depthStoreOp;
            depth.stencilClearValue = beginInfo._clearStencil;
            const bool bHasStencil  = WebGPURHIUtil::hasStencilAspect( pDepth->_wgpuFormat );
            if ( bHasStencil == false )
            {
                depth.stencilLoadOp  = WGPULoadOp_Undefined;
                depth.stencilStoreOp = WGPUStoreOp_Undefined;
            }
            if ( colorCount == 0 )
                outTargetExtent = RHIPhysicalExtent{ MathUtil::getMipExtent( pDepth->_desc._width, beginInfo._depthTargetMip ), MathUtil::getMipExtent( pDepth->_desc._height, beginInfo._depthTargetMip ) };
        }

        WGPURenderPassDescriptor passDesc{};
        passDesc.colorAttachmentCount   = colorCount;
        passDesc.colorAttachments       = colorCount > 0 ? arrColor : nullptr;
        passDesc.depthStencilAttachment = bDepth ? &depth : nullptr;
        _state._renderPass.reset( wgpuCommandEncoderBeginRenderPass( encoder, &passDesc ) );
        _state._boundRenderPSO                                             = nullptr;
        _state._arrSetGroup[static_cast<uint32>( RHIBindPoint::Graphics )] = BoundGroup{};
        if ( _state._renderPass == nullptr )
            return RHIRenderPassBeginResult::Failed;
        return RHIRenderPassBeginResult::Begun;
    }

    void WebGPURHICommandContext::endRenderPassNative()
    {
        if ( _state._renderPass == nullptr )
            return;
        _state._renderPass.reset(); // 놓기가 패스를 닫는다
        _state._boundRenderPSO = nullptr;
        // 열어 둔 패스 사이에 온 명령 인코더 일(시각 · 그룹 닫기)을 이제 낸다. 온 차례 그대로다(시각은 그 패스의 그룹 안이었다).
        for ( const uint32 slotIndex : _listDeferredTimestampSlot )
        {
            writeTimestamp( slotIndex );
        }
        _listDeferredTimestampSlot.clear();
        if ( _deferredDebugGroupPopCount == 0 )
            return;
        const WGPUCommandEncoder encoder = getEncoder();
        for ( ; _deferredDebugGroupPopCount > 0; --_deferredDebugGroupPopCount )
        {
            if ( encoder != nullptr )
                wgpuCommandEncoderPopDebugGroup( encoder );
        }
    }

    void WebGPURHICommandContext::setViewportNative( const RHIViewport& viewport )
    {
        if ( _state._renderPass != nullptr )
            wgpuRenderPassEncoderSetViewport( _state._renderPass.get(), viewport._x, viewport._y, viewport._width, viewport._height, viewport._minDepth, viewport._maxDepth );
    }

    void WebGPURHICommandContext::setScissorRectNative( const RHIScissorRect& rect )
    {
        if ( _state._renderPass != nullptr )
            wgpuRenderPassEncoderSetScissorRect( _state._renderPass.get(), rect._x, rect._y, rect._width, rect._height );
    }

    // ------------------------------------------------------------------------------
    // 슬롯
    // ------------------------------------------------------------------------------
    void WebGPURHICommandContext::updateConstantBufferNative( const RHICheckedBufferWrite& write )
    {
        // 기록 중 갱신은 상수 링의 새 칸으로 이름을 바꾼다 — 같은 버퍼를 한 프레임에 여러 번 갱신해도 앞서 기록한 그리기는 제 칸을 읽는다(DX11 WRITE_DISCARD 와 같은 뜻).
        WebGPURHIDevice::BufferRecord* const pRecord = _pDevice != nullptr ? _pDevice->findBuffer( write.getBuffer() ) : nullptr;
        if ( pRecord == nullptr )
            return;
        WGPUBuffer ringBuffer = nullptr;
        uint64     ringOffset = 0;
        // 묶음은 버퍼 크기만큼 건다(`getOrCreateBindGroup`) — 일부만 갱신해도 칸은 버퍼 크기를 잡는다. 작게 잡으면 다음 칸을 읽고, 링 끝에서는 범위를 넘어 묶음 생성이 검증 오류다.
        // 크기는 입구가 버퍼 크기 안으로 봤다.
        _pDevice->allocateConstantSlice( write.getData(), write.getSize(), pRecord->_sizeBytes, ringBuffer, ringOffset );
        pRecord->_overrideSerial = _pDevice->getFrameSerial();
        pRecord->_overrideBuffer = ringBuffer;
        pRecord->_overrideOffset = ringOffset;
    }

    WGPUTextureView WebGPURHICommandContext::resolveSampledView( uint32 slot, RHIDescriptorIndex index ) const
    {
        const RHIBindlessResourceEntry        entry    = _pDevice->_bindless.findTexture( RHITextureSRVIndex{ index } );
        const WebGPURHIDevice::TextureRecord* pTexture = entry._texture != nullptr ? _pDevice->findTexture( entry._texture ) : nullptr;
        if ( pTexture == nullptr )
        {
            if ( index != kInvalidDescriptorIndex )
                _pDevice->getDrawDiagnostics().reportDescriptorNotRegistered( "t", slot, index );
            return _pDevice->_defaultTextureView.get();
        }
        // 깊이 텍스처의 샘플 뷰는 R32 사본이다 — 깊이를 쓴 뒤 옮기지 않았으면 낡은 깊이(또는 0)를 읽는다. 부르는 쪽이 `transitionTextureToShaderRead` 를 빠뜨렸다.
        if ( pTexture->_depthSampleTexture != nullptr && pTexture->_depthCopySourceWriteCount != pTexture->_depthWriteCount )
        {
            SW_LOG_ERROR_ONCE_ID( "WebGPU.DepthSampledWithoutPrepare", "WebGPU: a depth texture (%#x%#) is sampled without transitionTextureToShaderRead after a depth write - its R32 copy is stale",
                                  pTexture->_desc._width, pTexture->_desc._height );
        }
        return pTexture->_sampleView.get();
    }

    // 길이 유지(긴 함수 정리 기준): 바인딩 번호의 띠(b · t · s · u)마다 한 갈래라 나누면 같은 표를 네 번 넘긴다.
    WebGPURHICommandContext::BoundGroup WebGPURHICommandContext::getOrCreateBindGroup( const WebGPUPipelineRecord& pipeline, RHIBindPoint point )
    {
        namespace wgpu = shaderslot::wgpu;
        using Internal = WebGPURHICommandContextInternal;
        BoundGroup bound{};
        if ( pipeline._groupLayout == nullptr || pipeline._listBinding.empty() )
            return bound;
        // 메모 · 그룹 캐시 · 상수 링은 잠그지 않는다. 병렬 기록이 없는 계약(WebGPURHIDevice.cpp 의 static_assert, FrameGraphExecutor · RenderGraph 가 그 능력으로 거른다)을
        // 루트 상수가 바뀌지 않은 그리기에서도 Debug 에서 스레드로 확인한다(`allocateConstantSlice` 의 확인은 새 칸을 받을 때만 지난다).
        _pDevice->assumeRenderThreadRole();
        // 그룹은 슬롯 전부로 짓는다. 걸지 않은 칸은 아래에서 빈 자원이다. 앞 그리기 뒤로 슬롯 비트 · 번호 표 · 자원 파괴가 없었으면 t · s · u 항목은 메모의 것이다
        // (언리얼 RHI state cache 처럼 바뀐 것만 다시 푼다). 시리얼은 항목을 풀기 전에 읽는다 — 그 사이 등록이 끼면 다음 그리기가 다시 푼다.
        RHIShaderSlots&                      slots           = _bindings.getSlots( point );
        RHIRecordingBindings::RootConstants& constants       = _bindings.getRootConstants( point );
        RecordingState::RootSlice&           rootSlice       = _state._arrRootSlice[static_cast<uint32>( point )];
        const RHIDrawDiagnostics&            diagnostics     = _pDevice->getDrawDiagnostics();
        WebGPURHIDevice::BindGroupCache&     cache           = _pDevice->_bindGroupCache;
        RecordingState::BindGroupMemo&       memo            = _state._arrGroupMemo[static_cast<uint32>( point )];
        const uint64                         bindlessSerial  = _pDevice->findBindlessChangeSerial();
        const bool                           bSlotsChanged   = slots.consumeDirty();
        const bool                           bMemoUsable     = memo._group != nullptr && memo._generation == cache.getGeneration() && memo._layout == pipeline._groupLayout.get();
        const bool                           bReuseResources = bMemoUsable && bSlotsChanged == false && memo._bindlessSerial == bindlessSerial;
        vector<WGPUBindGroupEntry>&          listEntry       = _state._listScratchEntry;
        // 버퍼 전체를 건다. 버퍼가 없으면 빈 버퍼다(안 걸린 자리가 읽는 값 — DX11 · GL 의 빈 뷰와 같다).
        const auto makeWholeBufferEntry = [this]( uint32 binding, const WebGPURHIDevice::BufferRecord* pBuffer )
        {
            return pBuffer != nullptr ? Internal::makeBufferEntry( binding, pBuffer->_buffer.get(), 0, pBuffer->_sizeBytes ) : Internal::makeBufferEntry( binding, _pDevice->_defaultBuffer.get(), 0, WGPU_WHOLE_SIZE );
        };
        listEntry.clear();
        listEntry.reserve( pipeline._listBinding.size() );
        for ( size_t bindingIndex = 0; bindingIndex < pipeline._listBinding.size(); ++bindingIndex )
        {
            const WebGPUPipelineRecord::Binding& pipelineBinding = pipeline._listBinding[bindingIndex];
            const uint32                         binding         = pipelineBinding._binding;
            if ( bReuseResources && binding >= wgpu::kTShift )
            {
                listEntry.push_back( memo._listEntry[bindingIndex] ); // 같은 레이아웃 = 같은 파이프라인이라 칸 차례가 같다
                continue;
            }
            if ( binding >= wgpu::kUShift )
            {
                const uint32                   slot  = binding - wgpu::kUShift;
                const RHIDescriptorIndex       index = slot < RHIShaderSlots::kUnorderedAccessCount ? slots.get( RHIShaderSlotType::UnorderedAccess, slot ) : kInvalidDescriptorIndex;
                const RHIBindlessResourceEntry entry = _pDevice->_bindless.findUAV( RHIUnorderedAccessIndex{ index } );
                if ( entry._texture != nullptr )
                {
                    const WebGPURHIDevice::TextureRecord* pTexture = _pDevice->findTexture( entry._texture );
                    if ( pTexture != nullptr && pTexture->_listSliceView.empty() == false )
                    {
                        listEntry.push_back( Internal::makeTextureEntry( binding, pTexture->_listSliceView[0].get() ) );
                        continue;
                    }
                }
                const WebGPURHIDevice::BufferRecord* pBuffer = entry._buffer != nullptr ? _pDevice->_buffers.find( entry._buffer ) : nullptr;
                if ( pBuffer == nullptr && index != kInvalidDescriptorIndex )
                    diagnostics.reportDescriptorNotRegistered( "u", slot, index );
                // 셰이더가 쓰는 쓰기 자리를 엔진이 걸지 않았으면 빈 버퍼에 쓴다. DX11 · GL 도 안 걸린 UAV 쓰기를 버린다(같은 결과).
                listEntry.push_back( makeWholeBufferEntry( binding, pBuffer ) );
                continue;
            }
            if ( binding >= wgpu::kSShift )
            {
                const uint32 slot        = binding - wgpu::kSShift;
                const uint32 staticIndex = slot >= shaderslot::dx11::kStaticSampler0 ? slot - shaderslot::dx11::kStaticSampler0 : 0u;
                const uint32 safeIndex   = staticIndex < shaderslot::kStaticSamplerArrayCount ? staticIndex : 0u;
                listEntry.push_back( Internal::makeSamplerEntry( binding, _pDevice->_arrStaticSampler[safeIndex].get() ) );
                continue;
            }
            if ( binding >= wgpu::kTShift )
            {
                const uint32             slot       = binding - wgpu::kTShift;
                const bool               bTextureAt = slot >= shaderslot::kMaterialTexture0; // 머티리얼(t16..) · 엔진 텍스처 칸(t32..)은 텍스처, 그 앞 띠는 구조 버퍼다(binding_slots.hlsli 2)
                const RHIDescriptorIndex index      = slot < RHIShaderSlots::kShaderResourceCount ? slots.get( RHIShaderSlotType::ShaderResource, slot ) : kInvalidDescriptorIndex;
                if ( bTextureAt )
                {
                    listEntry.push_back( Internal::makeTextureEntry( binding, resolveSampledView( slot, index ) ) );
                    continue;
                }
                const RHIBindlessResourceEntry       entry   = _pDevice->_bindless.findBuffer( RHIBufferSRVIndex{ index } );
                const WebGPURHIDevice::BufferRecord* pBuffer = entry._buffer != nullptr ? _pDevice->_buffers.find( entry._buffer ) : nullptr;
                if ( pBuffer == nullptr && index != kInvalidDescriptorIndex )
                    diagnostics.reportDescriptorNotRegistered( "t", slot, index );
                // 읽기 버퍼 자리는 버퍼 전체를 storage 로 건다. 구간 등록(상수 페이지)이나 Storage 용도가 없는 버퍼를 그대로 걸면 묶음 생성이 검증 오류다
                // (https://gpuweb.github.io/gpuweb/#bind-group-creation — storage 는 STORAGE 용도). 알리고 빈 버퍼를 건다.
                const bool bStorage = pBuffer != nullptr && entry._sliceSize == 0 && ( pBuffer->_usage & WGPUBufferUsage_Storage ) != 0;
                if ( pBuffer != nullptr && bStorage == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "WebGPU.ShaderResourceNotStorage", "WebGPU: t%# holds a constant buffer slice or a buffer without storage usage (index %#) - bound an empty buffer", slot, static_cast<uint32>( index ) );
                    pBuffer = nullptr;
                }
                // 안 걸린 읽기 버퍼는 빈 버퍼다 — 셰이더는 PassCB 의 인덱스가 무효면 읽지 않는다(DX11 · GL 의 빈 SRV 와 같다).
                listEntry.push_back( makeWholeBufferEntry( binding, pBuffer ) );
                continue;
            }
            const uint32       slot       = binding - wgpu::kBShift;
            WGPUBindGroupEntry groupEntry = makeWholeBufferEntry( binding, nullptr );
            if ( slot == shaderslot::kRootConstantEmulationSlot )
            {
                const bool bNeedSlice = constants.isDirty() || rootSlice._serial != _pDevice->getFrameSerial() || rootSlice._buffer == nullptr;
                if ( bNeedSlice )
                {
                    _pDevice->allocateConstantSlice( constants._arrDword, sizeof( constants._arrDword ), sizeof( constants._arrDword ), rootSlice._buffer, rootSlice._offset );
                    rootSlice._serial = _pDevice->getFrameSerial();
                    constants.markFlushed();
                }
                groupEntry = Internal::makeBufferEntry( binding, rootSlice._buffer, rootSlice._offset, sizeof( constants._arrDword ) );
            }
            else
            {
                const RHIDescriptorIndex             index   = slot < RHIShaderSlots::kConstantBufferCount ? slots.get( RHIShaderSlotType::ConstantBuffer, slot ) : kInvalidDescriptorIndex;
                const RHIBindlessResourceEntry       entry   = _pDevice->_bindless.findBuffer( RHIBufferSRVIndex{ index } );
                const WebGPURHIDevice::BufferRecord* pBuffer = entry._buffer != nullptr ? _pDevice->_buffers.find( entry._buffer ) : nullptr;
                if ( pBuffer == nullptr )
                {
                    if ( index != kInvalidDescriptorIndex )
                        diagnostics.reportDescriptorNotRegistered( "b", slot, index );
                }
                else if ( entry._sliceSize != 0 )
                {
                    // 상수 버퍼 페이지의 구간이면 그 오프셋 · 크기만 건다(감사 R-4). 구간은 팩토리 갱신만 받아 이름 바꾼 칸이 없다.
                    groupEntry = Internal::makeBufferEntry( binding, pBuffer->_buffer.get(), entry._sliceOffset, entry._sliceSize );
                }
                else
                {
                    const bool bRenamed = pBuffer->_overrideSerial == _pDevice->getFrameSerial() && pBuffer->_overrideBuffer != nullptr;
                    groupEntry          = bRenamed ? Internal::makeBufferEntry( binding, pBuffer->_overrideBuffer, pBuffer->_overrideOffset, pBuffer->_sizeBytes )
                                                   : makeWholeBufferEntry( binding, pBuffer );
                }
            }
            // 동적 오프셋 칸은 오프셋을 그룹 밖으로 뺀다 — 링 칸만 바뀐 그리기는 같은 그룹이다. 오프셋은 그룹 항목 오프셋과 같은 256 정렬이다(링 · 페이지가 맞춘다).
            if ( pipelineBinding._bDynamicOffset != SW_FALSE )
            {
                SW_ASSERT( groupEntry.offset <= MathUtil::kMaxUInt32 ); // setBindGroup 의 동적 오프셋은 u32 다
                bound._arrDynamicOffset[bound._dynamicOffsetCount++] = static_cast<uint32>( groupEntry.offset );
                groupEntry.offset                                    = 0;
            }
            listEntry.push_back( groupEntry );
        }
        // 앞 그리기와 항목이 같으면(같은 PSO 묶음의 연속 그리기가 흔하다) 캐시의 해시 · 맵 검색 없이 그 그룹을 다시 건다.
        memo._bindlessSerial = bindlessSerial;
        if ( bMemoUsable && WebGPURHIDevice::BindGroupCache::isSameEntryList( memo._listEntry, listEntry ) )
        {
            cache.recordReuse();
            bound._group = memo._group;
            return bound;
        }
        // 같은 (레이아웃, 항목) 은 한 번만 짓는다(프레임을 넘겨 든다) — 브라우저에서 그룹 하나는 JS 객체 하나라 그리기마다 지으면 GC 압력이 그리기 수만큼 는다.
        bound._group     = cache.getOrCreate( _pDevice->_device.get(), pipeline._groupLayout.get(), listEntry );
        memo._layout     = pipeline._groupLayout.get();
        memo._group      = bound._group;
        memo._generation = cache.getGeneration();
        std::swap( memo._listEntry, listEntry );
        return bound;
    }

    // ------------------------------------------------------------------------------
    // 그리기
    // ------------------------------------------------------------------------------
    bool WebGPURHICommandContext::prepareDraw()
    {
        const WebGPUPipelineRecord* pPipeline =
            requirePipeline( _pDevice->_pipelines.find( _bindings._graphicsPSO ), RHIBindPoint::Graphics, []( const WebGPUPipelineRecord& record )
        { return record._renderPipeline != nullptr; } );
        if ( _state._boundRenderPSO != _bindings._graphicsPSO )
        {
            wgpuRenderPassEncoderSetPipeline( _state._renderPass.get(), pPipeline->_renderPipeline.get() );
            wgpuRenderPassEncoderSetStencilReference( _state._renderPass.get(), pPipeline->_stencilRef );
            _state._boundRenderPSO = _bindings._graphicsPSO;
        }
        const bool bBound = _bindings._geometry.bindVertexBuffersForDraw( _pDevice->getDrawDiagnostics(), pPipeline->_vertexLayout, [this]( uint32 slot, const RHIBufferBinding& binding )
        {
            const WebGPURHIDevice::BufferRecord* pBuffer = _pDevice->findBuffer( binding._buffer );
            if ( pBuffer == nullptr || binding._offset > pBuffer->_sizeBytes ) // 크기에서 시작 바이트를 빼므로 넘는 시작은 uint64 가 감긴다
                return false;
            wgpuRenderPassEncoderSetVertexBuffer( _state._renderPass.get(), slot, pBuffer->_buffer.get(), binding._offset, pBuffer->_sizeBytes - binding._offset );
            return true;
        } );
        if ( bBound == false )
            return false;
        const BoundGroup bound = getOrCreateBindGroup( *pPipeline, RHIBindPoint::Graphics );
        // 그룹은 캐시가 가진다 — 인코더가 기록한 동안 붙들고 있다(명세). 열린 패스에 이미 건 그룹 · 오프셋이면 다시 걸지 않는다.
        BoundGroup& setGroup = _state._arrSetGroup[static_cast<uint32>( RHIBindPoint::Graphics )];
        if ( bound._group != nullptr && bound.isSame( setGroup ) == false )
        {
            wgpuRenderPassEncoderSetBindGroup( _state._renderPass.get(), 0, bound._group, bound._dynamicOffsetCount, bound._arrDynamicOffset );
            setGroup = bound;
        }
        return true;
    }

    bool WebGPURHICommandContext::prepareIndexBuffer()
    {
        return _bindings._geometry.bindIndexBufferForDraw( _pDevice->getDrawDiagnostics(), [this]( const RHIBufferBinding& binding )
        {
            const WebGPURHIDevice::BufferRecord* pBuffer = _pDevice->findBuffer( binding._buffer );
            if ( pBuffer == nullptr || binding._offset > pBuffer->_sizeBytes ) // 정점 버퍼와 같은 감김
                return false;
            const WGPUIndexFormat format = binding.isIndex16Bit() ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
            wgpuRenderPassEncoderSetIndexBuffer( _state._renderPass.get(), pBuffer->_buffer.get(), format, binding._offset, pBuffer->_sizeBytes - binding._offset );
            return true;
        } );
    }

    void WebGPURHICommandContext::drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )
    {
        if ( _state._renderPass == nullptr || prepareDraw() == false )
            return;
        wgpuRenderPassEncoderDraw( _state._renderPass.get(), vertexCount, instanceCount, startVertex, startInstance );
    }

    void WebGPURHICommandContext::drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance )
    {
        if ( _state._renderPass == nullptr || prepareDraw() == false )
            return;
        if ( prepareIndexBuffer() == false )
            return;
        wgpuRenderPassEncoderDrawIndexed( _state._renderPass.get(), indexCount, instanceCount, startIndex, baseVertex, startInstance );
    }

    void WebGPURHICommandContext::drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed )
    {
        // 멀티 드로우 · count 버퍼가 없다(`_bMultiDrawIndirect` 거짓) — 인자마다 한 번씩 낸다(DX11 의 루프와 같다). count 버퍼를 넘긴 호출은 능력을 무시한 결함이다.
        if ( args.getCountBuffer() != nullptr )
            FatalFormat::reportFatalError( "WebGPU %# 에 개수 버퍼가 왔다 - 이 백엔드는 멀티 드로우 간접을 알리지 않았다", bIndexed ? "drawIndexedIndirect" : "drawIndirect" );
        const WebGPURHIDevice::BufferRecord* pArgs     = _pDevice->findBuffer( args.getArgumentBuffer() );
        const bool                           bNoTarget = _state._renderPass == nullptr || pArgs == nullptr;
        if ( bNoTarget || prepareDraw() == false )
            return;
        if ( bIndexed && prepareIndexBuffer() == false )
            return;
        const uint64 stride = bIndexed ? sizeof( RHIDrawIndexedIndirectCommand ) : sizeof( RHIDrawIndirectCommand );
        for ( uint32 drawIndex = 0; drawIndex < args.getCommandCount(); ++drawIndex )
        {
            const uint64 offset = args.getArgumentOffset() + drawIndex * stride;
            if ( bIndexed )
                wgpuRenderPassEncoderDrawIndexedIndirect( _state._renderPass.get(), pArgs->_buffer.get(), offset );
            else
                wgpuRenderPassEncoderDrawIndirect( _state._renderPass.get(), pArgs->_buffer.get(), offset );
        }
    }

    // ------------------------------------------------------------------------------
    // 계산
    // ------------------------------------------------------------------------------
    WGPUComputePassEncoder WebGPURHICommandContext::prepareDispatch()
    {
        const WebGPUPipelineRecord* pPipeline =
            requirePipeline( _pDevice->_pipelines.find( _bindings._computePSO ), RHIBindPoint::Compute, []( const WebGPUPipelineRecord& record )
        { return record._computePipeline != nullptr; } );
        const WGPUComputePassEncoder pass = ensureComputePass();
        if ( pass == nullptr )
            return nullptr;
        if ( _state._boundComputePSO != _bindings._computePSO )
        {
            wgpuComputePassEncoderSetPipeline( pass, pPipeline->_computePipeline.get() );
            _state._boundComputePSO = _bindings._computePSO;
        }
        const BoundGroup bound    = getOrCreateBindGroup( *pPipeline, RHIBindPoint::Compute );
        BoundGroup&      setGroup = _state._arrSetGroup[static_cast<uint32>( RHIBindPoint::Compute )];
        if ( bound._group != nullptr && bound.isSame( setGroup ) == false )
        {
            wgpuComputePassEncoderSetBindGroup( pass, 0, bound._group, bound._dynamicOffsetCount, bound._arrDynamicOffset );
            setGroup = bound;
        }
        return pass;
    }

    void WebGPURHICommandContext::dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ )
    {
        const WGPUComputePassEncoder pass = prepareDispatch();
        if ( pass != nullptr )
            wgpuComputePassEncoderDispatchWorkgroups( pass, threadGroupCountX, threadGroupCountY, threadGroupCountZ );
    }

    void WebGPURHICommandContext::dispatchIndirectNative( const RHICheckedIndirectArgs& args )
    {
        const WebGPURHIDevice::BufferRecord* pArgs = _pDevice->findBuffer( args.getArgumentBuffer() );
        const WGPUComputePassEncoder         pass  = pArgs != nullptr ? prepareDispatch() : nullptr;
        if ( pass != nullptr )
            wgpuComputePassEncoderDispatchWorkgroupsIndirect( pass, pArgs->_buffer.get(), args.getArgumentOffset() );
    }

    // ------------------------------------------------------------------------------
    // 패스 밖의 일
    // ------------------------------------------------------------------------------
    void WebGPURHICommandContext::blitTextureNative( const RHICheckedTextureBlit& blit )
    {
        endComputePass();
        const WGPUCommandEncoder encoder = getEncoder();
        // `kRHIBackBufferTexture` 는 백버퍼다. 표면 텍스처는 CopySrc | CopyDst 로 구성한다(`WebGPURHIDevice::SwapChain::configure`).
        const auto resolve = [this]( RHITextureHandle handle ) -> WGPUTexture
        {
            if ( handle == kRHIBackBufferTexture )
            {
                const WebGPURHIDevice::SwapChain* const pMain = _pDevice->useSwapChain( nullptr ); // 메인 창 텍스처를 처음 쓰는 자리면 여기서 받는다
                return pMain != nullptr ? pMain->getCurrentTexture() : nullptr;
            }
            const WebGPURHIDevice::TextureRecord* const pRecord = _pDevice->findTexture( handle );
            return pRecord != nullptr ? pRecord->_texture.get() : nullptr;
        };
        const WGPUTexture sourceTexture      = resolve( blit.getSource() );
        const WGPUTexture destinationTexture = resolve( blit.getDestination() );
        if ( sourceTexture == nullptr || destinationTexture == nullptr )
            return;
        if ( blit.isResolve() )
        {
            // 리졸브 명령이 따로 없다 — 원본을 첨부로 열고 닫는 패스가 resolveTarget 에 푼다. 두 텍스처의 크기 · 형식은 공용 입구가 맞췄고, 멀티샘플인 백버퍼는 없다.
            // https://www.w3.org/TR/webgpu/#dom-gpurenderpasscolorattachment-resolvetarget
            const WebGPURHIDevice::TextureRecord* const pSource = _pDevice->findTexture( blit.getSource() );
            const WebGPURHIDevice::TextureRecord* const pTarget = _pDevice->findTexture( blit.getDestination() );
            if ( pSource == nullptr || pTarget == nullptr )
                return;
            WGPURenderPassColorAttachment color{};
            color.view          = pSource->findAttachmentView( 0, 0 );
            color.resolveTarget = pTarget->findAttachmentView( 0, 0 );
            color.depthSlice    = WGPU_DEPTH_SLICE_UNDEFINED;
            color.loadOp        = WGPULoadOp_Load;
            color.storeOp       = WGPUStoreOp_Store;
            WGPURenderPassDescriptor passDesc{};
            passDesc.label                = WebGPURHIUtil::toStringView( "SW Resolve" );
            passDesc.colorAttachmentCount = 1;
            passDesc.colorAttachments     = &color;
            const WebGPUOwned<WGPURenderPassEncoder> pass{ wgpuCommandEncoderBeginRenderPass( encoder, &passDesc ) }; // 소유자가 끝(End)내고 놓는다
            return;
        }
        // 형식 · 크기가 같은 밉 0 · 면 0 전체다(공용 입구가 맞췄다). 겹치는 부분만 자르지 않는다.
        // https://www.w3.org/TR/webgpu/#dom-gpucommandencoder-copytexturetotexture
        WGPUTexelCopyTextureInfo source{};
        source.texture = sourceTexture;
        WGPUTexelCopyTextureInfo target{};
        target.texture = destinationTexture;
        const WGPUExtent3D extent{ blit.getWidth(), blit.getHeight(), 1 };
        wgpuCommandEncoderCopyTextureToTexture( encoder, &source, &target, &extent );
    }

    void WebGPURHICommandContext::transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count )
    {
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( pTransition[index]._state != RHITextureState::ShaderResource )
                continue; // 렌더 타깃 · UAV 는 구현이 상태를 따라간다
            WebGPURHIDevice::TextureRecord* const pRecord = _pDevice != nullptr ? _pDevice->findTexture( pTransition[index]._texture ) : nullptr;
            if ( pRecord == nullptr || pRecord->_depthSampleTexture == nullptr )
                continue; // 깊이가 아닌 텍스처는 구현이 상태를 따라간다
            if ( _state._renderPass != nullptr )
            {
                // 패스 안에서는 다른 렌더 패스(사본)를 열 수 없다 — 다른 백엔드도 패스 안의 전이는 결함이다(Vulkan 레이아웃 전이는 패스 밖이어야 한다).
                SW_LOG_ERROR_ONCE_ID( "WebGPU.DepthPrepareInsidePass", "WebGPU: transitionTextureToShaderRead on a depth texture inside an open render pass - the R32 copy is not refreshed" );
                continue;
            }
            endComputePass();
            const WGPUCommandEncoder encoder = getEncoder();
            if ( encoder != nullptr )
                _pDevice->encodeDepthSampleCopy( encoder, *pRecord );
        }
    }

    void WebGPURHICommandContext::writeTimestamp( uint32 slotIndex )
    {
        if ( _pDevice == nullptr )
            return;
        // 패스 사이의 시각이 들어갈 곳은 명령 인코더뿐인데, 패스 인코더가 열린 동안은 명령 인코더를 쓸 수 없다. 닫으면 이어 그리기가 끊기므로 닫을 때까지 미룬다.
        if ( isRenderPassSuspended() )
        {
            _listDeferredTimestampSlot.push_back( slotIndex );
            return;
        }
        if ( _state._renderPass != nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "WebGPU.TimestampInsidePass", "WebGPU: writeTimestamp inside an open render pass - WebGPU writes timestamps only at pass boundaries" );
            return;
        }
        endComputePass();
        _pDevice->writeTimestampSlot( getEncoder(), slotIndex );
    }

    void WebGPURHICommandContext::transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count )
    {
        // 상태는 구현이 따라간다. 다만 계산 패스 안의 쓰기와 뒤 패스의 읽기 사이는 패스 경계가 동기화하므로, 읽기 상태로 돌리면 계산 패스를 닫는다.
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( pTransition[index]._state != RHIBufferState::UnorderedAccess )
                endComputePass();
        }
    }

    void WebGPURHICommandContext::copyBufferToReadbackNative( const RHICheckedBufferReadback& copy )
    {
        endComputePass();
        const RHIBufferHandle                readback       = copy.getReadback();
        const WGPUCommandEncoder             encoder        = getEncoder();
        const WebGPURHIDevice::BufferRecord* pSource        = _pDevice->findBuffer( copy.getSource() );
        WebGPURHIDevice::BufferRecord*       pTarget        = _pDevice->findBuffer( readback );
        const bool                           bNothingToCopy = pSource == nullptr || pTarget == nullptr;
        if ( bNothingToCopy )
            return;
        // 원본 · 도착의 종류(CopySrc · MapRead 읽기 버퍼)는 입구가 봤다(`IRHICommandContext::copyBufferToReadback`). 매핑된 채로는 복사 도착지가 될 수 없다 — 지난 읽기를 놓는다(그 결과는 이미 `readReadbackBuffer` 가 읽었다).
        if ( pTarget->_bReadbackReady != SW_FALSE )
        {
            wgpuBufferUnmap( pTarget->_buffer.get() );
            pTarget->_bReadbackReady = SW_FALSE;
        }
        // 크기는 입구가 4 의 배수로 올려 두 버퍼 안에 맞췄다(명세 copyBufferToBuffer).
        wgpuCommandEncoderCopyBufferToBuffer( encoder, pSource->_buffer.get(), 0, pTarget->_buffer.get(), 0, copy.getCopyBytes() );
        if ( pTarget->_bReadbackQueued == SW_FALSE )
        {
            pTarget->_bReadbackQueued = SW_TRUE;
            _pDevice->_listQueuedReadbackBuffer.push_back( readback );
        }
    }

    uint64 WebGPURHICommandContext::findBufferBytes( RHIBufferHandle buffer ) const
    {
        const WebGPURHIDevice::BufferRecord* const pRecord = _pDevice->findBuffer( buffer );
        return pRecord != nullptr ? pRecord->_sizeBytes : 0;
    }

    void WebGPURHICommandContext::copyBufferRegionNative( const RHICheckedBufferCopy& copy )
    {
        endComputePass();
        const WGPUCommandEncoder             encoder = getEncoder();
        const WebGPURHIDevice::BufferRecord* pSource = _pDevice->findBuffer( copy.getSource() );
        const WebGPURHIDevice::BufferRecord* pTarget = _pDevice->findBuffer( copy.getDestination() );
        if ( pSource == nullptr || pTarget == nullptr )
            return;
        // 명세의 4 바이트 정렬(오프셋 · 크기)은 RHICheckedBufferCopy 가 다섯 백엔드에 같이 걸렀다.
        wgpuCommandEncoderCopyBufferToBuffer( encoder, pSource->_buffer.get(), copy.getSourceOffset(), pTarget->_buffer.get(), copy.getDestinationOffset(), copy.getSizeBytes() );
    }

    void WebGPURHICommandContext::beginEventMarker( const utf8* pName )
    {
        // 표지는 연 곳에서 닫아야 한다(https://www.w3.org/TR/webgpu/#dom-gpudebugcommandsmixin-popdebuggroup — 빈 스택의 pop 은 인코더를 무효로 만든다).
        // 계산 패스는 디스패치가 처음 나올 때 이 컨텍스트가 연다 — 표지를 연 쪽은 그 경계를 모른다. 그래서 렌더 패스 밖의 표지는 늘 인코더에 걸고, 열린 계산 패스는 먼저 닫는다.
        // 열어 둔 패스(`suspendRenderPass`) 사이에 여는 그룹은 다음 패스의 구간이다. 패스 인코더는 닫을 때 그룹 스택이 비어야 하고
        // (https://developer.mozilla.org/en-US/docs/Web/API/GPURenderPassEncoder/end), 그 구간이 이 패스 인코더에서 끝난다는 보장이 없어 점 표지만 남긴다.
        if ( isRenderPassSuspended() )
        {
            wgpuRenderPassEncoderInsertDebugMarker( _state._renderPass.get(), WebGPURHIUtil::toStringView( pName ) );
            _listDebugGroupTarget.push_back( DebugGroupTarget::PointMarker );
            return;
        }
        if ( _state._renderPass != nullptr )
        {
            wgpuRenderPassEncoderPushDebugGroup( _state._renderPass.get(), WebGPURHIUtil::toStringView( pName ) );
            _listDebugGroupTarget.push_back( DebugGroupTarget::RenderPass );
            return;
        }
        if ( isRecordable( "beginEventMarker" ) == false )
            return;
        endComputePass();
        const WGPUCommandEncoder encoder = getEncoder();
        wgpuCommandEncoderPushDebugGroup( encoder, WebGPURHIUtil::toStringView( pName ) );
        _listDebugGroupTarget.push_back( DebugGroupTarget::CommandEncoder );
    }

    void WebGPURHICommandContext::endEventMarker()
    {
        if ( _listDebugGroupTarget.empty() )
        {
            SW_LOG_ERROR_ONCE_ID( "WebGPU.DebugGroupPopUnbalanced", "WebGPU: endEventMarker without a matching beginEventMarker - the pop is dropped" );
            return;
        }
        const DebugGroupTarget target = _listDebugGroupTarget.back();
        _listDebugGroupTarget.pop_back();
        switch ( target )
        {
            case DebugGroupTarget::PointMarker:
            {
                return;
            }
            case DebugGroupTarget::RenderPass:
            {
                // 렌더 패스를 걸쳐 열고 닫은 그룹이면(부르는 쪽의 결함) 패스 인코더가 이미 닫혔다 — 검증 오류로 드러난다.
                if ( _state._renderPass != nullptr )
                    wgpuRenderPassEncoderPopDebugGroup( _state._renderPass.get() );
                return;
            }
            case DebugGroupTarget::CommandEncoder:
            {
                break;
            }
        }
        // 명령 인코더에 연 그룹(패스 하나의 구간)을 그 패스가 열어 둔 패스 인코더가 열린 동안 닫는다 — 패스 인코더를 닫은 뒤 닫는다(`endRenderPassNative`).
        if ( _state._renderPass != nullptr )
        {
            ++_deferredDebugGroupPopCount;
            return;
        }
        endComputePass();
        const WGPUCommandEncoder encoder = getEncoder();
        if ( encoder != nullptr )
            wgpuCommandEncoderPopDebugGroup( encoder );
    }

    void WebGPURHICommandContext::writeBreadcrumb( uint32 /*markerID*/ )
    {
    }
} // namespace sw
