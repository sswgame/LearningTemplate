#include "pch.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanRHICommandContext.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Foundation/PlatformOSHeaders.h"

#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHICheckedBufferWrite.h"
#include "Engine/Graphics/RHI/RHICheckedTextureBlit.h"
#include "Engine/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIBarrier.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIDevice.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanResultCheck.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include <vulkan/vulkan.h>

namespace sw
{
    IRHIDevice& VulkanRHICommandContext::getContextDevice() const
    {
        return *_pDevice;
    }

    namespace
    {
        void setVkClearColor( VkClearValue& destination, const float4& clear )
        {
            destination.color.float32[0] = clear._x;
            destination.color.float32[1] = clear._y;
            destination.color.float32[2] = clear._z;
            destination.color.float32[3] = clear._w;
        }
    } // namespace

    VulkanRHICommandContext::VulkanRHICommandContext( VulkanRHIDevice* pDevice, bool bCommandList )
        : _pDevice{ pDevice }
        , _targetBuffer{ nullptr }
        , _pState{ nullptr }
        , _pDescriptorPoolSet{ nullptr }
        , _lastEventMarker{}
        , _breadcrumbSlotBase{ 0 }
        , _entry{ bCommandList && pDevice != nullptr ? pDevice->acquireCommandListEntry() : VulkanCommandListEntry{} }
        , _ownState{}
        , _bCommandList{ bCommandList ? SW_TRUE : SW_FALSE }
        , _bEntryDirty{ SW_FALSE }
        , _bComputeQueueList{ SW_FALSE }
    {
        if ( bCommandList == false )
        {
            _pState = pDevice != nullptr ? &pDevice->_recordingState : nullptr;
            return;
        }
        _targetBuffer       = _entry._buffer;
        _pState             = &_ownState;
        _pDescriptorPoolSet = _entry._pDescriptorPoolSet;
        if ( _pDevice != nullptr )
            _pDevice->registerCommandList( this );
    }

    VulkanRHICommandContext::~VulkanRHICommandContext()
    {
        if ( _bCommandList == SW_FALSE || _pDevice == nullptr )
            return;
        _pDevice->unregisterCommandList( this );
        _pDevice->recycleCommandListEntryDeferred( _entry );
    }

    void VulkanRHICommandContext::detachFromDevice()
    {
        // 디바이스가 종료되는 중이다. 반납하지 않고 쌍을 지금 파괴한다. 디스크립터 풀 세트는 디바이스가 통째로 비운다.
        if ( _pDevice != nullptr )
            _pDevice->destroyCommandListEntryImmediate( _entry );
        _ownState           = VulkanRecordingState{};
        _entry              = VulkanCommandListEntry{};
        _targetBuffer       = VK_NULL_HANDLE;
        _pDescriptorPoolSet = nullptr;
        _pDevice            = nullptr;
    }

    void VulkanRHICommandContext::writeTimestamp( uint32 slotIndex )
    {
        const VkQueryPool pool                  = ( _bCommandList != SW_FALSE && _pDevice != nullptr ) ? _pDevice->getTimestampPool() : VK_NULL_HANDLE;
        const bool        bCannotWriteTimestamp = pool == VK_NULL_HANDLE || slotIndex >= constant::render::kMaxGPUTimestampSlot || _entry._buffer == VK_NULL_HANDLE;
        if ( bCannotWriteTimestamp )
            return;
        // BOTTOM_OF_PIPE 는 "여기까지 GPU 가 다 끝냈다"를 뜻한다. DX12 의 EndQuery 와 같은 의미라
        // 백엔드끼리 값을 그대로 비교할 수 있다.
        vkCmdWriteTimestamp( _entry._buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, _pDevice->getTimestampBase() + slotIndex );
        if ( _bComputeQueueList != SW_FALSE )
            _pDevice->markComputeQueueTimestampWritten( slotIndex );
        else
            _pDevice->markTimestampWritten( slotIndex );
    }

    void VulkanRHICommandContext::beginCommandList()
    {
        if ( _bCommandList == SW_FALSE )
            return;
        _ownState = VulkanRecordingState{};
        beginRecording();
        if ( _pDevice == nullptr )
            return;

        // 리스트 객체는 프레임을 넘어 재사용된다(FrameRecorder::_frameCommand). 같은 버퍼를 다시 Reset
        // 하면 직전 프레임 커맨드를 GPU 가 아직 읽는 중일 수 있으므로, 두 번째 기록부터는 쌍을 통째로
        // 교체한다. 쓰던 쌍은 펜스 통과 후 반납하고(대기 없음) 새 쌍은 이미 통과한 것만 들어 있는 풀에서
        // 빌린다. DX12 의 커맨드 얼로케이터와 같은 계약이다.
        if ( _bEntryDirty != SW_FALSE )
        {
            _pDevice->recycleCommandListEntryDeferred( _entry );
            _entry              = _pDevice->acquireCommandListEntry();
            _targetBuffer       = _entry._buffer;
            _pDescriptorPoolSet = _entry._pDescriptorPoolSet;
            _bEntryDirty        = SW_FALSE;
        }

        if ( _entry._buffer == VK_NULL_HANDLE )
            return;

        // 리셋 · 시작 · 끝이 실패하면(장치 분실 · 메모리 부족) 이 리스트로 기록할 길이 없다. 이어 가면 다음 제출이 검증 오류 · 크래시라 멈춘다.
        requireVk( vkResetCommandBuffer( _entry._buffer, 0 ), "vkResetCommandBuffer (command list)" );
        // 이 쌍의 슬롯 세트들은 GPU 가 다 읽었다(재사용 풀은 펜스 통과분만 담는다). 커맨드 버퍼처럼 풀 그룹도 통째로 비운다.
        if ( _entry._pDescriptorPoolSet != nullptr )
            _pDevice->resetDescriptorPoolSet( *_entry._pDescriptorPoolSet );

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        requireVk( vkBeginCommandBuffer( _entry._buffer, &beginInfo ), "vkBeginCommandBuffer (command list)" );

        _bEntryDirty = SW_TRUE;

        // 새 버퍼라 동적 상태가 비어 있다. 파이프라인이 뷰포트와 시저를 동적으로 쓰므로 기본값을 설정한다.
        const RHIPhysicalExtent imageExtent = _pDevice->_swapChain.getImageExtent();
        VkViewport              viewport{};
        viewport.x        = 0.0f;
        viewport.y        = static_cast<float32>( imageExtent._height );
        viewport.width    = static_cast<float32>( imageExtent._width );
        viewport.height   = -static_cast<float32>( imageExtent._height );
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport( _entry._buffer, 0, 1, &viewport );

        VkRect2D scissor{};
        scissor.offset = { 0, 0 };
        scissor.extent = { imageExtent._width, imageExtent._height };
        vkCmdSetScissor( _entry._buffer, 0, 1, &scissor );
    }

    void VulkanRHICommandContext::endCommandListNative()
    {
        if ( _bCommandList == SW_FALSE || _entry._buffer == VK_NULL_HANDLE )
            return;

        endRenderPass(); // 패스는 리스트를 넘지 못한다. 공용 패스 상태와 함께 닫는다
        requireVk( vkEndCommandBuffer( _entry._buffer ), "vkEndCommandBuffer (command list)" );
    }

    VkCommandBuffer VulkanRHICommandContext::commandBuffer() const
    {
        if ( _targetBuffer != nullptr )
            return _targetBuffer;
        return _pDevice != nullptr ? _pDevice->currentCommandBuffer() : nullptr;
    }

    void VulkanRHICommandContext::blitTextureNative( const RHICheckedTextureBlit& blit )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;
        const bool                            bSourceBack      = blit.getSource() == kRHIBackBufferTexture;
        const bool                            bDestinationBack = blit.getDestination() == kRHIBackBufferTexture;
        VulkanRHIDevice::VulkanTextureRecord* pSourceRecord    = bSourceBack ? nullptr : _pDevice->resolveTexture( blit.getSource() );
        VulkanRHIDevice::VulkanTextureRecord* pDestination     = bDestinationBack ? nullptr : _pDevice->resolveTexture( blit.getDestination() );
        const VkImage                         backImage        = _pDevice->_swapChain.getCurrentImage();
        const VkImage                         sourceImage      = bSourceBack ? backImage : ( pSourceRecord != nullptr ? pSourceRecord->_image : VK_NULL_HANDLE );
        const VkImage                         destinationImage = bDestinationBack ? backImage : ( pDestination != nullptr ? pDestination->_image : VK_NULL_HANDLE );
        if ( sourceImage == VK_NULL_HANDLE || destinationImage == VK_NULL_HANDLE )
            return;

        // 스왑체인 이미지는 PRESENT_SRC 로 끝나 있다(Present 패스 · 캡처 블릿).
        if ( bSourceBack )
            _pDevice->transitionImageLayout( cmd, backImage, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );
        else
            _pDevice->transitionTextureLayout( cmd, *pSourceRecord, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );
        // 대상 백버퍼의 앞 레이아웃은 UNDEFINED 로 둔다. 복사가 전체를 덮어 내용을 버려도 되고, 아직 한 번도 present 하지 않은 이미지(실제로 UNDEFINED)에도 맞다.
        // PRESENT_SRC 로 못박으면 첫 프레임에 검증 레이어가 "PRESENT_SRC 를 기대했는데 UNDEFINED" 를 찍는다(RenderPassGPUTest.FusedPostChainMatchesStaged).
        if ( bDestinationBack )
            _pDevice->transitionImageLayout( cmd, backImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );
        else
            _pDevice->transitionTextureLayout( cmd, *pDestination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );

        // 크기가 같은 밉 0 · 면 0 이다(공용 입구가 맞췄다). 형식이 같으면 복사(vkCmdCopyImage)이고, RGBA8 ↔ BGRA8 이면 형식 변환을 하는 블릿이다 — 장치가 두 형식의
        // BLIT_SRC · BLIT_DST 를 가질 때만 공용 입구가 받는다(`_bBlitChannelSwizzle`). 크기가 같아 NEAREST 가 그대로 옮긴다.
        // https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyImage.html · https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html
        if ( blit.isChannelSwizzle() )
        {
            const VkOffset3D extent{ static_cast<int32>( blit.getWidth() ), static_cast<int32>( blit.getHeight() ), 1 };
            VkImageBlit      region{};
            region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.srcSubresource.layerCount = 1;
            region.srcOffsets[1]             = extent;
            region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.dstSubresource.layerCount = 1;
            region.dstOffsets[1]             = extent;
            vkCmdBlitImage( cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destinationImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST );
        }
        else
        {
            VkImageCopy region{};
            region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.srcSubresource.layerCount = 1;
            region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.dstSubresource.layerCount = 1;
            region.extent                    = { blit.getWidth(), blit.getHeight(), 1 };
            vkCmdCopyImage( cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destinationImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );
        }

        // 계약: 원본은 셰이더 읽기(백버퍼는 PRESENT_SRC), 대상은 렌더 타깃(백버퍼는 PRESENT_SRC)으로 남는다(`IRHIPassCommandList::blitTexture`).
        if ( bSourceBack )
            _pDevice->transitionImageLayout( cmd, backImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT );
        else
            _pDevice->transitionTextureLayout( cmd, *pSourceRecord, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );
        if ( bDestinationBack )
            _pDevice->transitionImageLayout( cmd, backImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT );
        else
            _pDevice->transitionTextureLayout( cmd, *pDestination, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT );
    }

    // 단일 전이도 묶음과 같은 길(원소 하나)을 지난다 — 상태 표 · 건너뛰기 규칙이 한 벌이다(버퍼의 `transitionBufferNative` 와 같다).
    void VulkanRHICommandContext::prepareTextureForShaderReadNative( RHITextureHandle texture )
    {
        const RHITextureTransition transition{ texture, RHITextureState::ShaderResource };
        transitionTexturesNative( &transition, 1 );
    }

    void VulkanRHICommandContext::prepareTextureForUnorderedAccessNative( RHITextureHandle texture )
    {
        const RHITextureTransition transition{ texture, RHITextureState::UnorderedAccess };
        transitionTexturesNative( &transition, 1 );
    }

    void VulkanRHICommandContext::prepareTextureForRenderTargetNative( RHITextureHandle texture )
    {
        const RHITextureTransition transition{ texture, RHITextureState::RenderTarget };
        transitionTexturesNative( &transition, 1 );
    }

    void VulkanRHICommandContext::transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;
        constexpr uint32                     kRequestChunk = 32;
        VulkanRHIDevice::VulkanLayoutRequest arrRequest[kRequestChunk]{};
        uint32                               requestCount = 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            const RHITextureTransition& transition = pTransition[index];
            // 스왑체인(`kRHIBackBufferTexture`)은 렌더패스의 initialLayout 이 담당한다.
            VulkanRHIDevice::VulkanTextureRecord* const pResolved = transition._texture != kRHIBackBufferTexture ? _pDevice->resolveTexture( transition._texture ) : nullptr;
            if ( pResolved == nullptr || pResolved->_image == VK_NULL_HANDLE )
                continue;
            const bool bDepth = pResolved->_bDepthStencil != SW_FALSE;
            // 스토리지 이미지 디스크립터(writeBindlessStorageImageSlot)가 GENERAL 을 적어 두므로 UAV 는 같은 레이아웃으로 옮긴다. 깊이는 RW 텍스처가 될 수 없다.
            if ( transition._state == RHITextureState::UnorderedAccess && bDepth )
                continue;
            VulkanRHIDevice::VulkanLayoutRequest& request = arrRequest[requestCount];
            request._pRecord                              = pResolved;
            request._aspect                               = bDepth ? _pDevice->depthAspectMask() : static_cast<uint32>( VK_IMAGE_ASPECT_COLOR_BIT );
            request._range                                = transition._range;
            const VulkanRHIBarrier::TextureStateUse& use  = VulkanRHIBarrier::kArrTextureStateUse[transition._state];
            request._targetLayout                         = static_cast<uint32>( VulkanRHIBarrier::kArrImageUse[bDepth ? use._depth : use._color]._layout );
            if ( ++requestCount == kRequestChunk )
            {
                _pDevice->transitionTextureLayouts( cmd, arrRequest, requestCount );
                requestCount = 0;
            }
        }
        if ( requestCount > 0 )
            _pDevice->transitionTextureLayouts( cmd, arrRequest, requestCount );
    }

    // 길이 유지(긴 함수 정리 기준): 첨부 전이 · 렌더링 정보 채우기 · 시작 · 뷰포트의 순서가 곧 의미라 나누지 않는다.
    RHIRenderPassBeginResult VulkanRHICommandContext::beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return RHIRenderPassBeginResult::Failed;

        const bool   bBindColor = beginInfo._bBindColor != SW_FALSE;
        const uint32 colorCount = bBindColor ? ( beginInfo._colorTargetCount > 0 ? beginInfo._colorTargetCount : 1u ) : 0u;
        const bool   bHasDepth  = beginInfo._depthTarget != nullptr;

        // 깊이 타깃이 있으면 깊이 전용 패스도 합성 경로를 쓴다.
        if ( bBindColor == 0 && bHasDepth == false )
            return RHIRenderPassBeginResult::Failed;

        RHITextureHandle colorHandles[kMaxColorAttachments]{};
        for ( uint32 attachmentIndex = 0; attachmentIndex < colorCount && attachmentIndex < kMaxColorAttachments; ++attachmentIndex )
        {
            colorHandles[attachmentIndex] = beginInfo._arrColorTarget[attachmentIndex];
        }

        // MRT · 컬러+깊이 · 깊이 전용은 합성 프레임버퍼를 쓴다. 그 밖에는 단일 RT · 스왑체인 경로를 그대로 쓴다.
        // 주의: 텍스처 하나짜리 프레임버퍼의 렌더 패스는 지우기(CLEAR)로 고정이다 — 지우지 않는 패스(Load · DontCare)는 load op 을 키로 드는
        // 합성 경로로 보낸다. 그러지 않으면 Load 로 연 패스가 앞 패스의 그림을 지운다(Present 가 그린 캡처 위의 Canvas).
        const bool bSingleTextureKeepsContent = colorCount == 1 && colorHandles[0] != kRHIBackBufferTexture && ( beginInfo._arrLoadOp[0] != RHIRenderPassLoadOp::Clear || beginInfo._arrStoreOp[0] != RHIRenderPassStoreOp::Store );
        const bool bUseComposite              = ( colorCount > 1 ) || ( colorCount == 1 && colorHandles[0] != kRHIBackBufferTexture && bHasDepth ) ||
                                   ( colorCount == 0 && bHasDepth ) || bSingleTextureKeepsContent;

        VkRenderPass  renderPass  = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkExtent2D    extent{ _pDevice->_swapChain.getImageExtent()._width, _pDevice->_swapChain.getImageExtent()._height };
        VkClearValue  clearValues[kMaxColorAttachments + 1]{};
        uint32        clearCount{ 0 };

        if ( bUseComposite )
        {
            VulkanRHIRenderPassCache::CompositeKey key{};
            key._colorCount = ( colorCount > kMaxColorAttachments ) ? kMaxColorAttachments : colorCount;
            for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
            {
                key._arrColor[colorIndex]        = colorHandles[colorIndex];
                key._arrColorLoadOp[colorIndex]  = static_cast<uint8>( beginInfo._arrLoadOp[colorIndex] );
                key._arrColorStoreOp[colorIndex] = static_cast<uint8>( beginInfo._arrStoreOp[colorIndex] );
                key._arrColorSlice[colorIndex]   = beginInfo._arrColorTargetSlice[colorIndex];
                key._arrColorMip[colorIndex]     = beginInfo._arrColorTargetMip[colorIndex];
            }
            key._depth        = beginInfo._depthTarget;
            key._depthLoadOp  = static_cast<uint8>( beginInfo._depthLoadOp );
            key._depthStoreOp = static_cast<uint8>( beginInfo._depthStoreOp );
            key._depthSlice   = beginInfo._depthTargetSlice;
            key._depthMip     = beginInfo._depthTargetMip;

            for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
            {
                VulkanRHIDevice::VulkanTextureRecord* pTexture = _pDevice->resolveTexture( key._arrColor[colorIndex] );
                if ( pTexture == nullptr )
                    return RHIRenderPassBeginResult::Failed;
                constexpr uint32 aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                // 그리는 밉만 옮긴다(면은 전체 — 예전과 같다). 다른 밉을 읽는 다운샘플 체인이 그 밉의 레이아웃을 지킨다(R-10).
                _pDevice->transitionTextureLayout( cmd, *pTexture, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, aspect, RHISubresourceRange{ key._arrColorMip[colorIndex], 1u, 0u, RHISubresourceRange::kAll } );
            }
            if ( key._depth != nullptr )
            {
                VulkanRHIDevice::VulkanTextureRecord* pTexture = _pDevice->resolveTexture( key._depth );
                if ( pTexture == nullptr )
                    return RHIRenderPassBeginResult::Failed;
                const uint32 aspect = _pDevice->depthAspectMask();
                _pDevice->transitionTextureLayout( cmd, *pTexture, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, aspect, RHISubresourceRange{ key._depthMip, 1u, 0u, RHISubresourceRange::kAll } );
            }

            VulkanRHIRenderPassCache::CompositeRecord composite{};
            if ( _pDevice->ensureCompositeFramebuffer( key, composite ) == false )
                return RHIRenderPassBeginResult::Failed;

            renderPass  = composite._renderPass;
            framebuffer = composite._framebuffer;
            extent      = { composite._width, composite._height };

            for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
            {
                setVkClearColor( clearValues[clearCount++], beginInfo._arrClearColor[colorIndex] );
            }
            if ( key._depth != nullptr )
            {
                clearValues[clearCount].depthStencil.depth   = beginInfo._clearDepth;
                clearValues[clearCount].depthStencil.stencil = beginInfo._clearStencil;
                ++clearCount;
            }
        }
        else
        {
            // 단일 RT 경로(스왑체인 또는 텍스처별 오프스크린 프레임버퍼).
            RHITextureHandle colorTarget = ( colorCount > 0 ) ? colorHandles[0] : kRHIBackBufferTexture;
            if ( colorTarget != kRHIBackBufferTexture )
            {
                VulkanRHIDevice::VulkanTextureRecord* pTexture                  = _pDevice->resolveTexture( colorTarget );
                const uint32                          mip                       = beginInfo._arrColorTargetMip[0];
                const bool                            bColorTargetNotRenderable = pTexture == nullptr || pTexture->findSliceFramebuffer( beginInfo._arrColorTargetSlice[0], mip ) == VK_NULL_HANDLE || pTexture->_renderPass == VK_NULL_HANDLE;
                if ( bColorTargetNotRenderable )
                    return RHIRenderPassBeginResult::Failed;

                constexpr uint32 aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                _pDevice->transitionTextureLayout( cmd, *pTexture, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, aspect, RHISubresourceRange{ static_cast<uint16>( mip ), 1u, 0u, RHISubresourceRange::kAll } );
                renderPass  = pTexture->_renderPass;
                framebuffer = pTexture->findSliceFramebuffer( beginInfo._arrColorTargetSlice[0], mip );
                extent      = { MathUtil::max( pTexture->_width >> mip, 1u ), MathUtil::max( pTexture->_height >> mip, 1u ) };
            }
            else
            {
                const VulkanRHISwapChain* pSwapChain = _pDevice->useSwapChain( beginInfo._pSwapChain );
                if ( pSwapChain == nullptr || pSwapChain->getRenderPass() == VK_NULL_HANDLE || pSwapChain->getCurrentFramebuffer() == VK_NULL_HANDLE )
                {
                    return RHIRenderPassBeginResult::NoBackBuffer; // 그릴 백버퍼가 없다(최소화 · 스왑체인 재생성 중) — 이 패스의 드로우는 알리지 않고 버린다
                }
                framebuffer = pSwapChain->getCurrentFramebuffer();
                extent      = { pSwapChain->getImageExtent()._width, pSwapChain->getImageExtent()._height };
                // 스왑체인 렌더패스는 loadOp 이 렌더패스 객체에 박혀 있어 begin 시점에 못 고른다.
                // 요청된 loadOp 에 맞는 변종을 고른다. Load 인데 CLEAR 변종을 쓰면 앞 패스가 백버퍼에
                // 그린 내용이 지워진다.
                renderPass = beginInfo._arrLoadOp[0] == RHIRenderPassLoadOp::Load ? pSwapChain->getLoadRenderPass() : pSwapChain->getRenderPass();
            }

            setVkClearColor( clearValues[0], beginInfo._arrClearColor[0] );
            clearCount = 1;
        }

        outTargetExtent                    = RHIPhysicalExtent{ extent.width, extent.height };
        const RHIPhysicalExtent passExtent = computePassExtent( beginInfo, outTargetExtent );

        VkRenderPassBeginInfo renderPassInfo{};
        renderPassInfo.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        renderPassInfo.renderPass        = renderPass;
        renderPassInfo.framebuffer       = framebuffer;
        renderPassInfo.renderArea.offset = { 0, 0 };
        renderPassInfo.renderArea.extent = VkExtent2D{ passExtent._width, passExtent._height };
        renderPassInfo.clearValueCount   = clearCount;
        renderPassInfo.pClearValues      = clearValues;

        vkCmdBeginRenderPass( cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE );
        return RHIRenderPassBeginResult::Begun;
    }

    void VulkanRHICommandContext::endRenderPassNative()
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd != VK_NULL_HANDLE )
            vkCmdEndRenderPass( cmd );
    }

    void VulkanRHICommandContext::beginTextureAliasNative( RHITextureHandle texture )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE || texture == nullptr )
            return;
        VulkanRHIDevice::VulkanTextureRecord* pResolved = _pDevice->resolveTexture( texture );
        if ( pResolved == nullptr || pResolved->_image == VK_NULL_HANDLE || pResolved->_heapMemory == nullptr )
            return; // 겹쳐 놓지 않은 텍스처는 같은 바이트를 쓴 앞 이미지가 없다
        const uint32 aspect = pResolved->_bDepthStencil != SW_FALSE ? _pDevice->depthAspectMask() : static_cast<uint32>( VK_IMAGE_ASPECT_COLOR_BIT );
        _pDevice->beginImageAlias( cmd, *pResolved, aspect );
    }

    void VulkanRHICommandContext::uavBarrierNative( const RHICheckedUAVBarrier& checked )
    {
        VkCommandBuffer                      cmd                  = commandBuffer();
        VulkanRHIDevice::VulkanBufferRecord* pRecord              = _pDevice->resolveAllocatedBuffer( checked.getBuffer() );
        const bool                           bInvalidBufferRecord = cmd == VK_NULL_HANDLE || pRecord == nullptr || pRecord->_buffer == VK_NULL_HANDLE;
        if ( bInvalidBufferRecord )
            return;

        // 컴퓨트 쓰기 → 컴퓨트 읽기 · 쓰기. 상태는 그대로라 레이아웃 전이가 아니라 가시성만 맞춘다.
        constexpr VulkanRHIBarrier::Transition kUAVToUAV = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kComputeUnorderedAccess, VulkanRHIBarrier::kComputeUnorderedAccess );
        const VkBufferMemoryBarrier            barrier   = VulkanRHIBarrier::makeBufferBarrier( pRecord->_buffer, kUAVToUAV );
        vkCmdPipelineBarrier( cmd, kUAVToUAV._sourceStages, kUAVToUAV._destinationStages, 0, 0, nullptr, 1, &barrier, 0, nullptr );
        SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
    }

#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
    void VulkanRHICommandContext::fullBarrierNative()
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;
        // 렌더 패스 밖의 전역 메모리 장벽 — 앞 범위는 제출 순서로 앞선 모든 명령, 뒤 범위는 뒤의 모든 명령이다
        // (https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdPipelineBarrier.html). 레이아웃은 바꾸지 않는다.
        VkMemoryBarrier barrier{};
        barrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr );
    }
#endif

    void VulkanRHICommandContext::uavBarrierTextureNative( RHITextureHandle texture )
    {
        VkCommandBuffer                             cmd       = commandBuffer();
        const VulkanRHIDevice::VulkanTextureRecord* pResolved = _pDevice->resolveTexture( texture );
        if ( cmd == VK_NULL_HANDLE || pResolved == nullptr || pResolved->_image == VK_NULL_HANDLE || pResolved->_bDepthStencil != SW_FALSE )
            return;
        // RW 텍스처는 GENERAL 그대로다(`transitionTexturesNative` 의 UAV) — 레이아웃 전이가 아니라 앞 쓰기의 가시성만 맞춘다(버퍼 판과 같은 접근 · 단계).
        constexpr VulkanRHIBarrier::Transition kUAVToUAV = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kComputeUnorderedAccess, VulkanRHIBarrier::kComputeUnorderedAccess );
        const VkImageMemoryBarrier             barrier   = VulkanRHIBarrier::makeImageBarrier( pResolved->_image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT, kUAVToUAV );
        vkCmdPipelineBarrier( cmd, kUAVToUAV._sourceStages, kUAVToUAV._destinationStages, 0, 0, nullptr, 0, nullptr, 1, &barrier );
        SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
    }

    void VulkanRHICommandContext::transitionBufferNative( RHIBufferHandle buffer, RHIBufferState newState )
    {
        const RHIBufferTransition transition{ buffer, newState };
        transitionBuffersNative( &transition, 1 );
    }

    void VulkanRHICommandContext::transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;
        // 앞 · 뒤 단계 쌍이 같은 전이끼리 vkCmdPipelineBarrier 한 번에 낸다. 단계 마스크는 그 호출의 모든 배리어에 걸리므로 쌍이 다른 전이는 따로 낸다(`VulkanRHIBarrier`).
        auto batch = VulkanRHIBarrier::makeBatch<VkBufferMemoryBarrier>( [cmd]( VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage, const VkBufferMemoryBarrier* pBarrier, uint32 barrierCount )
        {
            vkCmdPipelineBarrier( cmd, sourceStage, destinationStage, 0, 0, nullptr, barrierCount, pBarrier, 0, nullptr );
            SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
            SW_PROFILE_COUNT( "RT.Barrier.transitions", barrierCount );
        } );
        for ( uint32 index = 0; index < count; ++index )
        {
            const RHIBufferState                 newState = pTransition[index]._state;
            VulkanRHIDevice::VulkanBufferRecord* pRecord  = _pDevice->resolveAllocatedBuffer( pTransition[index]._buffer );
            if ( pRecord == nullptr || pRecord->_buffer == VK_NULL_HANDLE )
                continue;
            // 확인과 기록이 한 번이다 — 같은 레벨의 두 워커가 같은 버퍼를 같은 상태로 옮기면 한쪽만 배리어를 낸다(`RHITrackedState`, DX12 와 같다).
            RHIBufferState stateBefore{};
            if ( pRecord->_state.transitionTo( newState, stateBefore ) == false )
                continue;
            const VulkanRHIBarrier::Transition transition = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kArrBufferUse[stateBefore], VulkanRHIBarrier::kArrBufferUse[newState] );
            batch.add( pRecord->_buffer, VulkanRHIBarrier::kWholeResource, transition, VulkanRHIBarrier::makeBufferBarrier( pRecord->_buffer, transition ) );
        }
    }

    void VulkanRHICommandContext::copyBufferToReadbackNative( const RHICheckedBufferReadback& copy )
    {
        VkCommandBuffer                      cmd            = commandBuffer();
        VulkanRHIDevice::VulkanBufferRecord* pSource        = _pDevice->resolveAllocatedBuffer( copy.getSource() );
        VulkanRHIDevice::VulkanBufferRecord* pTarget        = _pDevice->resolveAllocatedBuffer( copy.getReadback() );
        const bool                           bNothingToCopy = cmd == VK_NULL_HANDLE || pSource == nullptr || pTarget == nullptr || pSource->_buffer == VK_NULL_HANDLE || pTarget->_buffer == VK_NULL_HANDLE;
        if ( bNothingToCopy )
            return;
        const uint32 sizeBytes = copy.getCopyBytes();
        VkBufferCopy region{};
        region.size = sizeBytes;
        // 텍스처 되읽기와 같은 길이다 — 복사 뒤 TRANSFER → HOST 장벽까지 한 함수가 기록한다(`readReadbackBuffer` 가 프레임 펜스 뒤에 호스트에서 읽는다).
        VulkanRHIDevice::recordReadbackCopy( cmd, pTarget->_buffer, 0, sizeBytes, [&]()
        { vkCmdCopyBuffer( cmd, pSource->_buffer, pTarget->_buffer, 1, &region ); } );
    }

    uint64 VulkanRHICommandContext::findBufferBytes( RHIBufferHandle buffer ) const
    {
        const VulkanRHIDevice::VulkanBufferRecord* const pRecord = _pDevice->resolveAllocatedBuffer( buffer );
        return pRecord != nullptr && pRecord->_buffer != VK_NULL_HANDLE ? pRecord->_sizeBytes : 0;
    }

    void VulkanRHICommandContext::copyBufferRegionNative( const RHICheckedBufferCopy& copy )
    {
        VkCommandBuffer                      cmd     = commandBuffer();
        VulkanRHIDevice::VulkanBufferRecord* pSource = _pDevice->resolveAllocatedBuffer( copy.getSource() );
        VulkanRHIDevice::VulkanBufferRecord* pTarget = _pDevice->resolveAllocatedBuffer( copy.getDestination() );
        if ( cmd == VK_NULL_HANDLE || pSource == nullptr || pTarget == nullptr || pSource->_buffer == VK_NULL_HANDLE || pTarget->_buffer == VK_NULL_HANDLE )
            return;
        // 원본 TRANSFER_READ · 도착 TRANSFER_WRITE 배리어는 부르는 쪽의 전이(CopySource · CopyDestination)가 걸었다.
        VkBufferCopy region{};
        region.srcOffset = copy.getSourceOffset();
        region.dstOffset = copy.getDestinationOffset();
        region.size      = copy.getSizeBytes();
        vkCmdCopyBuffer( cmd, pSource->_buffer, pTarget->_buffer, 1, &region );
    }

    void VulkanRHICommandContext::resolveSlot( VulkanSlotState& state, RHIShaderSlotKind kind, uint32 slot, RHIDescriptorIndex index ) const
    {
        namespace vk              = shaderslot::vk;
        const bool   bUAV         = kind == RHIShaderSlotKind::UnorderedAccess;
        const bool   bConstant    = kind == RHIShaderSlotKind::ConstantBuffer;
        const uint32 bindingIndex = slot + ( bConstant ? vk::kBShift : ( bUAV ? vk::kUShift : vk::kTShift ) );
        // 텍스처 칸(t16..)과 RW 텍스처 칸(u5..)은 에뮬 백엔드의 것이다 — 여기서는 네이티브 bindless 세트(set 1)를 셰이더가 번호로 읽는다.
        if ( ( bUAV && slot >= shaderslot::kComputeUAVSlotCount ) || ( bConstant == false && bUAV == false && slot >= shaderslot::kSRVSlotCount ) )
            return;

        VulkanSlotBinding candidate{};
        if ( index != kInvalidDescriptorIndex )
        {
            const RHIBufferSlice                       source  = bUAV ? RHIBufferSlice{ _pDevice->uavSourceBufferAt( index ), 0, 0 } : _pDevice->bindlessSourceSliceAt( index );
            const VulkanRHIDevice::VulkanBufferRecord* pRecord = _pDevice->resolveAllocatedBuffer( source._buffer );
            if ( pRecord == nullptr || pRecord->_buffer == VK_NULL_HANDLE )
            {
                _pDevice->getDrawDiagnostics().reportDescriptorNotRegistered( bConstant ? "b" : ( bUAV ? "u" : "t" ), slot, index );
            }
            else
            {
                candidate._buffer = pRecord->_buffer;
                candidate._range  = pRecord->_sizeBytes;
                // 링 상수버퍼(createBuffer(Constant))는 프레임 슬롯마다 slotSize 만큼 떨어진 자리에 쓴다. updateConstantBuffer 가 이번 프레임 슬롯에 썼으므로
                // 같은 구간을 건다. 칸 크기는 레코드가 만든 때부터 들고 있다(락 없음 — `VulkanBufferRecord::_cbSlotSize`).
                if ( bConstant && pRecord->_cbSlotSize != 0 )
                {
                    candidate._range  = pRecord->_cbSlotSize;
                    candidate._offset = static_cast<uint64>( _pDevice->getFrameSlot() % constant::render::kMaxFrameCountInFlight ) * pRecord->_cbSlotSize;
                }
                // 상수 버퍼 페이지의 구간이면 그 칸 안의 구간만 건다(감사 R-4 — 디스크립터 offset · range).
                if ( source._size != 0 )
                {
                    candidate._offset += source._offset;
                    candidate._range = source._size;
                }
            }
        }

        // 값이 그대로면 세트를 새로 할당하지 않는다. 바인더는 드로우마다 같은 버퍼를 다시 걸고, PSO 가 바뀌어도 대개 같은 버퍼다.
        // 상수 칸은 동적 UBO 라 오프셋(링 칸 · 페이지 구간)이 디스크립터 밖에 있다. 오프셋만 바뀌면 같은 세트를 새 동적 오프셋으로 다시 건다.
        VulkanSlotBinding& current         = state._arrSlot[bindingIndex];
        const uint64       slotBit         = uint64{ 1 } << bindingIndex;
        const bool         bBound          = candidate._buffer != VK_NULL_HANDLE;
        const bool         bWasBound       = ( state._slotSetMask & slotBit ) != 0;
        const bool         bSameDescriptor = bBound == bWasBound && ( bBound == false || ( current._buffer == candidate._buffer && current._range == candidate._range && ( bConstant || current._offset == candidate._offset ) ) );
        if ( bSameDescriptor )
        {
            if ( current._offset != candidate._offset )
            {
                current._offset     = candidate._offset;
                state._bOffsetDirty = SW_TRUE;
            }
            return;
        }
        current = candidate;
        if ( bBound )
            state._slotSetMask |= slotBit;
        else
            state._slotSetMask &= ~slotBit;
        state._bDirty = SW_TRUE;
    }

    void VulkanRHICommandContext::flushBindings( RHIBindPoint point )
    {
        const bool      bCompute = point == RHIBindPoint::Compute;
        VkCommandBuffer cmd      = commandBuffer();
        if ( cmd == VK_NULL_HANDLE || _pDevice->_pipelineLayout == VK_NULL_HANDLE )
            return;

        namespace vk       = shaderslot::vk;
        namespace bindless = shaderslot::bindless;

        // 텍스처 배열 세트(set 1)는 커맨드버퍼가 사는 동안 안 바뀐다. 두 바인드 포인트에 한 번씩 건다.
        // 이번 링 슬롯의 세트다(R-6 — 산 번호 다시 쓰기는 슬롯의 차례에만 그 세트에 쓴다).
        const VkDescriptorSet textureSet = _pDevice->getTextureSet( _pDevice->getFrameSlot() );
        if ( _pState->_bTextureSetBound == SW_FALSE && textureSet != VK_NULL_HANDLE )
        {
            vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, _pDevice->_pipelineLayout, bindless::kVkTextureSet, 1, &textureSet, 0, nullptr );
            vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, _pDevice->_pipelineLayout, bindless::kVkTextureSet, 1, &textureSet, 0, nullptr );
            _pState->_bTextureSetBound = SW_TRUE;
        }

        // 푸시 상수는 두 바인드 포인트가 같은 자리를 나눠 쓴다 — 다른 쪽이 마지막에 썼으면 블록 전체를 다시 낸다.
        RHIRootConstants& constants = _bindings.getRootConstants( point );
        if ( _pState->_lastPushPoint != point )
            constants.markAllDirty();
        if ( constants.isDirty() )
        {
            const uint32 first = constants._dirtyBegin;
            const uint32 count = constants._dirtyEnd - constants._dirtyBegin;
            vkCmdPushConstants( cmd, _pDevice->_pipelineLayout, _pDevice->getAllShaderStages(), first * 4u, count * 4u, constants._arrDword + first );
            constants.markFlushed();
            _pState->_lastPushPoint = point;
        }

        VulkanSlotState& state = _pState->_arrSlotState[static_cast<uint32>( point )];
        RHIShaderSlots&  slots = _bindings.getSlots( point );
        for ( const RHIShaderSlotKind kind : { RHIShaderSlotKind::ConstantBuffer, RHIShaderSlotKind::ShaderResource, RHIShaderSlotKind::UnorderedAccess } )
        {
            if ( slots.isDirty( kind ) )
            {
                slots.flush( kind, [this, &state, kind]( uint32 slot, RHIDescriptorIndex index )
                { resolveSlot( state, kind, slot, index ); } );
            }
        }
        if ( state._bDirty == SW_FALSE && state._bOffsetDirty == SW_FALSE )
            return;
        if ( state._bDirty != SW_FALSE && writeSlotSet( state, bCompute ) == false )
            return;
        if ( state._set == VK_NULL_HANDLE )
            return;

        // 동적 오프셋은 세트 안 동적 디스크립터의 binding 순서로 준다. b 띠에서 칸 수를 넘는 binding 은 descriptorCount 0 이라 세지 않는다.
        // 안 걸린 칸은 더미 UBO(VK_WHOLE_SIZE)라 0 이어야 한다(VUID-vkCmdBindDescriptorSets-pDescriptorSets-06715).
        // 오프셋은 모두 kConstantBufferAlignment(256) 배수다. 장치의 minUniformBufferOffsetAlignment 가 그것을 나누는지 장치 고르기가 본다(VUID-...-pDynamicOffsets-01971).
        // https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindDescriptorSets.html
        uint32 arrDynamicOffset[shaderslot::kConstantBufferSlotCount]{};
        for ( uint32 slot = 0; slot < shaderslot::kConstantBufferSlotCount; ++slot )
        {
            const uint32 bindingIndex = vk::kBShift + slot;
            if ( ( state._slotSetMask & ( uint64{ 1 } << bindingIndex ) ) != 0 )
                arrDynamicOffset[slot] = static_cast<uint32>( state._arrSlot[bindingIndex]._offset );
        }
        vkCmdBindDescriptorSets( cmd, bCompute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, _pDevice->_pipelineLayout, 0, 1, &state._set,
                                 shaderslot::kConstantBufferSlotCount, arrDynamicOffset );
        state._bDirty       = SW_FALSE;
        state._bOffsetDirty = SW_FALSE;
    }

    bool VulkanRHICommandContext::writeSlotSet( VulkanSlotState& state, bool bCompute )
    {
        namespace vk = shaderslot::vk;

        // 디스크립터가 바뀌었다. 이 버퍼의 풀 묶음에서 세트를 하나 받아 걸린 슬롯만 쓴다(언리얼 Vulkan RHI 의 세트 캐시와 같은 자리).
        // 리스트는 자기 쌍의 묶음, 디바이스 프레임 스트림은 링 슬롯의 묶음을 쓴다. 어느 쪽도 다른 스레드와 나누지 않으므로 락이 없다.
        // b 범위는 셰이더가 정적으로 참조하므로 안 걸린 자리도 더미 UBO 로 채운다(픽스처의 MaterialCB 등).
        VulkanDescriptorPoolSet& poolSet = ( _pDescriptorPoolSet != nullptr ) ? *_pDescriptorPoolSet : _pDevice->currentFrameDescriptorPoolSet();
        const VkDescriptorSet    set     = _pDevice->allocateSlotSet( poolSet );
        if ( set == VK_NULL_HANDLE )
            return false;

        VkDescriptorBufferInfo arrInfo[vk::kSlotBindingCount]{};
        VkWriteDescriptorSet   arrWrite[vk::kSlotBindingCount]{};
        uint32                 writeCount{ 0 };
        for ( uint32 bindingIndex = 0; bindingIndex < vk::kSlotBindingCount; ++bindingIndex )
        {
            const bool bBound   = ( state._slotSetMask & ( uint64{ 1 } << bindingIndex ) ) != 0;
            const bool bUniform = bindingIndex < vk::kTShift;
            if ( bBound == false )
            {
                // 컴퓨트 쓰기 슬롯은 비워 두지 않는다 — 다시 받은 세트에 남은 디스크립터(놓은 버퍼)에 쓴다. 레이아웃이 partially-bound 라 검증 레이어도 보지 못한다.
                const bool bComputeWrite = bCompute && bindingIndex >= vk::kUShift && bindingIndex < vk::kUShift + shaderslot::kComputeUAVSlotCount;
                const bool bDummyUniform = bUniform && bindingIndex < shaderslot::kConstantBufferSlotCount;
                if ( bDummyUniform == false && bComputeWrite == false )
                    continue;
                arrInfo[writeCount].buffer = bUniform ? _pDevice->_dummyUBO : _pDevice->_dummyStorage;
                arrInfo[writeCount].offset = 0;
                arrInfo[writeCount].range  = VK_WHOLE_SIZE;
            }
            else
            {
                // 동적 UBO 의 디스크립터 offset 은 기준점이고 동적 오프셋이 더해진다. 상수 칸은 0 을 쓰고 구간 시작은 동적 오프셋으로 준다.
                const VulkanSlotBinding& slot = state._arrSlot[bindingIndex];
                arrInfo[writeCount].buffer    = slot._buffer;
                arrInfo[writeCount].offset    = bUniform ? 0 : slot._offset;
                arrInfo[writeCount].range     = slot._range;
            }
            VkWriteDescriptorSet& write = arrWrite[writeCount];
            write.sType                 = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet                = set;
            write.dstBinding            = bindingIndex;
            write.dstArrayElement       = 0;
            write.descriptorType        = bUniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.descriptorCount       = 1;
            write.pBufferInfo           = &arrInfo[writeCount];
            ++writeCount;
        }
        if ( writeCount > 0 )
            vkUpdateDescriptorSets( _pDevice->_device, writeCount, arrWrite, 0, nullptr );
        SW_PROFILE_COUNT( "RT.Bind.descriptorUpdates", writeCount );
        SW_PROFILE_COUNT( "RT.Bind.descriptorSetFlushes", 1 );
        state._set = set;
        return true;
    }

    bool VulkanRHICommandContext::bindMeshVertexBufferForDraw( const RHIVertexLayout& layout )
    {
        // 파이프라인이 선언한 바인딩(셰이더가 읽는 슬롯)에만 버퍼를 건다 — 정점 입력이 없는 셰이더는 바인딩이 없어 아무것도 걸지 않는다.
        // 건 뒤에 부서진 버퍼(세대가 달라 풀리지 않는다)면 드로우를 버린다.
        VkCommandBuffer cmd = commandBuffer();
        return _bindings._geometry.bindVertexBuffersForDraw( _pDevice->getDrawDiagnostics(), layout, [this, cmd]( uint32 slot, const RHIBufferBinding& binding )
        {
            const VulkanRHIDevice::VulkanBufferRecord* pBuffer = _pDevice->resolveAllocatedBuffer( binding._buffer );
            if ( pBuffer == nullptr || pBuffer->_buffer == VK_NULL_HANDLE )
                return false;
            const VkDeviceSize vkOffset = static_cast<VkDeviceSize>( binding._offset ); // stride 는 파이프라인의 바인딩이 가진다(validateVertexSlotsBound 가 같은지 봤다)
            vkCmdBindVertexBuffers( cmd, slot, 1, &pBuffer->_buffer, &vkOffset );
            return true;
        } );
    }

    bool VulkanRHICommandContext::prepareDraw( bool bIndexed )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE || _pDevice->_pipelineLayout == VK_NULL_HANDLE )
            return false;
        // 백엔드 계약(네 백엔드 같음): 등록된 그래픽스 PSO 없이 그리면 오류로 멈춘다. 기본 파이프라인으로 대신 그리지 않는다 — PSO 가 0 이면
        // 부르는 쪽이 드로우를 건너뛰는 것이 렌더러의 규칙이라, 여기 닿은 것은 부르는 쪽의 결함이다(지운 핸들 · PSO 를 걸지 않은 드로우).
        const VulkanRHIDevice::VulkanPipelineStateRecord* pRecord = _pDevice->_pipelineStates.get( _bindings._graphicsPSO );
        if ( pRecord == nullptr || pRecord->_pipeline == VK_NULL_HANDLE )
            reportFatalError( "Vulkan draw without a registered graphics PSO (handle %#)", _bindings._graphicsPSO.getPacked() );
        if ( _pState->_boundNativeGraphicsPSO != _bindings._graphicsPSO )
        {
            vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pRecord->_pipeline );
            _pState->_boundNativeGraphicsPSO = _bindings._graphicsPSO;
        }
        // 세트를 굳히지 않은 드로우는 세트 없이 나가 Vulkan 에서 아무것도 그리지 않는다 — 드로우 진입점 모두가 이 함수를 거친다.
        flushBindings( RHIBindPoint::Graphics );
        if ( bindMeshVertexBufferForDraw( pRecord->_vertexLayout ) == false )
            return false;
        if ( bIndexed == false )
            return true;
        return _bindings._geometry.bindIndexBufferForDraw( _pDevice->getDrawDiagnostics(), [this, cmd]( const RHIBufferBinding& binding )
        {
            const VulkanRHIDevice::VulkanBufferRecord* pIb = _pDevice->resolveAllocatedBuffer( binding._buffer );
            if ( pIb == nullptr || pIb->_buffer == VK_NULL_HANDLE )
                return false;
            vkCmdBindIndexBuffer( cmd, pIb->_buffer, binding._offset, ( binding._stride == 2 ) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32 );
            return true;
        } );
    }

    void VulkanRHICommandContext::prepareDispatch()
    {
        // 백엔드 계약(네 백엔드 같음): 등록된 컴퓨트 PSO 없이 디스패치하면 오류로 멈춘다. 앞 디스패치의 파이프라인으로 대신 돌지 않고 조용히 건너뛰지도 않는다 — PSO 가 0 이면
        // 부르는 쪽이 디스패치를 건너뛰는 것이 렌더러의 규칙이라, 여기 닿은 것은 부르는 쪽의 결함이다(지운 핸들 · 컴퓨트 PSO 를 걸지 않은 디스패치).
        const VulkanRHIDevice::VulkanPipelineStateRecord* pRecord = _pDevice->_pipelineStates.get( _bindings._computePSO );
        if ( pRecord == nullptr || pRecord->_pipeline == VK_NULL_HANDLE )
            reportFatalError( "Vulkan dispatch without a registered compute PSO (handle %#)", _bindings._computePSO.getPacked() );
        if ( _pState->_boundNativeComputePSO != _bindings._computePSO )
        {
            vkCmdBindPipeline( commandBuffer(), VK_PIPELINE_BIND_POINT_COMPUTE, pRecord->_pipeline );
            _pState->_boundNativeComputePSO = _bindings._computePSO;
        }
        flushBindings( RHIBindPoint::Compute );
    }

    void VulkanRHICommandContext::drawNative( uint32 vertexCount, uint32 startVertex )
    {
        drawInstancedNative( vertexCount, 1, startVertex, 0 );
    }

    void VulkanRHICommandContext::drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )
    {
        if ( vertexCount == 0 || instanceCount == 0 || prepareDraw( false ) == false )
            return;
        vkCmdDraw( commandBuffer(), vertexCount, instanceCount, startVertex, startInstance );
    }

    void VulkanRHICommandContext::updateConstantBufferNative( const RHICheckedBufferWrite& write )
    {
        if ( _pDevice != nullptr )
            _pDevice->writeConstantBuffer( write );
    }

    void VulkanRHICommandContext::dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;

        prepareDispatch();
        vkCmdDispatch( cmd, threadGroupCountX, threadGroupCountY, threadGroupCountZ );
    }

    void VulkanRHICommandContext::setViewportNative( const RHIViewport& viewport )
    {
        // RHIViewport 는 DirectX 방식이다(좌상단 원점, 픽셀 공간에서 +Y 가 아래, NDC 에서 +Y 가 위).
        // VkViewport.height 를 음수로 주면 Vulkan NDC 가 DX · GL_UPPER_LEFT 와 같은 방향이 된다.
        VkViewport vkViewport{};
        vkViewport.x        = viewport._x;
        vkViewport.y        = viewport._y + viewport._height;
        vkViewport.width    = viewport._width;
        vkViewport.height   = -viewport._height;
        vkViewport.minDepth = viewport._minDepth;
        vkViewport.maxDepth = viewport._maxDepth;
        vkCmdSetViewport( commandBuffer(), 0, 1, &vkViewport );
    }

    void VulkanRHICommandContext::setScissorRectNative( const RHIScissorRect& rect )
    {
        // 가위는 프레임버퍼 좌표(왼쪽 위 원점)라 음수 높이 뷰포트와 달리 뒤집지 않는다.
        VkRect2D scissor{};
        scissor.offset.x      = static_cast<int32>( rect._x );
        scissor.offset.y      = static_cast<int32>( rect._y );
        scissor.extent.width  = rect._width;
        scissor.extent.height = rect._height;
        vkCmdSetScissor( commandBuffer(), 0, 1, &scissor );
    }

    void VulkanRHICommandContext::drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance )
    {
        if ( indexCount == 0 || instanceCount == 0 || prepareDraw( true ) == false )
            return;
        vkCmdDrawIndexed( commandBuffer(), indexCount, instanceCount, startIndex, baseVertex, startInstance );
    }

    void VulkanRHICommandContext::drawIndexedIndirectNative( const RHICheckedIndirectArgs& args )
    {
        const uint32                               argumentBufferOffset = args.getArgumentOffset();
        const uint32                               drawCount            = args.getCommandCount();
        const RHIBufferHandle                      countBuffer          = args.getCountBuffer();
        const uint32                               countBufferOffset    = args.getCountOffset();
        const VulkanRHIDevice::VulkanBufferRecord* pArgs                = _pDevice->resolveAllocatedBuffer( args.getArgumentBuffer() );
        if ( pArgs == nullptr || pArgs->_buffer == VK_NULL_HANDLE || prepareDraw( true ) == false )
            return;
        VkCommandBuffer  cmd    = commandBuffer();
        constexpr uint32 stride = sizeof( VkDrawIndexedIndirectCommand );
        static_assert( sizeof( VkDrawIndexedIndirectCommand ) == sizeof( RHIDrawIndexedIndirectCommand ), "the indexed indirect layout must match Vulkan's" );
        // drawIndirect 와 같은 순서 — 개수 버퍼 → 멀티 → 하나씩.
        if ( countBuffer != nullptr && _pDevice->_bDrawIndirectCount != 0 )
        {
            const VulkanRHIDevice::VulkanBufferRecord* pCountRecord = _pDevice->resolveAllocatedBuffer( countBuffer );
            if ( pCountRecord != nullptr && pCountRecord->_buffer != VK_NULL_HANDLE )
            {
                reinterpret_cast<PFN_vkCmdDrawIndexedIndirectCount>( _pDevice->_pCmdDrawIndexedIndirectCount )( cmd, pArgs->_buffer, argumentBufferOffset, pCountRecord->_buffer, countBufferOffset, drawCount, stride );
                return;
            }
        }
        if ( drawCount == 1 || _pDevice->_bMultiDrawIndirect != SW_FALSE )
        {
            vkCmdDrawIndexedIndirect( cmd, pArgs->_buffer, argumentBufferOffset, drawCount, stride );
            return;
        }
        for ( uint32 commandIndex = 0; commandIndex < drawCount; ++commandIndex )
        {
            vkCmdDrawIndexedIndirect( cmd, pArgs->_buffer, argumentBufferOffset + commandIndex * stride, 1, stride );
        }
    }
    void VulkanRHICommandContext::dispatchIndirectNative( const RHICheckedIndirectArgs& args )
    {
        VkCommandBuffer                            cmd     = commandBuffer();
        const VulkanRHIDevice::VulkanBufferRecord* pRecord = _pDevice->resolveAllocatedBuffer( args.getArgumentBuffer() );
        if ( cmd == VK_NULL_HANDLE || pRecord == nullptr )
            return;

        if ( pRecord->_buffer != VK_NULL_HANDLE )
        {
            prepareDispatch();
            vkCmdDispatchIndirect( cmd, pRecord->_buffer, args.getArgumentOffset() );
        }
    }

    void VulkanRHICommandContext::drawIndirectNative( const RHICheckedIndirectArgs& args )
    {
        const uint32                               argumentBufferOffset = args.getArgumentOffset();
        const uint32                               drawCount            = args.getCommandCount();
        const RHIBufferHandle                      countBuffer          = args.getCountBuffer();
        const uint32                               countBufferOffset    = args.getCountOffset();
        VkCommandBuffer                            cmd                  = commandBuffer();
        const VulkanRHIDevice::VulkanBufferRecord* pArgs                = _pDevice->resolveAllocatedBuffer( args.getArgumentBuffer() );
        if ( cmd == VK_NULL_HANDLE || pArgs == nullptr || pArgs->_buffer == VK_NULL_HANDLE )
            return;

        if ( prepareDraw( false ) == false )
            return;

        constexpr uint32 stride = sizeof( RHIDrawIndirectCommand );

        if ( countBuffer != nullptr && _pDevice->_bDrawIndirectCount != 0 )
        {
            const VulkanRHIDevice::VulkanBufferRecord* pCountRecord = _pDevice->resolveAllocatedBuffer( countBuffer );
            if ( pCountRecord != nullptr )
            {
                if ( pCountRecord->_buffer != VK_NULL_HANDLE )
                {
                    reinterpret_cast<PFN_vkCmdDrawIndirectCount>( _pDevice->_pCmdDrawIndirectCount )( cmd, pArgs->_buffer, argumentBufferOffset, pCountRecord->_buffer, countBufferOffset,
                                                                                                      drawCount, stride );
                    return;
                }
            }
        }

        // 한 번만 그리거나 멀티를 지원하면 호출 하나로 끝난다. 아니면 하나씩 나눠 부른다.
        if ( drawCount == 1 || _pDevice->_bMultiDrawIndirect != SW_FALSE )
        {
            vkCmdDrawIndirect( cmd, pArgs->_buffer, argumentBufferOffset, drawCount, stride );
            return;
        }

        for ( uint32 commandIndex = 0; commandIndex < drawCount; ++commandIndex )
        {
            vkCmdDrawIndirect( cmd, pArgs->_buffer, argumentBufferOffset + commandIndex * stride, 1, stride );
        }
    }

    void VulkanRHICommandContext::writeBreadcrumb( uint32 markerID )
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE )
            return;
        switch ( _pDevice->_breadcrumbMode )
        {
            case VulkanBreadcrumbMode::None:
            {
                return;
            }
            case VulkanBreadcrumbMode::NVCheckpoints:
            {
                // 체크포인트의 값은 포인터 크기 자리다 - 패스 id 를 그대로 싣는다(소실 뒤 vkGetQueueCheckpointDataNV 가 같은 값을 돌려준다).
                reinterpret_cast<PFN_vkCmdSetCheckpointNV>( _pDevice->_pCmdSetCheckpoint )( cmd, reinterpret_cast<const void*>( static_cast<uintptr_t>( markerID ) ) );
                return;
            }
            case VulkanBreadcrumbMode::AMDBufferMarker:
            {
                // 시작 표지는 [0] 칸에 TOP_OF_PIPE(앞 명령이 파이프라인에 들어간 뒤), 끝 표지는 [1] 칸에 BOTTOM_OF_PIPE(앞 명령이 모두 끝난 뒤) — DX12 MARKER_IN · MARKER_OUT 과 같은 뜻.
                // 렌더 패스 안팎 어디서나 기록할 수 있다(명세의 Render Pass Scope: Both).
                const bool                    bEnd  = ( markerID & GPUBreadcrumbs::kEndMarkerBit ) != 0;
                const VkPipelineStageFlagBits stage = bEnd ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>( _pDevice->_pCmdWriteBufferMarker )( cmd, stage, _pDevice->_breadcrumbBuffer,
                                                                                                     ( _breadcrumbSlotBase + ( bEnd ? 1u : 0u ) ) * sizeof( uint32 ), markerID );
                return;
            }
        }
    }

    void VulkanRHICommandContext::beginEventMarker( const utf8* pName )
    {
        // 디버그 라벨 함수가 없어도(검증 레이어 없는 실행) 패스 이름은 남긴다 — 디바이스 손실 로그가 이것을 읽는다.
        if ( pName != nullptr )
            _lastEventMarker = pName;
        VkCommandBuffer cmd               = commandBuffer();
        const bool      bCannotBeginLabel = cmd == VK_NULL_HANDLE || pName == nullptr || _pDevice->_instance == VK_NULL_HANDLE;
        if ( bCannotBeginLabel )
            return;

        PFN_vkCmdBeginDebugUtilsLabelEXT pFn = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
            vkGetInstanceProcAddr( _pDevice->_instance, "vkCmdBeginDebugUtilsLabelEXT" ) );
        if ( pFn == nullptr )
            return;

        VkDebugUtilsLabelEXT label{};
        label.sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        label.pLabelName = pName;
        pFn( cmd, &label );
    }

    void VulkanRHICommandContext::endEventMarker()
    {
        VkCommandBuffer cmd = commandBuffer();
        if ( cmd == VK_NULL_HANDLE || _pDevice->_instance == VK_NULL_HANDLE )
            return;

        PFN_vkCmdEndDebugUtilsLabelEXT pFn = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
            vkGetInstanceProcAddr( _pDevice->_instance, "vkCmdEndDebugUtilsLabelEXT" ) );
        if ( pFn != nullptr )
            pFn( cmd );
    }
} // namespace sw
