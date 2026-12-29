#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIViewport.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIComputeBindingLog.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"

namespace sw
{
    namespace
    {
        struct IRHICommandContextInternal
        {
            // 다섯 백엔드의 생성 용도가 모두 허락하는 종류만 받는다(`RHIBufferType`). 상수 · 인덱스 · 읽기 버퍼는 Vulkan TRANSFER_SRC · WebGPU CopySrc 가 없고,
            // 정점 버퍼는 내용을 담아 만든 정적 버퍼라 복사 도착으로 받지 않는다(복사로 채우는 버퍼는 `createBuffer(GPUVertex)`). 간접 인자 용도는 구조 버퍼에만 있다(VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT · WGPUBufferUsage_Indirect).
            static constexpr RHIBufferTypeSet kCopySourceTypes{ RHIBufferType::Structured, RHIBufferType::Vertex, RHIBufferType::GPUVertex };
            static constexpr RHIBufferTypeSet kCopyDestinationTypes{ RHIBufferType::Structured, RHIBufferType::GPUVertex };
            static constexpr RHIBufferTypeSet kIndirectArgumentTypes{ RHIBufferType::Structured };
            static constexpr RHIBufferTypeSet kReadbackTypes{ RHIBufferType::Readback };
            // UAV 등록(`registerBindlessBufferUAV`)이 받는 종류만 컴퓨트가 쓴다.
            static constexpr RHIBufferTypeSet kUnorderedAccessTypes{ RHIBufferType::Structured };

            /**
             * @brief 거는 컬러 타깃 중 핸들 0 이 있거나, 컬러도 깊이도 없으면 true 입니다. 컬러 수 0 에 컬러를 걸면 0 번 하나를 건다(백엔드 다섯이 같은 규칙).
             * @details 타깃이 하나도 없는 패스(`depthOnly(0)`)는 DX12 · Vulkan 이 열지 않았고 DX11 · GL · WebGPU 는 타깃 없이 열어 드로우가 아무 데도 쓰지 않았다. 여기서 같이 거절한다.
             */
            static bool hasMissingTarget( const RHIRenderPassInfo& beginInfo )
            {
                if ( beginInfo._bBindColor == SW_FALSE )
                    return beginInfo._depthTarget == nullptr;
                for ( uint32 colorIndex = 0; colorIndex < beginInfo.getBoundColorCount(); ++colorIndex )
                {
                    if ( beginInfo._arrColorTarget[colorIndex] == nullptr )
                        return true;
                }
                return false;
            }

            /**
             * @brief 타깃 @p texture 를 컬러(@p bDepth 면 깊이)로 걸 수 없는 까닭입니다. 걸 수 있으면 nullptr 입니다.
             * @param inoutSampleCount 앞서 본 타깃의 샘플 수입니다(0 이면 아직 없다). 이 타깃의 샘플 수로 바뀐다.
             * @details 서술이 없는 핸들(백버퍼 · 놓은 핸들)은 여기서 판정하지 않고 백엔드 답(NoBackBuffer · Failed)에 맡긴다.
             */
            static const utf8* findTargetProblem( const IRHIDevice& device, RHITextureHandle texture, bool bDepth, uint32& inoutSampleCount )
            {
                RHITextureInfo info{};
                if ( device.describeTexture( texture, info ) == false )
                    return nullptr;
                // 한 패스의 첨부는 샘플 수가 모두 같아야 한다(다섯 백엔드 공통). GL 은 어긋나면 FBO 가 불완전해지고 D3D11 은 타깃을 걸지 않은 채 그린다.
                const uint32 passSampleCount = inoutSampleCount;
                inoutSampleCount             = info._sampleCount;
                if ( passSampleCount != 0 && passSampleCount != info._sampleCount )
                    return "has a different sample count than the other targets";
                if ( bDepth && info._bDepthStencil == SW_FALSE )
                    return "was not created as a depth-stencil target";
                if ( bDepth == false && info._bRenderTarget == SW_FALSE )
                    return "was not created as a color render target";
                return nullptr;
            }

            /**
             * @brief 패스가 거는 타깃 중 그 자리에 쓸 수 없는 첫 타깃을 @p outTexture 에 적고 까닭을 돌려줍니다. 모두 쓸 수 있으면 nullptr 입니다.
             * @details DX11 은 RTV · DSV 를 찾지 못하면, DX12 는 오프스크린 뷰가 없으면 패스를 열지 않았고, GL 은 용도와 상관없이 합성 FBO 에 붙여 열었다. 같은 입력이 백엔드마다
             *          다르게 끝나지 않게 공용 서술(`RHITextureInfo`)로 여기서 거절한다. Vulkan 검증 레이어도 첨부 이미지 뷰에 COLOR_ATTACHMENT · DEPTH_STENCIL_ATTACHMENT 용도를 요구한다.
             *          백버퍼는 컬러 0 번에만 건다(DX11 은 그 밖의 칸을 실패로, DX12 는 그 칸부터 걸지 않고 열었다). 면 · 밉은 만들기 함수가 늘 0 으로 두어 보지 않는다.
             */
            static const utf8* findUnusableTarget( const IRHIDevice& device, const RHIRenderPassInfo& beginInfo, RHITextureHandle& outTexture )
            {
                uint32 sampleCount = 0;
                for ( uint32 colorIndex = 0; colorIndex < beginInfo.getBoundColorCount(); ++colorIndex )
                {
                    outTexture                = beginInfo._arrColorTarget[colorIndex];
                    const utf8* const pReason = ( outTexture == kRHIBackBufferTexture && colorIndex > 0 ) ? "is the back buffer, which binds only as color target 0"
                                                                                                          : findTargetProblem( device, outTexture, false, sampleCount );
                    if ( pReason != nullptr )
                        return pReason;
                }
                if ( beginInfo._depthTarget == nullptr )
                    return nullptr;
                outTexture = beginInfo._depthTarget;
                return findTargetProblem( device, beginInfo._depthTarget, true, sampleCount );
            }
        };
    } // namespace

    IRHICommandContext::IRHICommandContext()
        : _bRenderPassOpen{ SW_FALSE }
        , _bRenderPassNoBackBuffer{ SW_FALSE }
        , _bRenderPassSuspended{ SW_FALSE }
        , _bNativeBindlessKnown{ SW_FALSE }
        , _bNativeBindless{ SW_FALSE }
    {
    }

    void IRHICommandContext::endCommandList()
    {
        // 패스는 리스트를 넘지 못한다. 열린 패스 · 이어 그리려고 열어 둔 패스를 여기서 닫아 `_bRenderPassOpen` 이 다음 기록으로 새지 않게 한다.
        endRenderPass();
        endCommandListNative();
    }

    void IRHICommandContext::reportMissingPipeline( RHIBindPoint point ) const
    {
        const bool                   bCompute = point == RHIBindPoint::Compute;
        const RHIPipelineStateHandle handle   = bCompute ? _bindings._computePSO : _bindings._graphicsPSO;
        FatalFormat::reportFatalError( "%# %#: 등록된 %# PSO 가 없다(핸들 %#)", getContextDevice().getBackendName(), bCompute ? "dispatch" : "draw", bCompute ? "compute" : "graphics",
                                       handle.getPacked() );
    }

    void IRHICommandContext::resetBindings()
    {
        _bindings             = RHIRecordingBindings{};
        _computeGroupSize     = RHIThreadGroupSize{};
        _bNativeBindlessKnown = SW_FALSE;
    }

    void IRHICommandContext::markBindingsDirty()
    {
        for ( RHIShaderSlots& slots : _bindings._arrSlots )
        {
            slots.markAllDirty();
        }
        for ( RHIRecordingBindings::RootConstants& constants : _bindings._arrRootConstants )
        {
            constants.markAllDirty();
        }
    }

    void IRHICommandContext::recordComputeBindings()
    {
        if constexpr ( build::kShipping == false )
        {
            RHIComputeBindingLog& log = getContextDevice().getComputeBindingLog();
            if ( log.isEnabled() == false || _bindings._computePSO == nullptr )
                return;
            const RHIShaderSlots& slots = _bindings.getSlots( RHIBindPoint::Compute );
            for ( const RHIShaderSlotType type : { RHIShaderSlotType::ShaderResource, RHIShaderSlotType::UnorderedAccess } )
            {
                for ( uint32 slot = 0; slot < RHIShaderSlots::kShaderResourceCount; ++slot ) // 걸린 칸만 있다 — u 는 t 보다 좁다
                {
                    if ( slots.isBound( type, slot ) )
                        log.record( slots.get( type, slot ), type == RHIShaderSlotType::UnorderedAccess, _bindings._computePSO, slot );
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 바인딩 상태
    // ------------------------------------------------------------------------------
    void IRHICommandContext::bindSlot( RHIBindPoint point, RHIShaderSlotType type, uint32 firstSlot, uint32 endSlot, RHIDescriptorIndex index, uint32 slot, const utf8* pOperation )
    {
        if ( slot < firstSlot || slot >= endSlot )
        {
            getContextDevice().getDrawDiagnostics().reportShaderSlotOutOfRange( pOperation, slot, firstSlot, endSlot );
            return;
        }
        _bindings.getSlots( point ).bind( type, slot, index );
    }

    void IRHICommandContext::bindConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot )
    {
        bindSlot( RHIBindPoint::Graphics, RHIShaderSlotType::ConstantBuffer, 0, RHIShaderSlots::kConstantBufferCount, constantBufferIndex, slot, "bindConstantBuffer" );
    }

    void IRHICommandContext::bindStructuredBuffer( RHIBufferSRVIndex index, uint32 slot )
    {
        bindSlot( RHIBindPoint::Graphics, RHIShaderSlotType::ShaderResource, 0, RHIShaderSlots::kBufferResourceCount, index, slot, "bindStructuredBuffer" );
    }

    bool IRHICommandContext::isNativeBindless() const
    {
        if ( _bNativeBindlessKnown == SW_FALSE )
        {
            _bNativeBindless      = getContextDevice().supportsNativeBindlessSampling() ? SW_TRUE : SW_FALSE;
            _bNativeBindlessKnown = SW_TRUE;
        }
        return _bNativeBindless != SW_FALSE;
    }

    RHIShaderTextureRef IRHICommandContext::bindTextureAt( RHIBindPoint point, RHITextureParameter parameter, RHITextureSRVIndex srv, const utf8* pOperation )
    {
        const bool bNativeBindless = isNativeBindless();
        if ( bNativeBindless == false )
            bindSlot( point, RHIShaderSlotType::ShaderResource, RHIShaderSlots::kBufferResourceCount, RHIShaderSlots::kShaderResourceCount, srv, parameter.getEmulatedRegister(), pOperation );
        return RHIShaderTextureRef{ parameter.getShaderIndex( bNativeBindless, srv ) };
    }

    RHIShaderTextureRef IRHICommandContext::bindTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv )
    {
        return bindTextureAt( RHIBindPoint::Graphics, parameter, srv, "bindTextureParameter" );
    }

    RHIShaderTextureRef IRHICommandContext::bindComputeTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv )
    {
        return bindTextureAt( RHIBindPoint::Compute, parameter, srv, "bindComputeTextureParameter" );
    }

    RHIShaderTextureRef IRHICommandContext::bindComputeRWTexture( ComputeRWTextureSlot rwSlot, RHIUnorderedAccessIndex uav )
    {
        const uint32 slotIndex = static_cast<uint32>( rwSlot );
        if ( isNativeBindless() )
            return RHIShaderTextureRef{ static_cast<uint32>( uav ) };
        bindSlot( RHIBindPoint::Compute, RHIShaderSlotType::UnorderedAccess, shaderslot::kComputeTextureUAV0, shaderslot::kComputeTextureUAV0 + shaderslot::kComputeTextureUAVSlotCount, uav,
                  shaderslot::kComputeTextureUAV0 + slotIndex, "bindComputeRWTexture" );
        return RHIShaderTextureRef{ slotIndex };
    }

    void IRHICommandContext::bindGPUMessageRing( RHIBindPoint point )
    {
        // 링이 없으면(-gv_gpuMessages 꺼짐, 배포본은 늘) 칸을 건드리지 않는다 — 앞서 비운 칸 그대로다.
        const RHIUnorderedAccessIndex ring = getContextDevice().getGPUMessageUAV();
        if ( ring != kInvalidDescriptorIndex )
            _bindings.getSlots( point ).bind( RHIShaderSlotType::UnorderedAccess, shaderslot::kGPUMessageUAV, ring );
    }

    void IRHICommandContext::bindComputeConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot )
    {
        bindSlot( RHIBindPoint::Compute, RHIShaderSlotType::ConstantBuffer, 0, RHIShaderSlots::kConstantBufferCount, constantBufferIndex, slot, "bindComputeConstantBuffer" );
    }

    void IRHICommandContext::bindComputeStructuredBuffer( RHIBufferSRVIndex index, uint32 slot )
    {
        bindSlot( RHIBindPoint::Compute, RHIShaderSlotType::ShaderResource, 0, RHIShaderSlots::kBufferResourceCount, index, slot, "bindComputeStructuredBuffer" );
    }

    void IRHICommandContext::bindComputeUAV( RHIUnorderedAccessIndex index, uint32 slot )
    {
        bindSlot( RHIBindPoint::Compute, RHIShaderSlotType::UnorderedAccess, 0, RHIShaderSlots::kUnorderedAccessCount, index, slot, "bindComputeUAV" );
    }

    void IRHICommandContext::writeRootConstants( RHIBindPoint point, uint32 count, const void* pData, uint32 firstDword, const utf8* pOperation )
    {
        RHIRecordingBindings::RootConstants& constants = _bindings.getRootConstants( point );
        const RHIRootConstantWrite           result    = constants.write( count, pData, firstDword );
        if ( result == RHIRootConstantWrite::Overflow )
            getContextDevice().getDrawDiagnostics().reportRootConstantsOverflow( pOperation, firstDword, count, shaderslot::kRootConstantDwords );
        if constexpr ( build::kShipping == false )
        {
            if ( result == RHIRootConstantWrite::Written )
                constants._pendingMask |= RHIRecordingBindings::RootConstants::makeDwordMask( count, firstDword );
        }
    }

    void IRHICommandContext::beginRootConstantPipeline( RHIBindPoint point, RHIPipelineStateHandle pso )
    {
        if constexpr ( build::kShipping == false )
        {
            const uint32 bytes = pso != nullptr ? getContextDevice().getPipelineShaderInfo( pso )._rootConstantBytes : 0u;
            _bindings.getRootConstants( point ).beginPipeline( MathUtil::divideAndRoundUp<uint32>( bytes, 4u ) );
        }
    }

    void IRHICommandContext::validateRootConstants( RHIBindPoint point, const utf8* pOperation )
    {
        if constexpr ( build::kShipping == false )
        {
            RHIRecordingBindings::RootConstants& constants = _bindings.getRootConstants( point );
            const uint32                         mismatch  = constants.consumeForDraw();
            if ( mismatch != 0 )
                getContextDevice().getDrawDiagnostics().reportRootConstantsMismatch( pOperation, constants._requiredDwords, constants._pipelineMask, mismatch );
        }
    }

    void IRHICommandContext::setComputeRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues )
    {
        writeRootConstants( RHIBindPoint::Compute, num32BitValues, pData, destinationOffsetIn32BitValues, "setComputeRootConstants" );
    }

    void IRHICommandContext::setGraphicsRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues )
    {
        writeRootConstants( RHIBindPoint::Graphics, num32BitValues, pData, destinationOffsetIn32BitValues, "setGraphicsRootConstants" );
    }

    void IRHICommandContext::setPipelineState( RHIPipelineStateHandle pso )
    {
        // 등록되지 않은 핸들도 적는다 — 앞 PSO 를 남겨 두면 다음 드로우가 그것으로 대신 그려진다. 그 드로우는 백엔드가 멈춘다.
        const bool bNewPipeline = ( pso == _bindings._graphicsPSO ) == false;
        if ( bNewPipeline )
            beginRootConstantPipeline( RHIBindPoint::Graphics, pso );
        _bindings.setGraphicsPipeline( pso );
        if ( bNewPipeline )
            bindGPUMessageRing( RHIBindPoint::Graphics );
    }

    void IRHICommandContext::setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset )
    {
        _bindings._geometry.setVertexBuffer( slot, buffer, stride, offset );
    }

    void IRHICommandContext::setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride, uint32 offset )
    {
        _bindings._geometry.setIndexBuffer( buffer, indexStride, offset );
    }

    void IRHICommandContext::setViewport( const RHIViewport& viewport )
    {
        if ( _bRenderPassOpen == false )
            return; // 패스를 열면 패스 전체로 돌아간다 — 패스 밖에서 건 값은 쓰이지 않는다
        setViewportNative( viewport );
        // 가위 = 뷰포트(왼쪽 위가 타깃 밖이면 그만큼 줄인다).
        const uint32 left   = static_cast<uint32>( MathUtil::max( viewport._x, 0.0f ) );
        const uint32 top    = static_cast<uint32>( MathUtil::max( viewport._y, 0.0f ) );
        const uint32 right  = static_cast<uint32>( MathUtil::max( viewport._x + viewport._width, 0.0f ) );
        const uint32 bottom = static_cast<uint32>( MathUtil::max( viewport._y + viewport._height, 0.0f ) );
        applyScissorRect( RHIScissorRect{ left, top, MathUtil::max( right, left ) - left, MathUtil::max( bottom, top ) - top } );
    }

    void IRHICommandContext::setScissorRect( const RHIScissorRect& rect )
    {
        if ( _bRenderPassOpen )
            applyScissorRect( rect );
    }

    void IRHICommandContext::applyScissorRect( const RHIScissorRect& rect )
    {
        // 타깃 밖의 가위는 API 마다 다르다(WebGPU 는 검증 오류) — 여기서 패스 안으로 자른다.
        const uint32 x = MathUtil::min( rect._x, _passExtent._width );
        const uint32 y = MathUtil::min( rect._y, _passExtent._height );
        setScissorRectNative( RHIScissorRect{ x, y, MathUtil::min( rect._width, _passExtent._width - x ), MathUtil::min( rect._height, _passExtent._height - y ) } );
    }

    RHIPhysicalExtent IRHICommandContext::computePassExtent( const RHIRenderPassInfo& beginInfo, const RHIPhysicalExtent& targetExtent )
    {
        return RHIPhysicalExtent{ beginInfo._width > 0 ? MathUtil::min( beginInfo._width, targetExtent._width ) : targetExtent._width,
                                  beginInfo._height > 0 ? MathUtil::min( beginInfo._height, targetExtent._height ) : targetExtent._height };
    }

    bool IRHICommandContext::canResumeRenderPass( const RHIRenderPassInfo& open, const RHIRenderPassInfo& next )
    {
        // 이어 그리면 앞 내용이 남는다 — Load · DontCare 는 그 뜻을 지키고 Clear 는 지키지 못한다.
        const auto keepsContent = []( RHIRenderPassLoadOp loadOp )
        { return loadOp != RHIRenderPassLoadOp::Clear; };
        // 열 때 정한 저장 동작이 끝에 한 번 난다. 뒤 패스가 버려도 되는 첨부(DontCare)는 앞이 저장해도 뜻이 맞고, 반대(앞이 버림 · 뒤가 저장)는 맞지 않는다.
        const auto isStoreCompatible = []( RHIRenderPassStoreOp openOp, RHIRenderPassStoreOp nextOp )
        { return openOp == nextOp || nextOp == RHIRenderPassStoreOp::DontCare; };
        const bool bSameFrame = open._pSwapChain == next._pSwapChain && open._bBindColor == next._bBindColor && open._colorTargetCount == next._colorTargetCount &&
                                open._width == next._width && open._height == next._height;
        const bool bSameDepth = open._depthTarget == next._depthTarget && open._depthTargetSlice == next._depthTargetSlice && open._depthTargetMip == next._depthTargetMip &&
                                isStoreCompatible( open._depthStoreOp, next._depthStoreOp ) && ( next._depthTarget == nullptr || keepsContent( next._depthLoadOp ) );
        if ( bSameFrame == false || bSameDepth == false )
            return false;
        for ( uint32 colorIndex = 0; colorIndex < next.getBoundColorCount(); ++colorIndex )
        {
            const bool bSameColor = open._arrColorTarget[colorIndex] == next._arrColorTarget[colorIndex] && open._arrColorTargetSlice[colorIndex] == next._arrColorTargetSlice[colorIndex] &&
                                    open._arrColorTargetMip[colorIndex] == next._arrColorTargetMip[colorIndex] && isStoreCompatible( open._arrStoreOp[colorIndex], next._arrStoreOp[colorIndex] );
            if ( bSameColor == false || keepsContent( next._arrLoadOp[colorIndex] ) == false )
                return false;
        }
        return true;
    }

    void IRHICommandContext::recordPassTargetUse( const RHIRenderPassInfo& beginInfo )
    {
        for ( uint32 colorIndex = 0; colorIndex < beginInfo.getBoundColorCount(); ++colorIndex )
        {
            recordTextureUse( beginInfo._arrColorTarget[colorIndex] );
        }
        recordTextureUse( beginInfo._depthTarget );
    }

    void IRHICommandContext::resetPassViewport()
    {
        // 앞 패스의 뷰포트 · 가위가 새지 않게 패스 전체로 연다.
        setViewport( RHIViewport{ static_cast<float32>( _passExtent._width ), static_cast<float32>( _passExtent._height ) } );
    }

    RHISurfaceRotation IRHICommandContext::getOpenPassSurfaceRotation() const
    {
        if ( _bRenderPassOpen == false )
            return RHISurfaceRotation{};
        // 보조 창 스왑체인(`_pSwapChain`)은 데스크톱 창이라 미리 돌리지 않는다.
        const bool         bScreen = _openPassInfo._bBindColor != SW_FALSE && _openPassInfo._pSwapChain == nullptr;
        RHISurfaceRotation rotation{
            bScreen ? getContextDevice().getTargetTransform( _openPassInfo._arrColorTarget[0] ) : RHISurfaceTransform::Identity,
            RHILogicalExtent{ _passExtent._width, _passExtent._height }
        };
        if ( rotation.isAxisSwapped() )
            rotation._logicalExtent = RHILogicalExtent{ _passExtent._height, _passExtent._width }; // 패스 크기는 실제 이미지 크기다
        return rotation;
    }

    void IRHICommandContext::beginRenderPass( const RHIRenderPassBeginInfo& passInfo )
    {
        const RHIRenderPassInfo& beginInfo = passInfo.getInfo();
        if ( _bRenderPassSuspended != SW_FALSE && canResumeRenderPass( _openPassInfo, beginInfo ) )
        {
            _bRenderPassSuspended = SW_FALSE;
            _bRenderPassOpen      = SW_TRUE;
            recordPassTargetUse( beginInfo );
            _bindings.resetGraphics(); // 새로 연 패스와 같은 상태로 시작한다
            resetPassViewport();
            SW_PROFILE_COUNT( "RT.RHI.renderPassesResumed", 1 ); // 네이티브 끝 · 시작 없이 이은 패스 수 — 렌더 패스 병합의 지표
            return;
        }
        if ( isRecordable( "beginRenderPass" ) == false )
        {
            _bRenderPassOpen         = SW_FALSE;
            _bRenderPassNoBackBuffer = SW_FALSE;
            return;
        }
        endRenderPassBefore( "beginRenderPass", RHIOutOfPassCommand::NewRenderPass ); // 패스는 겹치지 않는다 — 닫지 않고 새로 열면 알린다(이을 수 없는 열어 둔 패스는 알리지 않고 닫는다)
        // 컬러 타깃 0 · 타깃 없는 패스는 무효다(백버퍼는 `kRHIBackBufferTexture`). 열지 않고 알린다. 이 패스의 드로우는 `isDrawAllowed` 가 알리고 버린다.
        if ( IRHICommandContextInternal::hasMissingTarget( beginInfo ) )
        {
            getContextDevice().getDrawDiagnostics().reportNullTexture( "beginRenderPass" );
            _bRenderPassOpen         = SW_FALSE;
            _bRenderPassNoBackBuffer = SW_FALSE;
            return;
        }
        RHITextureHandle  unusableTarget{ 0 };
        const utf8* const pUnusableReason = IRHICommandContextInternal::findUnusableTarget( getContextDevice(), beginInfo, unusableTarget );
        if ( pUnusableReason != nullptr )
        {
            getContextDevice().getDrawDiagnostics().reportUnusableRenderTarget( unusableTarget, pUnusableReason );
            _bRenderPassOpen         = SW_FALSE;
            _bRenderPassNoBackBuffer = SW_FALSE;
            return;
        }
        recordPassTargetUse( beginInfo );
        _bindings.resetGraphics();
        RHIPhysicalExtent              targetExtent{};
        const RHIRenderPassBeginResult result = beginRenderPassNative( beginInfo, targetExtent );
        _bRenderPassOpen                      = result == RHIRenderPassBeginResult::Begun;
        _bRenderPassNoBackBuffer              = result == RHIRenderPassBeginResult::NoBackBuffer;
        if ( _bRenderPassOpen == false )
            return;
        SW_PROFILE_COUNT( "RT.RHI.renderPasses", 1 ); // 네이티브로 연 패스 수
        _openPassInfo = beginInfo;
        _passExtent   = computePassExtent( beginInfo, targetExtent );
        resetPassViewport();
    }

    void IRHICommandContext::updateConstantBuffer( RHIBufferHandle buffer, const void* pData, uint32 size )
    {
        IRHIDevice& device = getContextDevice();
        device.getContractValidator().recordConstantBufferWrite( buffer, 0, device.getDrawDiagnostics() );
        // 쓰기 칸(프레임 칸 하나)을 넘는 쓰기를 다섯 백엔드가 같이 거절한다. 백엔드마다 보면 DX12 · Vulkan 은 잘리고 DX11 은 매핑 뒤 메모리를 덮었다.
        if ( device.validateBufferType( buffer, { RHIBufferType::Constant }, "updateConstantBuffer" ) == false )
            return;
        const RHICheckedBufferWrite write = RHICheckedBufferWrite::check( buffer, device.findBufferAccessBytes( buffer ), 0, pData, size, "updateConstantBuffer" );
        if ( write.isEmpty() == false )
            updateConstantBufferNative( write );
    }

    void IRHICommandContext::updateConstantBufferNative( const RHICheckedBufferWrite& write )
    {
        getContextDevice().writeConstantBufferSliceNative( write );
    }

    void IRHICommandContext::updateConstantBufferSlice( const RHIBufferSlice& slice, const void* pData, uint32 size )
    {
        IRHIDevice& device = getContextDevice();
        device.getContractValidator().recordConstantBufferWrite( slice._buffer, slice._offset, device.getDrawDiagnostics() );
        device.writeConstantBufferSlice( RHIResourceCreateKey{}, slice, pData, size );
    }

    void IRHICommandContext::endRenderPass()
    {
        closeSuspendedRenderPass(); // 이 패스가 잇지 않은 앞 패스(그리지 않고 끝난 패스 · 프레임 끝)
        if ( _bRenderPassOpen == false )
            return;
        endRenderPassNative();
        _bRenderPassOpen = SW_FALSE;
    }

    void IRHICommandContext::suspendRenderPass()
    {
        if ( _bRenderPassOpen == false )
            return;
        _bRenderPassOpen      = SW_FALSE;
        _bRenderPassSuspended = SW_TRUE;
    }

    void IRHICommandContext::closeSuspendedRenderPass()
    {
        if ( _bRenderPassSuspended == SW_FALSE )
            return;
        _bRenderPassSuspended = SW_FALSE;
        endRenderPassNative();
    }

    void IRHICommandContext::countBrokenResume( RHIOutOfPassCommand command )
    {
        // renderPassesResumed 의 짝이다. 카운터 이름은 호출 자리마다 한 번 등록되므로 까닭마다 줄을 나눈다.
        switch ( command )
        {
            case RHIOutOfPassCommand::Transition:
                SW_PROFILE_COUNT( "RT.RHI.renderPassResumesBrokenByTransition", 1 );
                break;
            case RHIOutOfPassCommand::Copy:
                SW_PROFILE_COUNT( "RT.RHI.renderPassResumesBrokenByCopy", 1 );
                break;
            case RHIOutOfPassCommand::Blit:
                SW_PROFILE_COUNT( "RT.RHI.renderPassResumesBrokenByBlit", 1 );
                break;
            case RHIOutOfPassCommand::Dispatch:
                SW_PROFILE_COUNT( "RT.RHI.renderPassResumesBrokenByDispatch", 1 );
                break;
            case RHIOutOfPassCommand::NewRenderPass: // 이을 수 없는 다음 패스는 잇기를 끊은 것이 아니다
                break;
        }
    }

    void IRHICommandContext::endRenderPassForCopy()
    {
        if ( _bRenderPassSuspended != SW_FALSE )
            countBrokenResume( RHIOutOfPassCommand::Copy );
        endRenderPass();
    }

    void IRHICommandContext::endRenderPassBefore( const utf8* pOperation, RHIOutOfPassCommand command )
    {
        // 논리 패스는 이미 닫혔으니 빠지는 드로우가 없어 알리지 않는다.
        if ( _bRenderPassSuspended != SW_FALSE && canRecordInsideSuspendedRenderPass( command ) == false )
        {
            countBrokenResume( command );
            closeSuspendedRenderPass();
        }
        if ( _bRenderPassOpen == false )
            return;
        // 패스 밖의 일이 열린 패스를 닫으면 그 패스의 남은 드로우가 모두 빠진다(G버퍼가 패스를 연 뒤 입력을 걸어 장면이 사라졌다 — 132dd00f8e). 언리얼 RHI 검증처럼 그 자리에서 알리고 닫기는 그대로 한다.
        getContextDevice().getDrawDiagnostics().reportRenderPassInterrupted( pOperation );
        endRenderPass();
    }

    bool IRHICommandContext::isRecordable( const utf8* pOperation ) const
    {
        if ( hasNativeStream() )
            return true;
        // 디바이스를 떼어 낸 문맥도 여기 온다 — 디바이스(백엔드 이름 · 드로우 진단)를 묻지 않고 알린다.
        SW_LOG_ERROR_ONCE_ID( "RHI.RecordWithoutNativeStream", "%#: dropped - this command context has no native stream (command list not acquired, device detached or not initialized)", pOperation );
        return false;
    }

    bool IRHICommandContext::isDrawAllowed( const utf8* pOperation ) const
    {
        if ( _bRenderPassOpen )
            return true; // 패스는 isRecordable 을 지나야 열린다
        if ( isRecordable( pOperation ) && _bRenderPassNoBackBuffer == false )
            getContextDevice().getDrawDiagnostics().reportDrawWithoutRenderPass();
        return false;
    }

    bool IRHICommandContext::isGeometryRangeInside( uint32 count, uint32 start, bool bIndexed, const utf8* pOperation ) const
    {
        if ( count == 0 )
            return true;
        const auto isInside = [this, pOperation]( const RHIBufferBinding& binding, uint64 firstElement, uint64 elementCount )
        {
            if ( binding._buffer == nullptr || binding._stride == 0 )
                return true;
            const uint64 endBytes = binding._offset + ( firstElement + elementCount ) * binding._stride;
            // 가상 `findBufferBytes`(핸들 표 조회)는 걸 때마다 처음 한 번만 부른다 — 같은 버퍼를 건 채 그리는 뒤 드로우는 칸의 값을 쓴다.
            if ( binding._bufferBytes == 0 )
                binding._bufferBytes = findBufferBytes( binding._buffer );
            const uint64 bufferBytes = binding._bufferBytes;
            // 0 은 부서진 핸들이다. 그 알림은 백엔드가 버퍼를 걸 때 낸다(`reportDestroyedIndexBuffer` · `reportDestroyedVertexBuffer`).
            if ( bufferBytes == 0 || endBytes <= bufferBytes )
                return true;
            SW_LOG_ERROR_ONCE_ID( "RHI.DrawRangeOutsideBuffer", "%#: elements [%#, %#) at offset %# x %# bytes end at byte %# - buffer %# has %# bytes; the draw is dropped", pOperation, firstElement,
                                  firstElement + elementCount, binding._offset, binding._stride, endBytes, binding._buffer.getPacked(), bufferBytes );
            return false;
        };
        if ( bIndexed )
            return isInside( _bindings._geometry._index, start, count );
        // 정점 슬롯은 시작 정점 하나만 본다. 끝까지 읽는지는 셰이더가 읽는 속성에 달려 있다.
        for ( uint32 slot = 0; slot < constant::render::kVertexBufferSlotCount; ++slot )
        {
            if ( slot != constant::render::kInstanceSlotStreamSlot && isInside( _bindings._geometry._arrVertexSlot[slot], start, 1 ) == false )
                return false;
        }
        return true;
    }

    void IRHICommandContext::draw( uint32 vertexCount, uint32 startVertex )
    {
        drawInstanced( vertexCount, 1, startVertex, 0 );
    }

    void IRHICommandContext::drawInstanced( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )
    {
        if ( isDrawAllowed( "drawInstanced" ) == false || isGeometryRangeInside( vertexCount, startVertex, false, "drawInstanced" ) == false )
            return;
        validateRootConstants( RHIBindPoint::Graphics, "drawInstanced" );
        const bool bNothingToDraw = vertexCount == 0 || instanceCount == 0;
        if ( bNothingToDraw == false )
            drawInstancedNative( vertexCount, instanceCount, startVertex, startInstance );
    }

    void IRHICommandContext::drawIndexedInstanced( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance )
    {
        if ( isDrawAllowed( "drawIndexedInstanced" ) == false || isGeometryRangeInside( indexCount, startIndex, true, "drawIndexedInstanced" ) == false )
            return;
        validateRootConstants( RHIBindPoint::Graphics, "drawIndexedInstanced" );
        const bool bNothingToDraw = indexCount == 0 || instanceCount == 0;
        if ( bNothingToDraw == false )
            drawIndexedInstancedNative( indexCount, instanceCount, startIndex, baseVertex, startInstance );
    }

    void IRHICommandContext::drawIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset )
    {
        recordIndirectDraw( false, argumentBuffer, argumentBufferOffset, drawCount, countBuffer, countBufferOffset, "drawIndirect" );
    }

    void IRHICommandContext::drawIndexedIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset )
    {
        recordIndirectDraw( true, argumentBuffer, argumentBufferOffset, drawCount, countBuffer, countBufferOffset, "drawIndexedIndirect" );
    }

    void IRHICommandContext::recordIndirectDraw( bool bIndexed, RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset,
                                                 const utf8* pOperation )
    {
        using Internal = IRHICommandContextInternal;
        if ( isDrawAllowed( pOperation ) == false || validateBufferType( argumentBuffer, Internal::kIndirectArgumentTypes, pOperation ) == false )
            return;
        if ( countBuffer != nullptr && validateBufferType( countBuffer, Internal::kIndirectArgumentTypes, pOperation ) == false )
            return;
        // 간접 인자의 firstIndex 는 GPU 가 쓰므로 GL 은 인덱스 버퍼 바인딩 오프셋을 더할 자리가 없다(D3D12 · Vulkan 은 바인딩에 싣는다). 다섯 백엔드가 같게 그리도록 오프셋 0 만 받는다.
        // 부르는 곳은 FrameRecorder::drawGroupArgs 하나이고 오프셋 0 으로 건다(2026-11-27 전수 확인).
        if ( bIndexed && _bindings._geometry._index._offset != 0 )
        {
            SW_LOG_ERROR_ID( "RHI.IndirectIndexOffset", "drawIndexedIndirect: the index buffer is bound at offset %# - indirect draws take offset 0 (put the start in the arguments' firstIndex)",
                             _bindings._geometry._index._offset );
            return;
        }
        const uint32                 commandBytes = bIndexed ? static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) ) : static_cast<uint32>( sizeof( RHIDrawIndirectCommand ) );
        const RHICheckedIndirectArgs args         = validateIndirectArgs( argumentBuffer, argumentBufferOffset, drawCount, commandBytes, countBuffer, countBufferOffset, pOperation );
        if ( args.isEmpty() )
            return;
        validateRootConstants( RHIBindPoint::Graphics, pOperation );
        recordIndirectArgsUse( args );
        drawIndirectNative( args, bIndexed );
    }

    void IRHICommandContext::setComputePipelineState( RHIPipelineStateHandle pso )
    {
        endRenderPassBefore( "setComputePipelineState", RHIOutOfPassCommand::Dispatch );
        if ( pso == _bindings._computePSO )
            return;
        _bindings.setComputePipeline( pso );
        bindGPUMessageRing( RHIBindPoint::Compute );
        // 장치가 만들지 않은 PSO(가짜 장치)에는 그룹 크기가 없다. `dispatchThreads` 가 PSO 없음과 같이 멈춘다.
        _computeGroupSize = pso != nullptr ? getContextDevice().getPipelineShaderInfo( pso )._groupSize : RHIThreadGroupSize{};
        beginRootConstantPipeline( RHIBindPoint::Compute, pso );
    }

    void IRHICommandContext::dispatchThreads( uint32 threadCountX, uint32 threadCountY, uint32 threadCountZ )
    {
        const bool bEmptyDispatch = threadCountX == 0 || threadCountY == 0 || threadCountZ == 0;
        if ( bEmptyDispatch )
            return;
        const bool bNoPipeline = _computeGroupSize.isValid() == false;
        if ( bNoPipeline )
        {
            // 조용히 버리면 컬링 되돌리기 같은 디스패치가 빠진 채 그림만 달라진다 — 배포에서도 알린다.
            SW_LOG_ERROR_ID( "RHI.DispatchWithoutGroupSize", "dispatchThreads skipped: the bound compute PSO (handle %#) has no thread group size - it was not made through createComputePipelineState",
                             _bindings._computePSO.getPacked() );
            return;
        }
        dispatchCompute( MathUtil::divideAndRoundUp<uint32>( threadCountX, _computeGroupSize._x ), MathUtil::divideAndRoundUp<uint32>( threadCountY, _computeGroupSize._y ),
                         MathUtil::divideAndRoundUp<uint32>( threadCountZ, _computeGroupSize._z ) );
    }

    void IRHICommandContext::dispatchCompute( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ )
    {
        if ( isRecordable( "dispatchCompute" ) == false )
            return;
        endRenderPassBefore( "dispatchCompute", RHIOutOfPassCommand::Dispatch );
        recordComputeBindings();
        validateRootConstants( RHIBindPoint::Compute, "dispatchCompute" );
        SW_PROFILE_COUNT( "RT.RHI.dispatches", 1 ); // 간접 디스패치도 같은 카운터다 — GPU 주도 단계(다중 뷰 컬링)의 전후 지표
        dispatchComputeNative( threadGroupCountX, threadGroupCountY, threadGroupCountZ );
    }

    void IRHICommandContext::dispatchIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset )
    {
        // 거절할 호출이 열린 패스를 닫지 않게 검사를 먼저 한다.
        if ( isRecordable( "dispatchIndirect" ) == false || validateBufferType( argumentBuffer, IRHICommandContextInternal::kIndirectArgumentTypes, "dispatchIndirect" ) == false )
            return;
        const RHICheckedIndirectArgs args = validateIndirectArgs( argumentBuffer, argumentBufferOffset, 1, static_cast<uint32>( sizeof( RHIDispatchIndirectCommand ) ), nullptr, 0, "dispatchIndirect" );
        if ( args.isEmpty() )
            return;
        endRenderPassBefore( "dispatchIndirect", RHIOutOfPassCommand::Dispatch );
        recordComputeBindings();
        validateRootConstants( RHIBindPoint::Compute, "dispatchIndirect" );
        SW_PROFILE_COUNT( "RT.RHI.dispatches", 1 );
        recordIndirectArgsUse( args );
        dispatchIndirectNative( args );
    }

    void IRHICommandContext::recordIndirectArgsUse( const RHICheckedIndirectArgs& args )
    {
        // GPU 가 이 프레임에 읽는 버퍼다. 적지 않으면 다른 스레드의 갱신이 쓰이는 중인 인자 버퍼를 덮어도 `RHIContractValidator::recordBufferUpload` 가 못 본다.
        recordBufferUse( args.getArgumentBuffer() );
        recordBufferUse( args.getCountBuffer() ); // 개수 버퍼가 없으면 0 이고 recordUse 가 거른다
    }

    bool IRHICommandContext::validateBufferType( RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pOperation ) const
    {
        return getContextDevice().validateBufferType( buffer, allowed, pOperation );
    }

    RHICheckedIndirectArgs IRHICommandContext::validateIndirectArgs( RHIBufferHandle argumentBuffer, uint32 argumentOffset, uint32 commandCount, uint32 commandBytes, RHIBufferHandle countBuffer,
                                                                     uint32 countOffset, const utf8* pOperation ) const
    {
        const uint64 countBytes = countBuffer != nullptr ? findBufferBytes( countBuffer ) : 0u;
        return RHICheckedIndirectArgs::check( argumentBuffer, findBufferBytes( argumentBuffer ), argumentOffset, commandCount, commandBytes, countBuffer, countBytes, countOffset, pOperation );
    }

    bool IRHICommandContext::isTextureHandleValid( RHITextureHandle texture, const utf8* pOperation ) const
    {
        if ( texture != nullptr )
            return true;
        getContextDevice().getDrawDiagnostics().reportNullTexture( pOperation );
        return false;
    }

    void IRHICommandContext::prepareTexture( RHITextureHandle texture, RHITextureState state, const utf8* pOperation )
    {
        if ( isRecordable( pOperation ) == false || isTextureHandleValid( texture, pOperation ) == false )
            return;
        endRenderPassBefore( pOperation, RHIOutOfPassCommand::Transition );
        recordTextureUse( texture );
        const RHITextureTransition transition{ texture, state };
        transitionTexturesNative( &transition, 1 );
    }

    void IRHICommandContext::transitionTextureToShaderRead( RHITextureHandle texture )
    {
        prepareTexture( texture, RHITextureState::ShaderResource, "transitionTextureToShaderRead" );
    }

    void IRHICommandContext::transitionTextureToRenderTarget( RHITextureHandle texture )
    {
        prepareTexture( texture, RHITextureState::RenderTarget, "transitionTextureToRenderTarget" );
    }

    void IRHICommandContext::transitionTextureToUnorderedAccess( RHITextureHandle texture )
    {
        prepareTexture( texture, RHITextureState::UnorderedAccess, "transitionTextureToUnorderedAccess" );
    }

    void IRHICommandContext::transitionTextures( const RHITextureTransition* pTransition, uint32 count )
    {
        const bool bNoTransition = pTransition == nullptr || count == 0;
        if ( bNoTransition || isRecordable( "transitionTextures" ) == false )
            return;
        endRenderPassBefore( "transitionTextures", RHIOutOfPassCommand::Transition );
        for ( uint32 index = 0; index < count; ++index )
        {
            recordTextureUse( pTransition[index]._texture );
        }
        // 핸들 0 원소는 알리고 그 원소만 뺀다 — 앞뒤의 정상 원소는 원래 차례대로 묶음째 낸다(복사 없이 0 사이 구간마다).
        uint32 runBegin = 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( isTextureHandleValid( pTransition[index]._texture, "transitionTextures" ) )
                continue;
            if ( index > runBegin )
                transitionTexturesNative( pTransition + runBegin, index - runBegin );
            runBegin = index + 1;
        }
        if ( count > runBegin )
            transitionTexturesNative( pTransition + runBegin, count - runBegin );
    }

    void IRHICommandContext::blitTexture( RHITextureHandle sourceTexture, RHITextureHandle destinationTexture )
    {
        const bool bSourceUsable = isRecordable( "blitTexture" ) && isTextureHandleValid( sourceTexture, "blitTexture(src)" );
        if ( bSourceUsable == false || isTextureHandleValid( destinationTexture, "blitTexture(dst)" ) == false )
            return;
        // 허용 조합은 여기 한 곳이 정한다(RHICheckedTextureBlit). 백버퍼는 장치가 채택한 형식과 지금 쥔 스왑체인 이미지의 크기다.
        // 미리 돌린 서피스(Android · 개발 강제 회전)의 이미지에는 복사로 쓰지 않는다. 복사는 돌리지 못해 그림이 눕는다. 읽기(사본 뜨기)는 이미지 그대로라 받는다.
        IRHIDevice&             device     = getContextDevice();
        const bool              bBackWrite = device.getSurfaceTransform() == RHISurfaceTransform::Identity;
        const RHIPhysicalExtent image      = device.getBackBufferImageExtent();
        const RHIPhysicalExtent planned    = device.getSurfaceRotation().getPhysicalExtent();
        // 창 크기가 엔진의 resize 보다 먼저 바뀐 프레임이면 이 프레임의 텍스처는 옛 크기라 이미지와 맞지 않는다. 범위 밖 복사는 장치 소실이므로 이 프레임 복사만
        // 건너뛰고 오류로 치지 않는다(다음 프레임이 새 크기로 짓는다). 언리얼도 뷰포트 크기 변경이 반영되기 전 프레임은 그리지 않는다.
        const bool bBackBlit = sourceTexture == kRHIBackBufferTexture || destinationTexture == kRHIBackBufferTexture;
        if ( bBackBlit && image != planned )
        {
            SW_LOG_INFO_ID( "RHI.BlitSkippedSwapChainResize", "blitTexture: the swap chain image is %#x%# but this frame was built for %#x%# (resize pending); skipped", image._width,
                            image._height, planned._width, planned._height );
            return;
        }
        const RHITextureInfo backInfo = RHICheckedTextureBlit::makeBackBufferInfo( device.getBackBufferFormat(), image._width, image._height );
        RHITextureInfo       sourceInfo{};
        RHITextureInfo       destinationInfo{};
        const auto           describe = [&]( RHITextureHandle texture, RHITextureInfo& outInfo, bool bWrite ) -> const RHITextureInfo*
        {
            if ( texture == kRHIBackBufferTexture )
                return bWrite == false || bBackWrite ? &backInfo : nullptr;
            return device.describeTexture( texture, outInfo ) ? &outInfo : nullptr;
        };
        const RHICheckedTextureBlit blit = RHICheckedTextureBlit::check( sourceTexture, describe( sourceTexture, sourceInfo, false ), destinationTexture, describe( destinationTexture, destinationInfo, true ),
                                                                         device.getCapabilities()._bBlitChannelSwizzle != SW_FALSE, "blitTexture" );
        if ( blit.isEmpty() )
            return;
        endRenderPassBefore( "blitTexture", RHIOutOfPassCommand::Blit );
        recordTextureUse( sourceTexture );
        recordTextureUse( destinationTexture );
        blitTextureNative( blit );
    }

    void IRHICommandContext::recordBufferUse( RHIBufferHandle buffer )
    {
        getContextDevice().getContractValidator().recordBufferUse( buffer );
    }

    void IRHICommandContext::recordTextureUse( RHITextureHandle texture )
    {
        getContextDevice().getContractValidator().recordTextureUse( texture );
    }

    void IRHICommandContext::transitionBuffer( RHIBufferHandle buffer, RHIBufferState newState )
    {
        const RHIBufferTransition transition{ buffer, newState };
        transitionBuffers( &transition, 1 );
    }

    void IRHICommandContext::transitionBuffers( const RHIBufferTransition* pTransition, uint32 count )
    {
        const bool bNoTransition = pTransition == nullptr || count == 0;
        if ( bNoTransition || isRecordable( "transitionBuffers" ) == false )
            return;
        endRenderPassBefore( "transitionBuffers", RHIOutOfPassCommand::Transition );
        for ( uint32 index = 0; index < count; ++index )
        {
            recordBufferUse( pTransition[index]._buffer );
        }
        transitionBuffersNative( pTransition, count );
    }

    void IRHICommandContext::copyBufferToReadback( RHIBufferHandle source, RHIBufferHandle readback, uint32 sizeBytes )
    {
        if ( isRecordable( "copyBufferToReadback" ) == false )
            return;
        const RHICheckedBufferReadback copy =
            RHICheckedBufferReadback::check( source, findBufferBytes( source ), readback, findBufferBytes( readback ), sizeBytes, "copyBufferToReadback" );
        using Internal    = IRHICommandContextInternal;
        const bool bTypes = copy.isEmpty() == false && validateBufferType( source, Internal::kCopySourceTypes, "copyBufferToReadback" ) &&
                            validateBufferType( readback, Internal::kReadbackTypes, "copyBufferToReadback" );
        if ( bTypes == false )
            return;
        endRenderPassBefore( "copyBufferToReadback", RHIOutOfPassCommand::Copy );
        recordBufferUse( source );
        copyBufferToReadbackNative( copy );
    }

    void IRHICommandContext::copyBufferToReadbackNative( const RHICheckedBufferReadback& copy )
    {
        copyBufferRegionNative( RHICheckedBufferCopy::fromReadback( copy ) );
    }

    void IRHICommandContext::copyBufferRegion( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes )
    {
        if ( isRecordable( "copyBufferRegion" ) == false )
            return;
        const RHICheckedBufferCopy copy =
            RHICheckedBufferCopy::check( destination, findBufferBytes( destination ), destinationOffset, source, findBufferBytes( source ), sourceOffset, sizeBytes, "copyBufferRegion" );
        using Internal             = IRHICommandContextInternal;
        const bool bSourceRejected = copy.isEmpty() || validateBufferType( source, Internal::kCopySourceTypes, "copyBufferRegion" ) == false;
        if ( bSourceRejected || validateBufferType( destination, Internal::kCopyDestinationTypes, "copyBufferRegion" ) == false )
            return;
        endRenderPassBefore( "copyBufferRegion", RHIOutOfPassCommand::Copy );
        recordBufferUse( destination );
        recordBufferUse( source );
        copyBufferRegionNative( copy );
    }

    void IRHICommandContext::uavBarrier( RHIBufferHandle buffer )
    {
        // 핸들 0 · 놓은 핸들 · UAV 가 없는 종류는 알리고 버린다(`uavBarrierTexture` 의 짝).
        if ( isRecordable( "uavBarrier" ) == false )
            return;
        const RHICheckedUAVBarrier barrier = RHICheckedUAVBarrier::check( &getContextDevice(), buffer, IRHICommandContextInternal::kUnorderedAccessTypes, "uavBarrier" );
        if ( barrier.isEmpty() )
            return;
        endRenderPassBefore( "uavBarrier", RHIOutOfPassCommand::Transition );
        recordBufferUse( buffer );
        SW_PROFILE_COUNT( "RT.RHI.uavBarriers", 1 ); // 버퍼 · 텍스처 판을 함께 센다(백엔드가 실제로 내는 배리어 수는 RT.Barrier.vkCalls 같은 백엔드 카운터)
        uavBarrierNative( barrier );
    }

#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
    void IRHICommandContext::fullBarrier()
    {
        if ( isRecordable( "fullBarrier" ) == false )
            return;
        endRenderPassBefore( "fullBarrier", RHIOutOfPassCommand::Transition );
        fullBarrierNative();
    }
#endif

    void IRHICommandContext::beginTextureAlias( RHITextureHandle texture )
    {
        if ( isRecordable( "beginTextureAlias" ) == false || isTextureHandleValid( texture, "beginTextureAlias" ) == false )
            return;
        endRenderPassBefore( "beginTextureAlias", RHIOutOfPassCommand::Transition );
        recordTextureUse( texture );
        beginTextureAliasNative( texture );
    }

    void IRHICommandContext::uavBarrierTexture( RHITextureHandle texture )
    {
        if ( isRecordable( "uavBarrierTexture" ) == false || isTextureHandleValid( texture, "uavBarrierTexture" ) == false )
            return;
        endRenderPassBefore( "uavBarrierTexture", RHIOutOfPassCommand::Transition );
        recordTextureUse( texture );
        SW_PROFILE_COUNT( "RT.RHI.uavBarriers", 1 );
        uavBarrierTextureNative( texture );
    }
} // namespace sw
