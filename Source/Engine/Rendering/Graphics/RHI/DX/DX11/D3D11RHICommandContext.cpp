#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/DX/DX11/D3D11RHICommandContext.h"

#include "Core/Container/array.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX11/D3D11RHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Rendering/Graphics/RHI/DX/RHIDxRenderState.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#if defined( SW_PLATFORM_WINDOWS )
namespace sw
{
    namespace
    {
        /**
         * @brief 동적 버퍼 @p pBuffer 를 WRITE_DISCARD 로 Map 해 앞에서부터 @p size 바이트를 씁니다.
         * @details Map 실패(장치 제거 · 메모리 부족)는 @p pWhat 이름의 오류로 남긴다. 조용히 건너뛰면 이전 내용으로 그려 원인이 화면에서만 보인다.
         *          장치 제거는 다음 Present 가 분실로 처리하므로 여기서 멈추지 않는다.
         */
        bool copyToDynamicBuffer( ID3D11DeviceContext& context, ID3D11Buffer* pBuffer, const void* pData, uint32 size, const utf8* pWhat )
        {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if ( D3DInfoQueueUtil::isHrSuccess( context.Map( pBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ), pWhat ) == false )
                return false;
            Memory::copy( mapped.pData, pData, size );
            context.Unmap( pBuffer, 0 );
            return true;
        }
    } // namespace

    IRHIDevice& D3D11RHICommandContext::getContextDevice() const
    {
        return *_pDevice;
    }

    bool D3D11RHICommandContext::hasNativeStream() const
    {
        // 떼어 낸 리스트(`detachFromDevice`)는 Deferred Context 를 쥔 채 디바이스만 놓는다 — 둘 다 있어야 기록한다.
        return _pContext != nullptr && _pDevice != nullptr;
    }

    D3D11RHICommandContext::D3D11RHICommandContext( D3D11RHIDevice* pDevice, ID3D11DeviceContext* pContext )
        : _pDevice{ pDevice }
        , _pContext{ pContext }
        , _pState{ pDevice != nullptr ? &pDevice->_recordingState : nullptr }
        , _bAnnotationQueried{ SW_FALSE }
        , _bNullBeforeOffsetRebind{ SW_FALSE }
    {
        initializeConstantBufferBinding();
    }

    D3D11RHICommandContext::D3D11RHICommandContext( D3D11RHIDevice* pDevice )
        : _pDevice{ pDevice }
        , _pContext{ nullptr }
        , _pState{ nullptr }
        , _bAnnotationQueried{ SW_FALSE }
        , _bNullBeforeOffsetRebind{ SW_FALSE }
        , _deferredContext{ createDeferredContext( pDevice ) }
        , _finishedList{ nullptr }
        , _ownState{}
    {
        _pContext = _deferredContext.Get();
        _pState   = &_ownState;
        initializeConstantBufferBinding();
        if ( _pDevice != nullptr && _deferredContext != nullptr )
            _pDevice->_liveCommandLists.add( this );
    }

    D3D11RHICommandContext::~D3D11RHICommandContext()
    {
        if ( _pDevice != nullptr && _deferredContext != nullptr )
            _pDevice->_liveCommandLists.remove( this );
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> D3D11RHICommandContext::createDeferredContext( D3D11RHIDevice* pDevice )
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        if ( pDevice == nullptr || pDevice->_device == nullptr )
        {
            SW_LOG_ERROR_ID( "D3D11RHICommandContext.CreateDeferredContextPreconditionFailed", "D3D11RHICommandContext::createDeferredContext: precondition failed (device=%#)",
                             pDevice != nullptr && pDevice->_device != nullptr );
            return context;
        }

        // 드라이버가 커맨드 리스트를 네이티브로 지원하지 않아도 D3D11 런타임이 소프트웨어로
        // 에뮬레이션하므로 이 호출은 항상 성공한다(느려질 뿐).
        const HRESULT hr = pDevice->_device->CreateDeferredContext( 0, context.GetAddressOf() );
        if ( FAILED( hr ) )
        {
            SW_LOG_ERROR_ID( "D3D11RHICommandContext.CreateDeferredContextFailed", "D3D11RHICommandContext::createDeferredContext: CreateDeferredContext failed hr=0x%#", static_cast<uint32>( hr ) );
            context.Reset();
        }
        return context;
    }

    void D3D11RHICommandContext::detachFromDevice()
    {
        releaseRecordedState();
        _pDevice = nullptr;
    }

    void D3D11RHICommandContext::releaseRecordedState()
    {
        if ( _deferredContext == nullptr )
            return;
        _finishedList.Reset();
        beginRecording();
    }

    void D3D11RHICommandContext::beginCommandList()
    {
        if ( _deferredContext == nullptr )
            return;
        // FinishCommandList(FALSE, ...) 가 이전 실행 직후 Deferred Context 를 이미 기본 상태로
        // 되돌려 놨다. 이전에 제출한 네이티브 리스트 참조를 정리하고, 그 기본 상태에 없는 정적 샘플러 세트를 다시 바인딩한다.
        _finishedList.Reset();
        beginRecording();
        if ( _pDevice != nullptr )
            _pDevice->bindStaticSamplers( _deferredContext.Get() );
    }

    void D3D11RHICommandContext::endCommandListNative()
    {
        if ( _deferredContext == nullptr )
            return;
        _deferredContext->FinishCommandList( FALSE, _finishedList.ReleaseAndGetAddressOf() );
    }

    void D3D11RHICommandContext::writeTimestamp( uint32 slotIndex )
    {
        if ( _pDevice != nullptr && _deferredContext != nullptr )
            _pDevice->writeTimestampSlot( _deferredContext.Get(), slotIndex );
    }

    void D3D11RHICommandContext::initializeConstantBufferBinding()
    {
        if ( _pContext == nullptr )
            return;
        // 장치 초기화가 D3D11.1 구간 능력을 요구하므로 Windows 8+ 런타임이다 — 실패는 오류로 남기고 구간 바인딩만 건너뛴다.
        (void)D3DInfoQueueUtil::isHrSuccess( _pContext->QueryInterface( IID_PPV_ARGS( _context1.GetAddressOf() ) ), "QueryInterface (ID3D11DeviceContext1)" );
        const bool bEmulatedDeferred = _pContext->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED && _pDevice != nullptr && _pDevice->_bDriverCommandLists == SW_FALSE;
        _bNullBeforeOffsetRebind     = bEmulatedDeferred ? SW_TRUE : SW_FALSE;
    }

    void D3D11RHICommandContext::blitTextureNative( const RHICheckedTextureBlit& blit )
    {
        const auto resolve = [this]( RHITextureHandle texture ) -> Microsoft::WRL::ComPtr<ID3D11Texture2D>
        {
            if ( texture == kRHIBackBufferTexture )
                return _pDevice->_swapChain.getBackBufferTexture();
            const D3D11RHIDevice::TextureRecord* const pRecord = _pDevice->resolveTexture( texture );
            return pRecord != nullptr ? pRecord->_texture : nullptr;
        };
        const Microsoft::WRL::ComPtr<ID3D11Texture2D> sourceTexture      = resolve( blit.getSource() );
        const Microsoft::WRL::ComPtr<ID3D11Texture2D> destinationTexture = resolve( blit.getDestination() );
        if ( sourceTexture == nullptr || destinationTexture == nullptr )
            return;
        if ( blit.isResolve() )
        {
            // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-resolvesubresource
            _pContext->ResolveSubresource( destinationTexture.Get(), 0, sourceTexture.Get(), 0, DXGIFormatRow::toNative( blit.getFormat() ) );
            return;
        }
        // 밉 0 · 면 0 만 옮긴다. CopyResource 는 밉 수까지 같아야 하고 나머지 밉도 옮겨 다른 백엔드와 결과가 갈린다.
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion
        _pContext->CopySubresourceRegion( destinationTexture.Get(), 0, 0, 0, 0, sourceTexture.Get(), 0, nullptr );
    }

    void D3D11RHICommandContext::beginRecording()
    {
        resetBindings();
        clearNativeState();
    }

    void D3D11RHICommandContext::clearNativeState()
    {
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-clearstate
        _pContext->ClearState();
        invalidateNativeShadow();
    }

    void D3D11RHICommandContext::executeNativeCommandList( ID3D11CommandList& list )
    {
        // RestoreContextState 가 FALSE 면 실행 뒤 컨텍스트가 기본 상태로 돌아간다.
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-executecommandlist
        _pContext->ExecuteCommandList( &list, FALSE );
        invalidateNativeShadow();
    }

    void D3D11RHICommandContext::invalidateNativeShadow()
    {
        markBindingsDirty();
        _pState->_constantBuffers.invalidate();
        _pState->_boundNativeGraphicsPSO = nullptr;
        _pState->_boundNativeComputePSO  = nullptr;
        _pState->_geometry.invalidate();
        for ( RHIShaderSlots::Mask& mask : _pState->_arrSRVMask )
        {
            mask = RHIShaderSlots::Mask{};
        }
        Memory::set( _pState->_arrSRVTexture, 0, sizeof( _pState->_arrSRVTexture ) );
        Memory::set( _pState->_arrComputeUAVBuffer, 0, sizeof( _pState->_arrComputeUAVBuffer ) );
        Memory::set( _pState->_arrComputeUAVTexture, 0, sizeof( _pState->_arrComputeUAVTexture ) );
    }

    void D3D11RHICommandContext::syncNativeState()
    {
        if ( _pState != &_pDevice->_recordingState )
            return; // 리스트의 Deferred Context 는 이 컨텍스트만 쓴다
        const uint32 serial = _pDevice->_nativeContextSerial.load();
        if ( serial == _pState->_nativeContextSerialSeen )
            return;
        // 바깥 코드가 건 SRV · UAV 는 그림자에 없다. 그대로 두면 다음 첨부(`unbindForRenderTarget`)가 그 칸을 찾지 못하니 모두 떼고 잊는다. 열린 패스의 렌더 타깃은 남아야 해서 `ClearState` 는 쓰지 않는다.
        // 바깥 코드는 엔진이 쓰지 않는 칸(지오메트리 단계, 엔진 칸 뒤의 번호)에도 걸 수 있어 DX11 이 가진 칸 전부를 뗀다. CS UAV 는 기능 수준 11_1 부터 64 칸이다.
        // https://learn.microsoft.com/en-us/windows/win32/direct3d11/direct3d-11-1-features
        static_assert( RHIShaderSlots::kShaderResourceCount <= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, "엔진 텍스처 칸이 DX11 의 단계 SRV 칸(t0..t127)을 넘는다" );
        ID3D11ShaderResourceView*  arrNullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
        ID3D11UnorderedAccessView* arrNullUAV[D3D11_1_UAV_SLOT_COUNT]{};
        const uint32               uavCount = _pDevice->supportsFeatureLevel11_1() ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
        _pContext->PSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->VSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->GSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->HSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->DSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->CSSetShaderResources( 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, arrNullSRV );
        _pContext->CSSetUnorderedAccessViews( 0, uavCount, arrNullUAV, nullptr );
        invalidateNativeShadow();
        _pState->_nativeContextSerialSeen = serial;
    }

    void D3D11RHICommandContext::bindComputePipelineForDispatch()
    {
        const D3D11RHIDevice::D3D11PipelineStateRecord* pRecord = requirePipeline( _pDevice->_pipelineStates.find( _bindings._computePSO ), RHIBindPoint::Compute,
                                                                                   []( const D3D11RHIDevice::D3D11PipelineStateRecord& record )
        { return record._cs != nullptr; } );
        syncNativeState();
        if ( _pState->_boundNativeComputePSO != _bindings._computePSO )
        {
            _pContext->CSSetShader( pRecord->_cs.Get(), nullptr, 0 );
            _pState->_boundNativeComputePSO = _bindings._computePSO;
        }
        flushShaderSlots( RHIBindPoint::Compute );
        flushRootConstants( RHIBindPoint::Compute );
    }

    RHIRenderPassBeginResult D3D11RHICommandContext::beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent )
    {
        syncNativeState(); // 바깥 코드가 건 칸을 첨부보다 먼저 뗀다
        ID3D11RenderTargetView* arrRTV[kMaxColorAttachments]{};
        uint32                  rtCount{ 0 };
        const bool              bBackBuffer = beginInfo._bBindColor != SW_FALSE && beginInfo._arrColorTarget[0] == kRHIBackBufferTexture;
        D3D11RHISwapChain&      swapChain   = bBackBuffer ? _pDevice->useSwapChain( beginInfo._pSwapChain ) : _pDevice->_swapChain;
        outTargetExtent                     = swapChain.getImageExtent();
        if ( beginInfo._bBindColor != SW_FALSE )
        {
            for ( uint32 attachmentIndex = 0; attachmentIndex < beginInfo.getBoundColorCount(); ++attachmentIndex )
            {
                const RHITextureHandle  colorHandle = beginInfo._arrColorTarget[attachmentIndex];
                ID3D11RenderTargetView* pRTV{ nullptr };
                if ( colorHandle == kRHIBackBufferTexture )
                {
                    pRTV = ( attachmentIndex == 0 ) ? swapChain.getBackBufferRTV() : nullptr;
                }
                else
                {
                    D3D11RHIDevice::TextureRecord* pTexture = _pDevice->resolveTexture( colorHandle );
                    if ( pTexture != nullptr )
                        pRTV = pTexture->findSliceRTV( beginInfo._arrColorTargetSlice[attachmentIndex], beginInfo._arrColorTargetMip[attachmentIndex] );
                    if ( pTexture != nullptr && attachmentIndex == 0 )
                        outTargetExtent = pTexture->getMipExtent( beginInfo._arrColorTargetMip[attachmentIndex] );
                }
                // 타깃을 못 건 패스는 결과로 알린다. 빈 RTV 로 Begun 을 돌려주면 드로우가 아무 데도 쓰지 않고 지나간다(공용 계약: 못 걸면 알리고 버림).
                // 렌더 타깃 용도가 없는 텍스처 · 1 번 칸 이후의 백버퍼는 공용 입구가 먼저 거절한다(`findUnusableTarget`). 여기 닿는 것은 서술이 없는 핸들(놓은 텍스처 · 백버퍼 없음)이다.
                if ( pRTV == nullptr )
                    return colorHandle == kRHIBackBufferTexture && attachmentIndex == 0 ? RHIRenderPassBeginResult::NoBackBuffer : RHIRenderPassBeginResult::Failed;
                // 언리얼 D3D11 RHI 의 SetRenderTargets 처럼 첨부를 걸 때마다 같은 텍스처의 SRV · UAV 칸을 뗀다. 전이(`transitionTexturesNative`)만 믿으면,
                // 전이 없이 그 텍스처를 읽은 쪽(에디터 UI 가 그린 뷰 타깃)이 남긴 칸 때문에 OMSetRenderTargets 가 해저드를 낸다.
                unbindForRenderTarget( colorHandle );
                arrRTV[rtCount++] = pRTV;

                const RHIRenderPassLoadOp loadOp = beginInfo._arrLoadOp[attachmentIndex];
                const float32*            pClear = beginInfo._arrClearColor[attachmentIndex].data();
                if ( loadOp == RHIRenderPassLoadOp::Clear )
                    _pContext->ClearRenderTargetView( pRTV, pClear );
            }
        }

        ID3D11DepthStencilView* pDSV{ nullptr };
        if ( beginInfo._depthTarget != nullptr )
        {
            D3D11RHIDevice::TextureRecord* pDepthTexture = _pDevice->resolveTexture( beginInfo._depthTarget );
            if ( pDepthTexture != nullptr )
                pDSV = pDepthTexture->findSliceDSV( beginInfo._depthTargetSlice, beginInfo._depthTargetMip );
            if ( pDSV == nullptr )
                return RHIRenderPassBeginResult::Failed; // 깊이 용도는 공용 입구가 봤다. 여기 닿는 것은 서술이 없는 핸들이다
            unbindForRenderTarget( beginInfo._depthTarget );
            if ( beginInfo._bBindColor == SW_FALSE )
                outTargetExtent = pDepthTexture->getMipExtent( beginInfo._depthTargetMip );
        }

        if ( beginInfo._depthLoadOp == RHIRenderPassLoadOp::Clear && pDSV != nullptr )
            _pContext->ClearDepthStencilView( pDSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, beginInfo._clearDepth, beginInfo._clearStencil );

        if ( rtCount > 0 )
            _pContext->OMSetRenderTargets( rtCount, arrRTV, pDSV );
        else
            _pContext->OMSetRenderTargets( 0, nullptr, pDSV );
        _pState->_boundRenderTargetCount = rtCount;

        return RHIRenderPassBeginResult::Begun;
    }

    /**
     * @brief D3D11 에는 끝낼 렌더 패스가 없습니다. 비어 있는 것이 맞습니다.
     * @details 패스 규칙(열림 상태, 패스 밖 일 전에 닫기, 패스 없는 드로우 버리기)은 `IRHICommandContext` 가 다섯 백엔드에 같이 지킨다 — 여기는 네이티브로 할 일만 한다.
     *          Vulkan · DX12 는 네이티브 패스를 닫고, GL 은 기본 프레임버퍼와 `glClipControl` 을 되돌린다. D3D11 은 즉시 모드라 패스 객체가 없고 렌더 타깃도 그대로 둔다.
     *          끝난 타깃을 컴퓨트 UAV 로 거는 해저드는 `bindComputeUAV` 가 RT 를 떼서 막는다.
     */
    void D3D11RHICommandContext::endRenderPassNative()
    {
    }

    bool D3D11RHICommandContext::canRecordInsideSuspendedRenderPass( RHIOutOfPassCommand command ) const
    {
        // 이은 패스는 beginRenderPassNative 를 건너뛰어 OMSetRenderTargets 를 다시 걸지 않는다. OM 바인딩을 건드리는 일만 패스를 끊는다.
        switch ( command )
        {
            case RHIOutOfPassCommand::Transition: // SRV · CS UAV 슬롯만 뗀다
            case RHIOutOfPassCommand::Copy:       // CopySubresourceRegion 은 바인딩과 상관없다
            case RHIOutOfPassCommand::Blit:
                return true;
            case RHIOutOfPassCommand::Dispatch: // flushShaderSlots 가 RTV · DSV 를 뗀다
            case RHIOutOfPassCommand::NewRenderPass:
                return false;
        }
        return false;
    }

    void D3D11RHICommandContext::uavBarrierNative( const RHICheckedUAVBarrier& /*barrier*/ )
    {
        // D3D11 은 같은 컨텍스트의 디스패치를 순서대로 실행하고 UAV 위험도 드라이버가 처리한다.
        // 명시적 배리어 개념 자체가 없다. 의도적으로 아무것도 하지 않는다.
    }

    void D3D11RHICommandContext::uavBarrierTextureNative( RHITextureHandle /*texture*/ )
    {
        // 버퍼 판과 같다 — 컨텍스트가 디스패치를 순서대로 실행하고 UAV 위험을 드라이버가 처리한다.
    }

    void D3D11RHICommandContext::fullBarrierNative()
    {
        // D3D11 에는 장벽 API 가 없다. 런타임 · 드라이버가 리소스 위험을 추적해 명령 순서를 지키므로 할 일이 없다(Flush 는 제출만 앞당기고 GPU 를 직렬로 만들지 않는다).
    }

    void D3D11RHICommandContext::transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count )
    {
        for ( uint32 index = 0; index < count; ++index )
        {
            unbindForBufferState( pTransition[index]._buffer, pTransition[index]._state );
        }
    }

    void D3D11RHICommandContext::unbindForBufferState( RHIBufferHandle buffer, RHIBufferState newState )
    {
        // D3D11 에 배리어는 없다. 하지만 "이제 읽는다" 는 요청이 할 일 없는 것은 아니다. 같은 리소스를
        // 출력(UAV)과 입력(SRV)에 동시에 걸 수 없어서, UAV 를 안 떼면 런타임이 SRV 를 NULL 로 강제하고
        // 경고만 낸다. 정점 셰이더는 0 을 읽고 화면에서 통째로 사라진다(예: 인스턴스 버퍼 t4).
        // 그래서 읽기 상태로 돌릴 때 이 버퍼가 걸린 CS UAV 슬롯을 여기서 뗀다.
        // 상태마다 뗄지를 열거로 정한다 — `default:` 가 없어 새 상태가 생기면 이 switch 가 컴파일 경고(-Werror=switch)로 결정을 요구한다.
        bool bReleasesUAV{ true };
        switch ( newState )
        {
            case RHIBufferState::UnorderedAccess:
            {
                bReleasesUAV = false; // 쓰기로 돌아갈 때는 bindComputeUAV 가 다시 건다
                break;
            }
            case RHIBufferState::Common:
            case RHIBufferState::ShaderResource:
            case RHIBufferState::IndirectArgument:
            case RHIBufferState::CopyDestination:
            case RHIBufferState::VertexOrConstant:
            case RHIBufferState::Index:
            case RHIBufferState::CopySource:
            case RHIBufferState::Count:
            {
                break; // 읽기 · 복사 상태는 UAV 에서 뗀다
            }
        }
        if ( bReleasesUAV )
            releaseComputeUAV( buffer );
    }

    void D3D11RHICommandContext::releaseComputeUAV( RHIBufferHandle buffer )
    {
        const bool bNoUAVToRelease = _pContext == nullptr || _pState == nullptr || buffer == nullptr;
        if ( bNoUAVToRelease )
            return;

        ID3D11UnorderedAccessView* pNull{ nullptr };
        for ( uint32 slot = 0; slot < D3D11_PS_CS_UAV_REGISTER_COUNT; ++slot )
        {
            if ( _pState->_arrComputeUAVBuffer[slot] != buffer )
                continue;
            _pContext->CSSetUnorderedAccessViews( slot, 1, &pNull, nullptr );
            _pState->_arrComputeUAVBuffer[slot] = nullptr;
            if ( slot < RHIShaderSlots::kUnorderedAccessCount )
                _bindings.getSlots( RHIBindPoint::Compute ).markDirty( RHIShaderSlotType::UnorderedAccess, slot ); // 걸린 채면 다음 디스패치가 다시 건다
        }
    }

    uint64 D3D11RHICommandContext::findBufferBytes( RHIBufferHandle buffer ) const
    {
        ID3D11Buffer* const pBuffer = _pDevice->resolveBuffer( buffer );
        if ( pBuffer == nullptr )
            return 0;
        D3D11_BUFFER_DESC desc{};
        pBuffer->GetDesc( &desc );
        return desc.ByteWidth;
    }

    void D3D11RHICommandContext::copyBufferRegionNative( const RHICheckedBufferCopy& copy )
    {
        ID3D11Buffer* pSource = _pDevice->resolveBuffer( copy.getSource() );
        ID3D11Buffer* pTarget = _pDevice->resolveBuffer( copy.getDestination() );
        if ( pSource == nullptr || pTarget == nullptr )
            return;
        // DX11 은 상태가 없다 — 즉시 컨텍스트가 순서를 지킨다. 박스는 원본 바이트 구간이다(버퍼는 1 차원).
        const uint64    sourceOffset = copy.getSourceOffset();
        const D3D11_BOX region{ static_cast<UINT>( sourceOffset ), 0, 0, static_cast<UINT>( sourceOffset + copy.getSizeBytes() ), 1, 1 };
        _pContext->CopySubresourceRegion( pTarget, 0, static_cast<UINT>( copy.getDestinationOffset() ), 0, 0, pSource, 0, &region );
    }

    void D3D11RHICommandContext::setGraphicsUnorderedAccess( uint32 slot, ID3D11UnorderedAccessView* pUAV, RHIBufferHandle buffer )
    {
        // OM 에 건 UAV 는 정점 ~ 픽셀 단계가 같은 번호로 본다(https://learn.microsoft.com/en-us/windows/win32/direct3d11/direct3d-11-1-features). 그 번호는 렌더 타깃 칸과 같은 자리다 — UAVStartSlot 은 건 렌더 타깃 수 이상이어야 한다. 모자라면 걸지 않는다(셰이더의 쓰기는 버려진다).
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-omsetrendertargetsandunorderedaccessviews
        // 기능 수준 11_1 이상은 UAV 가 64 칸이라 메시지 링이 렌더 타깃 여덟 칸 뒤에 있다. 셰이더도 같은 장치 질의로 그 레지스터를 선언한다(`RHIShaderRequest::resolveGraphics`).
        static_assert( shaderslot::kGPUMessageUAVBehindTargets >= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT && shaderslot::kGPUMessageUAVBehindTargets < D3D11_1_UAV_SLOT_COUNT,
                       "메시지 링의 레지스터는 렌더 타깃 칸 뒤이고 11_1 의 UAV 칸 안이어야 한다" );
        const bool   bBehindTargets = slot == shaderslot::kGPUMessageUAV && _pDevice->supportsFeatureLevel11_1();
        const uint32 registerIndex  = bBehindTargets ? shaderslot::kGPUMessageUAVBehindTargets : slot;
        if ( registerIndex < _pState->_boundRenderTargetCount || slot >= D3D11_PS_CS_UAV_REGISTER_COUNT )
        {
            if ( pUAV != nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "D3D11RHICommandContext.GraphicsUAVBehindTargets", "graphics UAV: u%# is not behind the %# bound render targets - D3D11 pixel shader UAVs share the render target slots, the writes are dropped",
                                      registerIndex, _pState->_boundRenderTargetCount );
            }
            return;
        }
        releaseComputeUAV( buffer ); // CS 에 걸린 채면 런타임이 오류(RHI.ValidationHazard)와 함께 뗀다
        // 렌더 타깃 · 깊이는 그대로 두고(KEEP) UAV 하나만 건다.
        _pContext->OMSetRenderTargetsAndUnorderedAccessViews( D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, registerIndex, 1, &pUAV, nullptr );
        _bindings.getSlots( RHIBindPoint::Compute ).markDirty( RHIShaderSlotType::UnorderedAccess, slot ); // 텍스처 UAV 는 CS 기록이 없다. 런타임이 뗐을 수 있어 다음 디스패치가 다시 건다
    }

    void D3D11RHICommandContext::setComputeUnorderedAccess( uint32 slot, ID3D11UnorderedAccessView* pUAV, const RHIBindlessResourceEntry& source, const RHIShaderSlots::Mask& pendingMask )
    {
        // 두 UAV 는 하위 리소스를 나누면 부딪친다. 버퍼는 하위 리소스가 하나라 같은 버퍼의 UAV 둘은 늘 부딪친다.
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-omsetrendertargetsandunorderedaccessviews
        // 다른 CS 칸에 남은 같은 버퍼는 런타임이 오류(RHI.ValidationHazard)와 함께 NULL 로 떼고, 그림자는 그 칸이 걸린 줄 알아 다음 디스패치가 다시 걸지 않는다.
        // 그래서 여기서 먼저 떼고 그림자도 맞춘다(언리얼 D3D11 RHI 가 UAV 를 걸기 전에 겹친 바인딩을 푸는 자리).
        const RHIBufferHandle      buffer = source._buffer;
        ID3D11UnorderedAccessView* pNull{ nullptr };
        RHIShaderSlots&            slots = _bindings.getSlots( RHIBindPoint::Compute );
        for ( uint32 other = 0; buffer != nullptr && other < D3D11_PS_CS_UAV_REGISTER_COUNT; ++other )
        {
            if ( other == slot || _pState->_arrComputeUAVBuffer[other] != buffer )
                continue;
            _pContext->CSSetUnorderedAccessViews( other, 1, &pNull, nullptr );
            _pState->_arrComputeUAVBuffer[other] = nullptr;
            if ( other >= RHIShaderSlots::kUnorderedAccessCount )
                continue;
            const RHIDescriptorIndex otherIndex  = slots.get( RHIShaderSlotType::UnorderedAccess, other );
            const bool               bSameBuffer = otherIndex != kInvalidDescriptorIndex && _pDevice->_bindless.findUAV( RHIUnorderedAccessIndex{ otherIndex } )._source._buffer == buffer;
            if ( bSameBuffer == false )
                continue; // 이번 디스패치가 그 칸에 다른 것을 건다(아직 내지 않은 칸)
            if ( pendingMask.test( other ) )
            {
                // 이번 디스패치가 한 버퍼를 두 칸에 걸었다. DX12 · Vulkan 은 되지만 D3D11 은 한 칸만 남는다. 쓰지 않는 칸에도 따로 자리표 버퍼를 건다.
                SW_LOG_ERROR_ONCE_ID( "D3D11RHICommandContext.ComputeUAVAliased", "dispatch binds one buffer to u%# and u%# - D3D11 keeps a buffer on one UAV slot only, the other one is left empty (bind a placeholder buffer of its own)",
                                      other, slot );
                continue;
            }
            slots.bind( RHIShaderSlotType::UnorderedAccess, other, kInvalidDescriptorIndex ); // 앞 디스패치가 남긴 칸이다. 뗀 것을 그림자에도 적는다
        }
        _pContext->CSSetUnorderedAccessViews( slot, 1, &pUAV, nullptr );
        // 버퍼는 transitionBuffer 가 읽기 상태로 갈 때, 텍스처는 렌더 패스가 첨부로 걸 때 이 기록을 보고 뗀다.
        _pState->_arrComputeUAVBuffer[slot]  = buffer;
        _pState->_arrComputeUAVTexture[slot] = source._texture;
    }

    void D3D11RHICommandContext::flushShaderSlots( RHIBindPoint point )
    {
        RHIShaderSlots&           slots       = _bindings.getSlots( point );
        const bool                bCompute    = point == RHIBindPoint::Compute;
        const RHIDrawDiagnostics& diagnostics = _pDevice->getDrawDiagnostics();
        if ( slots.isDirty( RHIShaderSlotType::ConstantBuffer ) )
        {
            slots.flush( RHIShaderSlotType::ConstantBuffer, [this, point]( uint32 slot, RHIDescriptorIndex index )
            { bindConstantBufferAt( index, slot, point ); } );
        }
        // 컴퓨트는 렌더 패스 밖에서 돈다. 앞 패스의 렌더 타깃이나 픽셀 UAV 가 이 디스패치의 UAV(깊이 히스토리) · SRV(방금 그린 타깃) 자원이면 런타임이 한쪽을 강제로 떼며 오류를 낸다.
        // RTV · DSV · UAV 를 한 호출로 모두 뗀다(OMSetRenderTargets 는 픽셀 UAV 를 남긴다). 그래픽스 슬롯은 다음 렌더 패스가 비우고 다시 건다(`resetGraphics`).
        const bool bBindsResource = slots.isDirty( RHIShaderSlotType::UnorderedAccess ) || slots.isDirty( RHIShaderSlotType::ShaderResource );
        if ( bCompute && bBindsResource )
        {
            _pContext->OMSetRenderTargetsAndUnorderedAccessViews( 0, nullptr, nullptr, 0, 0, nullptr, nullptr );
            _pState->_boundRenderTargetCount = 0;
        }
        // u 를 t 보다 먼저 낸다 — 앞 PSO 의 u 로 남은 버퍼를 이번 PSO 가 t 로 읽으면 런타임이 SRV 를 비운다.
        if ( slots.isDirty( RHIShaderSlotType::UnorderedAccess ) )
        {
            const RHIShaderSlots::Mask pendingUAVMask = slots._arrDirtyMask[static_cast<uint32>( RHIShaderSlotType::UnorderedAccess )];
            slots.flush( RHIShaderSlotType::UnorderedAccess, [&]( uint32 slot, RHIDescriptorIndex index )
            {
                // 빈 번호 · 놓인 번호는 빈 칸이 온다. 뷰와 원본 버퍼를 한 번의 잠금으로 함께 읽는다.
                const D3D11RHIDevice::UAVEntry entry = _pDevice->_bindless.findUAV( RHIUnorderedAccessIndex{ index } );
                if ( index != kInvalidDescriptorIndex && entry._uav == nullptr )
                    diagnostics.reportDescriptorNotRegistered( "u", slot, index );
                ID3D11UnorderedAccessView*     pUAV   = entry._uav.Get();
                const RHIBindlessResourceEntry source = pUAV != nullptr ? entry._source : RHIBindlessResourceEntry{};
                if ( bCompute )
                    setComputeUnorderedAccess( slot, pUAV, source, pendingUAVMask );
                else
                    setGraphicsUnorderedAccess( slot, pUAV, source._buffer );
            } );
        }
        if ( slots.isDirty( RHIShaderSlotType::ShaderResource ) == false )
            return;
        slots.flush( RHIShaderSlotType::ShaderResource, [&]( uint32 slot, RHIDescriptorIndex index )
        {
            ID3D11ShaderResourceView* pSRV{ nullptr };
            RHITextureHandle          texture{ 0 };
            if ( index != kInvalidDescriptorIndex )
            {
                if ( slot < RHIShaderSlots::kBufferResourceCount )
                {
                    pSRV = findBindlessBufferSRV( RHIBufferSRVIndex{ index } );
                }
                else
                {
                    texture                                            = _pDevice->_bindless.findTexture( RHITextureSRVIndex{ index } );
                    const D3D11RHIDevice::TextureRecord* const pRecord = texture != nullptr ? _pDevice->resolveTexture( texture ) : nullptr;
                    pSRV                                               = pRecord != nullptr ? pRecord->_srv.Get() : nullptr;
                }
                if ( pSRV == nullptr )
                    diagnostics.reportDescriptorNotRegistered( "t", slot, index );
            }
            setShaderResource( point, slot, pSRV, texture );
        } );
    }

    void D3D11RHICommandContext::setShaderResource( RHIBindPoint point, uint32 slot, ID3D11ShaderResourceView* pSRV, RHITextureHandle texture )
    {
        const uint32          pointIndex = static_cast<uint32>( point );
        RHIShaderSlots::Mask& mask       = _pState->_arrSRVMask[pointIndex];
        if ( pSRV != nullptr )
            mask.set( slot );
        else
            mask.reset( slot );
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): `slot` 은 칸 비트의 번호라 `kShaderResourceCount` 보다 작다(`RHISlotMask::set` 이 범위 밖 비트를 세우지 않는다)
        _pState->_arrSRVTexture[pointIndex][slot] = pSRV != nullptr ? texture : RHITextureHandle{ 0 };
        if ( point == RHIBindPoint::Compute )
        {
            _pContext->CSSetShaderResources( slot, 1, &pSRV );
            return;
        }
        _pContext->PSSetShaderResources( slot, 1, &pSRV );
        // 구조 버퍼는 모든 스테이지가 읽는다(변위 머티리얼의 헐 · 도메인이 머티리얼 · 인스턴스 버퍼를 읽는다). 머티리얼 텍스처는 정점 셰이더도 읽고(툰 외곽선 두께 텍스처 —
        // MToon), 변위 머티리얼의 높이 맵은 도메인이 읽는다. 헐은 읽지 않지만 같은 자리를 함께 건다 — 스테이지마다 다른 표를 두지 않는다. 다른 백엔드는 모든 스테이지가 본다.
        const bool bBufferSlot   = slot < RHIShaderSlots::kBufferResourceCount;
        const bool bMaterialSlot = shaderslot::kMaterialTexture0 <= slot && slot < shaderslot::kMaterialTexture0 + shaderslot::kMaterialTextureCount;
        if ( bBufferSlot || bMaterialSlot )
        {
            _pContext->VSSetShaderResources( slot, 1, &pSRV );
            _pContext->HSSetShaderResources( slot, 1, &pSRV );
            _pContext->DSSetShaderResources( slot, 1, &pSRV );
        }
        // 엔진 칸 중 정점 단계가 읽는 칸(표면 변형 층 — 지면 · 지형이 정점을 내린다)도 정점 단계에 건다. 칸은 표가 정한다(shaderslot::emulated).
        if ( slot == shaderslot::emulated::kVertexStageEngineTexture )
            _pContext->VSSetShaderResources( slot, 1, &pSRV );
        // 짝 샘플러는 걸지 않는다 — DX11 샘플러 슬롯은 16 개뿐이라 엔진 텍스처 칸(t32..)과 머티리얼 칸(t16..t31)은 셰이더가 정적 세트(s9..s15)의 샘플러로 읽는다.
    }

    bool D3D11RHICommandContext::bindGraphicsPipelineForDraw()
    {
        const D3D11RHIDevice::D3D11PipelineStateRecord* pPSO = requirePipeline( _pDevice->_pipelineStates.find( _bindings._graphicsPSO ), RHIBindPoint::Graphics,
                                                                                []( const D3D11RHIDevice::D3D11PipelineStateRecord& record )
        { return record._vs != nullptr; } );

        syncNativeState(); // 바깥 코드가 컨텍스트를 만졌으면 IA 그림자도 그 안에서 비워지므로 버퍼 걸기 앞에 부른다
        // PSO 가 읽는 슬롯에만 버퍼를 건다(정점 입력이 없는 셰이더는 레이아웃이 비어 아무 슬롯도 읽지 않는다). 건 버퍼가 부서졌으면(세대가 달라 풀리지 않는다)
        // 드로우를 버린다 — IASetVertexBuffers 를 건너뛰면 직전 드로우의 버퍼로 그린다.
        const bool bBound = _bindings._geometry.bindVertexBuffersForDraw( _pDevice->getDrawDiagnostics(), pPSO->_vertexLayout, [this]( uint32 slot, const RHIBufferBinding& binding )
        {
            ID3D11Buffer* const pVb = _pDevice->resolveBuffer( binding._buffer );
            if ( pVb == nullptr )
                return false;
            if ( _pState->_geometry.updateVertexSlot( slot, binding, pVb ) == false )
                return true; // 이 컨텍스트에 이미 건 같은 버퍼다(네이티브 상태가 지워질 때까지 남는다)
            UINT stride = binding._stride;
            UINT offset = binding._offset;
            _pContext->IASetVertexBuffers( slot, 1, &pVb, &stride, &offset );
            return true;
        } );
        if ( bBound == false )
            return false;

        if ( _pState->_boundNativeGraphicsPSO != _bindings._graphicsPSO )
        {
            // PS · 선택 스테이지는 없는 PSO 에서 비운다 — 남겨 두면 다음 드로우가 앞 PSO 의 스테이지를 지난다(깊이 전용 PSO 는 픽셀 스테이지가 없다).
            _pContext->IASetInputLayout( pPSO->_inputLayout.Get() );
            _pContext->IASetPrimitiveTopology( pPSO->_topology );
            _pContext->GSSetShader( pPSO->_gs.Get(), nullptr, 0 );
            _pContext->HSSetShader( pPSO->_hs.Get(), nullptr, 0 );
            _pContext->DSSetShader( pPSO->_ds.Get(), nullptr, 0 );
            _pContext->VSSetShader( pPSO->_vs.Get(), nullptr, 0 );
            _pContext->PSSetShader( pPSO->_ps.Get(), nullptr, 0 );
            if ( pPSO->_rasterizerState )
                _pContext->RSSetState( pPSO->_rasterizerState.Get() );
            if ( pPSO->_blendState )
            {
                constexpr float32 arrBlendFactor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
                _pContext->OMSetBlendState( pPSO->_blendState.Get(), arrBlendFactor, MathUtil::kMaxUInt32 );
            }
            if ( pPSO->_depthStencilState )
                _pContext->OMSetDepthStencilState( pPSO->_depthStencilState.Get(), pPSO->_stencilRef );
            _pState->_boundNativeGraphicsPSO = _bindings._graphicsPSO;
        }
        flushShaderSlots( RHIBindPoint::Graphics );
        flushRootConstants( RHIBindPoint::Graphics );
        return true;
    }

    template <bool bIndexed, typename TIssue>
    void D3D11RHICommandContext::drawWith( TIssue&& issue )
    {
        if ( bindGraphicsPipelineForDraw() == false )
            return;
        if constexpr ( bIndexed )
        {
            if ( bindIndexBufferForDraw() == false )
                return;
        }
        issue( *_pContext );
    }

    void D3D11RHICommandContext::drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )
    {
        drawWith<false>( [&]( ID3D11DeviceContext& context )
        { context.DrawInstanced( vertexCount, instanceCount, startVertex, startInstance ); } );
    }

    void D3D11RHICommandContext::updateConstantBufferNative( const RHICheckedBufferWrite& write )
    {
        if ( _pContext == nullptr || _pDevice == nullptr )
            return;
        // 크기는 입구가 ByteWidth 안으로 봤다(`IRHICommandContext::updateConstantBuffer`) — WRITE_DISCARD 매핑은 ByteWidth 만 준다.
        const void* const   pData     = write.getData();
        const uint32        size      = write.getSize();
        ID3D11Buffer* const pResource = _pDevice->resolveBuffer( write.getBuffer() );
        if ( pResource == nullptr )
            return;
        // 리스트의 Deferred Context 는 이 리스트만 쓰므로 잠그지 않는다. 프레임 스트림(즉시 컨텍스트)은 다른 스레드의
        // 전송 제출이 같은 컨텍스트를 쓸 수 있어 Map · Unmap 짝을 같은 가드로 묶는다.
        const bool bFrameStream = _pState == &_pDevice->_recordingState;
        if ( bFrameStream == false )
        {
            copyToDynamicBuffer( *_pContext, pResource, pData, size, "ID3D11DeviceContext::Map (deferred constant buffer)" );
            return;
        }
        const D3D11ImmediateContext::scoped_lock context = _pDevice->_immediateContext.lock();
        copyToDynamicBuffer( *context.get(), pResource, pData, size, "ID3D11DeviceContext::Map (constant buffer)" );
    }

    void D3D11RHICommandContext::bindConstantBufferAt( RHIDescriptorIndex index, uint32 slot, RHIBindPoint point )
    {
        const bool                     bBound = index != kInvalidDescriptorIndex;
        const RHIBindlessResourceEntry entry  = bBound ? _pDevice->_bindless.findBuffer( RHIBufferSRVIndex{ index } ) : RHIBindlessResourceEntry{};
        const RHIBufferSlice           source{ entry._buffer, entry._sliceOffset, entry._sliceSize };
        ID3D11Buffer* const            pCb = bBound ? _pDevice->resolveBuffer( source._buffer ) : nullptr;
        if ( bBound && pCb == nullptr )
            _pDevice->getDrawDiagnostics().reportDescriptorNotRegistered( "b", slot, index );
        // 상수 버퍼 페이지의 구간이면 첫 상수 · 상수 수(16 B 단위, 16 의 배수)로 건다(D3D11.1).
        const bool bSlice        = pCb != nullptr && source._size != 0;
        const UINT firstConstant = bSlice ? source._offset / D3D11RHIDevice::kShaderConstantBytes : D3D11RHIDevice::RecordingState::ConstantBufferBindings::kWholeBuffer;
        const UINT constantCount = source._size / D3D11RHIDevice::kShaderConstantBytes;
        if ( point == RHIBindPoint::Compute )
        {
            setConstantBuffer( kCSStage, slot, pCb, firstConstant, constantCount );
            return;
        }
        for ( const uint32 stage : kArrGraphicsStage )
        {
            setConstantBuffer( stage, slot, pCb, firstConstant, constantCount );
        }
    }

    void D3D11RHICommandContext::setConstantBuffer( const uint32 stage, const uint32 slot, ID3D11Buffer* pCb, const UINT firstConstant, const UINT constantCount )
    {
        const bool          bWhole        = firstConstant == D3D11RHIDevice::RecordingState::ConstantBufferBindings::kWholeBuffer;
        const bool          bShadowed     = slot < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
        ID3D11Buffer* const pShadowBuffer = bShadowed ? _pState->_constantBuffers._arrBuffer[stage][slot] : nullptr;
        const bool          bSameBuffer   = bShadowed && pShadowBuffer == pCb && pCb != nullptr;
        if ( bSameBuffer && _pState->_constantBuffers._arrFirstConstant[stage][slot] == firstConstant )
            return;
        if ( bWhole == false && _context1 == nullptr )
            return; // QueryInterface 실패는 만들 때 오류로 남겼다
        // 그림자를 모르면(nullptr) 같은 버퍼일 수 있으니 빈 칸을 먼저 건다.
        const bool          bRebindSameBuffer = bShadowed == false || pShadowBuffer == nullptr || pShadowBuffer == pCb;
        ID3D11Buffer* const pNull             = nullptr;
        const bool          bNullFirst        = bWhole == false && _bNullBeforeOffsetRebind != SW_FALSE && bRebindSameBuffer;
        // 스테이지마다 같은 모양의 호출 한 쌍(전체 · 구간)이라 멤버 함수 포인터 표로 고른다. 줄마다 제 스테이지 번호의 칸에 넣는다.
        struct StageSetter
        {
            void ( STDMETHODCALLTYPE ID3D11DeviceContext::*_setWhole )( UINT, UINT, ID3D11Buffer* const* );
            void ( STDMETHODCALLTYPE ID3D11DeviceContext1::*_setRange )( UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT* );
        };
        static constexpr auto kArrStageSetter = []()
        {
            array<StageSetter, D3D11RHIDevice::RecordingState::ConstantBufferBindings::kStageCount> arrSetter{};
            arrSetter[kVSStage] = StageSetter{ &ID3D11DeviceContext::VSSetConstantBuffers, &ID3D11DeviceContext1::VSSetConstantBuffers1 };
            arrSetter[kPSStage] = StageSetter{ &ID3D11DeviceContext::PSSetConstantBuffers, &ID3D11DeviceContext1::PSSetConstantBuffers1 };
            arrSetter[kCSStage] = StageSetter{ &ID3D11DeviceContext::CSSetConstantBuffers, &ID3D11DeviceContext1::CSSetConstantBuffers1 };
            arrSetter[kHSStage] = StageSetter{ &ID3D11DeviceContext::HSSetConstantBuffers, &ID3D11DeviceContext1::HSSetConstantBuffers1 };
            arrSetter[kDSStage] = StageSetter{ &ID3D11DeviceContext::DSSetConstantBuffers, &ID3D11DeviceContext1::DSSetConstantBuffers1 };
            return arrSetter;
        }();
        const StageSetter& setter = kArrStageSetter[stage];
        if ( bNullFirst )
            ( _pContext->*setter._setWhole )( slot, 1, &pNull );
        if ( bWhole )
            ( _pContext->*setter._setWhole )( slot, 1, &pCb );
        else
            ( _context1.Get()->*setter._setRange )( slot, 1, &pCb, &firstConstant, &constantCount );
        if ( bShadowed )
        {
            _pState->_constantBuffers._arrBuffer[stage][slot]        = pCb;
            _pState->_constantBuffers._arrFirstConstant[stage][slot] = firstConstant;
        }
    }

    ID3D11ShaderResourceView* D3D11RHICommandContext::findBindlessBufferSRV( RHIBufferSRVIndex index ) const
    {
        // 레지스트리는 공유 락으로 읽고(범위 밖이면 핸들 0), SRV 는 버퍼 레코드에서 락 없이 읽는다(핸들 0 은 nullptr).
        return _pDevice->resolveBufferSRV( _pDevice->_bindless.findBuffer( index )._buffer );
    }

    void D3D11RHICommandContext::dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ )
    {
        bindComputePipelineForDispatch();
        _pContext->Dispatch( threadGroupCountX, threadGroupCountY, threadGroupCountZ );
    }

    void D3D11RHICommandContext::setViewportNative( const RHIViewport& viewport )
    {
        const D3D11_VIEWPORT d3dViewport = RHIDxRenderState::toViewport<D3D11_VIEWPORT>( viewport );
        _pContext->RSSetViewports( 1, &d3dViewport );
    }

    void D3D11RHICommandContext::setScissorRectNative( const RHIScissorRect& rect )
    {
        // 래스터라이저 상태가 가위를 늘 켜 둔다(PSO).
        const D3D11_RECT scissor = RHIDxRenderState::toRect( rect );
        _pContext->RSSetScissorRects( 1, &scissor );
    }

    void D3D11RHICommandContext::flushRootConstants( RHIBindPoint point )
    {
        RHIRecordingBindings::RootConstants& constants = _bindings.getRootConstants( point );
        if ( constants.isDirty() == false || _pDevice->ensureRootConstantCb( *_pState, point ) == false )
            return;

        // DX11 에는 루트 상수가 없다. 계약 슬롯 b2 의 작은 상수버퍼로 흉내 낸다. WRITE_DISCARD 라 드로우마다
        // 버퍼가 새로 이름 지어져(rename) 앞 드로우가 읽던 내용과 섞이지 않는다. 버퍼는 기록 스트림 · 바인드 포인트마다
        // 따로다. 전역이면 병렬 기록이 서로의 값을 덮고, 바인드 포인트가 나눠 쓰면 디스패치가 채운 값이 다음 드로우에 보인다.
        ID3D11Buffer* const pCb = _pState->_arrRootConstantCb[static_cast<uint32>( point )].Get();
        if ( copyToDynamicBuffer( *_pContext, pCb, constants._arrDword, sizeof( constants._arrDword ), "ID3D11DeviceContext::Map (root constants)" ) == false )
            return;
        constants.markFlushed();

        // 루트 상수는 계약 슬롯(b SW_SLOT_ROOT_CB_EMULATION, SW_ROOT_CONSTANTS_BEGIN)에 건다.
        // 동적 버퍼의 WRITE_DISCARD 이름 바꾸기는 건 바인딩에 그대로 보이므로 같은 버퍼면 그림자가 다시 걸기를 건너뛴다.
        if ( point == RHIBindPoint::Compute )
        {
            setConstantBuffer( kCSStage, shaderslot::kRootConstantEmulationSlot, pCb, D3D11RHIDevice::RecordingState::ConstantBufferBindings::kWholeBuffer, 0 );
            return;
        }
        for ( const uint32 stage : kArrGraphicsStage )
        {
            setConstantBuffer( stage, shaderslot::kRootConstantEmulationSlot, pCb, D3D11RHIDevice::RecordingState::ConstantBufferBindings::kWholeBuffer, 0 );
        }
    }

    void D3D11RHICommandContext::drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed )
    {
        // D3D11 에는 멀티 드로우도 개수 버퍼도 없다. 커맨드마다 한 번씩 부른다.
        // (개수 버퍼는 GPU 가 정한 개수라 CPU 가 읽을 수 없으므로 커맨드 수를 상한으로 그대로 쓴다.)
        ID3D11Buffer* pArgumentBuffer = _pDevice->resolveBuffer( args.getArgumentBuffer() );
        if ( pArgumentBuffer == nullptr )
            return;
        const auto drawEach = [&]( ID3D11DeviceContext& context )
        {
            const uint32 stride = static_cast<uint32>( bIndexed ? sizeof( RHIDrawIndexedIndirectCommand ) : sizeof( RHIDrawIndirectCommand ) );
            for ( uint32 commandIndex = 0; commandIndex < args.getCommandCount(); ++commandIndex )
            {
                const uint32 offset = args.getArgumentOffset() + commandIndex * stride;
                if ( bIndexed )
                    context.DrawIndexedInstancedIndirect( pArgumentBuffer, offset );
                else
                    context.DrawInstancedIndirect( pArgumentBuffer, offset );
            }
        };
        if ( bIndexed )
            drawWith<true>( drawEach );
        else
            drawWith<false>( drawEach );
    }

    bool D3D11RHICommandContext::bindIndexBufferForDraw()
    {
        return _bindings._geometry.bindIndexBufferForDraw( _pDevice->getDrawDiagnostics(), [this]( const RHIBufferBinding& binding )
        {
            ID3D11Buffer* const pIb = _pDevice->resolveBuffer( binding._buffer );
            if ( pIb == nullptr )
                return false;
            if ( _pState->_geometry.updateIndexBuffer( binding, pIb ) == false )
                return true;
            _pContext->IASetIndexBuffer( pIb, binding.isIndex16Bit() ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, binding._offset );
            return true;
        } );
    }

    void D3D11RHICommandContext::drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance )
    {
        drawWith<true>( [&]( ID3D11DeviceContext& context )
        { context.DrawIndexedInstanced( indexCount, instanceCount, startIndex, baseVertex, startInstance ); } );
    }

    void D3D11RHICommandContext::dispatchIndirectNative( const RHICheckedIndirectArgs& args )
    {
        ID3D11Buffer* pArgumentBuffer = _pDevice->resolveBuffer( args.getArgumentBuffer() );
        if ( pArgumentBuffer == nullptr )
            return;
        bindComputePipelineForDispatch();
        _pContext->DispatchIndirect( pArgumentBuffer, args.getArgumentOffset() );
    }

    void D3D11RHICommandContext::transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count )
    {
        // 읽기 전이는 컨텍스트 전체의 SRV · CS UAV 를 한 번에 떼므로 묶음당 한 번이면 된다(렌더 타깃 전이는 PS SRV 만 보고, 뗀 뒤에는 할 일이 없다).
        bool bUnboundForShaderRead{ false };
        for ( uint32 index = 0; index < count; ++index )
        {
            const RHITextureTransition& transition = pTransition[index];
            switch ( transition._state )
            {
                case RHITextureState::ShaderResource:
                {
                    if ( bUnboundForShaderRead == false )
                    {
                        unbindForShaderRead();
                        bUnboundForShaderRead = true;
                    }
                    break;
                }
                case RHITextureState::RenderTarget:
                {
                    unbindForRenderTarget( transition._texture );
                    break;
                }
                case RHITextureState::UnorderedAccess: // 런타임이 UAV 해저드를 푼다
                case RHITextureState::Count:           // 끝 표식이라 상태가 아니다
                {
                    break;
                }
            }
        }
    }

    void D3D11RHICommandContext::unbindForShaderRead()
    {
        // DX11 은 리소스 상태를 명시적으로 전환하지 않는다. 다만 같은 텍스처가 렌더타깃으로 걸린 채
        // SRV 로도 걸려 있으면 런타임이 조용히 한쪽을 풀어버리므로, 읽기로 넘기기 전에 픽셀 셰이더
        // SRV 슬롯을 비운다. 이 호출은 항상 바인딩 이전에
        // 오므로(FrameGraphExecutor::registerPassTexture) 유효한 바인딩을 지우지 않는다.
        if ( _pContext == nullptr )
            return;

        // 컴퓨트가 RW 로 쓴 텍스처도 같다 — 슬롯에 남겨 두면 픽셀 셰이더가 읽을 때 런타임이 그 SRV 를 비운다. 읽기로 넘기는 지금 RW 슬롯을 비운다. 걸린 채인 칸은 다음 디스패치가 다시 건다.
        RHIShaderSlots& computeSlots = _bindings.getSlots( RHIBindPoint::Compute );
        for ( uint32 slot = shaderslot::kComputeTextureUAV0; slot < shaderslot::kComputeTextureUAV0 + shaderslot::kComputeTextureUAVSlotCount; ++slot )
        {
            computeSlots.markDirty( RHIShaderSlotType::UnorderedAccess, slot );
        }
        ID3D11UnorderedAccessView* arrNullUAV[shaderslot::kComputeTextureUAVSlotCount] = {};
        _pContext->CSSetUnorderedAccessViews( shaderslot::kComputeTextureUAV0, shaderslot::kComputeTextureUAVSlotCount, arrNullUAV, nullptr );

        for ( uint32 slot = shaderslot::kComputeTextureUAV0; slot < shaderslot::kComputeTextureUAV0 + shaderslot::kComputeTextureUAVSlotCount; ++slot )
        {
            _pState->_arrComputeUAVTexture[slot] = nullptr;
        }

        const RHIShaderSlots::Mask boundMask = _pState->_arrSRVMask[static_cast<uint32>( RHIBindPoint::Graphics )]; // 떼면서 비트가 바뀌어 사본을 돈다
        if ( boundMask.any() == false )
            return; // 그래픽스 단계에 건 것이 없다(전이가 이어질 때 되풀이하지 않는다)
        boundMask.forEachSet( [this]( uint32 slot )
        { setShaderResource( RHIBindPoint::Graphics, slot, nullptr, RHITextureHandle{ 0 } ); } );
        _bindings.getSlots( RHIBindPoint::Graphics ).markAllDirty();
    }

    void D3D11RHICommandContext::unbindForRenderTarget( RHITextureHandle texture )
    {
        // D3D11 은 상태를 전이하지 않는다. 대신 첨부가 다른 단계의 읽기 · 쓰기 칸에도 걸려 있으면 OMSetRenderTargets 가 그 칸을 NULL 로 강제한다(해저드 메시지).
        // 어느 단계든 같으므로 그래픽스 · 컴퓨트의 SRV 와 컴퓨트 UAV 를 모두 본다. 백버퍼는 그 칸들에 걸리지 않는다.
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-omsetrendertargets
        if ( _pContext == nullptr || texture == kRHIBackBufferTexture )
            return;
        for ( uint32 pointIndex = 0; pointIndex < RHIRecordingBindings::kBindPointCount; ++pointIndex )
        {
            const RHIBindPoint         point     = static_cast<RHIBindPoint>( pointIndex );
            const RHIShaderSlots::Mask boundMask = _pState->_arrSRVMask[pointIndex]; // 떼면서 비트가 바뀌어 사본을 돈다
            boundMask.forEachSet( [this, point, pointIndex, texture]( uint32 slot )
            {
                if ( _pState->_arrSRVTexture[pointIndex][slot] != texture )
                    return;
                setShaderResource( point, slot, nullptr, RHITextureHandle{ 0 } );
                _bindings.getSlots( point ).markDirty( RHIShaderSlotType::ShaderResource, slot );
            } );
        }
        ID3D11UnorderedAccessView* pNull{ nullptr };
        for ( uint32 slot = 0; slot < RHIShaderSlots::kUnorderedAccessCount; ++slot )
        {
            if ( _pState->_arrComputeUAVTexture[slot] != texture )
                continue;
            _pContext->CSSetUnorderedAccessViews( slot, 1, &pNull, nullptr );
            _pState->_arrComputeUAVTexture[slot] = nullptr;
            _bindings.getSlots( RHIBindPoint::Compute ).markDirty( RHIShaderSlotType::UnorderedAccess, slot );
        }
    }

    ID3DUserDefinedAnnotation* D3D11RHICommandContext::getAnnotation()
    {
        if ( _bAnnotationQueried == false )
        {
            _bAnnotationQueried = SW_TRUE;
            // 주석 인터페이스는 선택이다(디버그 도구가 없으면 없다) — 실패는 "이벤트 마커를 남기지 않는다" 이고 오류가 아니다.
            if ( _pContext != nullptr && FAILED( _pContext->QueryInterface( IID_PPV_ARGS( _annotation.GetAddressOf() ) ) ) )
                _annotation.Reset();
        }
        return _annotation.Get();
    }

    void D3D11RHICommandContext::writeBreadcrumb( uint32 /*markerID*/ )
    {
        // DX11 은 소실 뒤에도 읽을 수 있는 디바이스측 쓰기 수단이 없다(`RHICapabilities::_bGPUBreadcrumbs` 거짓). 소실 보고는 CPU 가 마지막으로 기록한 패스를 싣는다.
    }

    void D3D11RHICommandContext::beginEventMarker( const utf8* pName )
    {
        if ( isRecordable( "beginEventMarker" ) == false )
            return;
        ID3DUserDefinedAnnotation* pAnnotation = getAnnotation();
        if ( pAnnotation != nullptr )
        {
            // 주의: 고정 배열에 `MultiByteToWideChar` 로 옮기지 말 것. 그 API 는 이름이 버퍼보다 길면
            // 0 을 반환하고 널 종단을 보장하지 않으므로, 그대로 `BeginEvent` 에 넘기면 배열 밖까지
            // 읽는다. 길이에 상한이 없는 `StringUtil::utf8ToUTF16` 은 잘라 담을 일도, 다중바이트 시퀀스가
            // 중간에서 끊길 일도 없다. 마커는 그래픽스 디버거가 붙었을 때만 동작하므로(그때만 annotation 이
            // 널이 아니다) 여기서 한 번 할당하는 비용은 캡처 비용에 묻힌다.
            const wstring wideName = StringUtil::utf8ToUTF16( pName );
            pAnnotation->BeginEvent( wideName.c_str() );
        }
    }

    void D3D11RHICommandContext::endEventMarker()
    {
        if ( isRecordable( "endEventMarker" ) == false )
            return;
        ID3DUserDefinedAnnotation* pAnnotation = getAnnotation();
        if ( pAnnotation != nullptr )
            pAnnotation->EndEvent();
    }

} // namespace sw
#endif
