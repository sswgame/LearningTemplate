#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHIDevice.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHIResourcePreset.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIStaticSamplerDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/Windows/ScopedWindowsHandle.h"

    #include "Engine/Base/EnginePlatformHeaders.h"
    #include "Engine/Base/Subsystem/EngineSubsystems.h"
    #include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
    #include "Engine/Rendering/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
    #include "Engine/Rendering/Graphics/RHI/DX/D3DInfoQueueUtil.h"
    #include "Engine/Rendering/Graphics/RHI/DX/DXGIAdapterUtil.h"
    #include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
    #include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
    #include "Engine/System/Config/EngineDefaultAssets.h"

    #include <D3D12MemAlloc.h> // Windows SDK 의 d3d12.h 뒤다(ThirdParty/d3d12-memory-allocator — HEADERS_ALREADY_INCLUDED)

namespace sw
{
    // 정적 한도 표는 d3d12.h 없이 읽혀 숫자로 적었다. SDK 상수와 어긋나면 여기서 멈춘다.
    static_assert( RHIStaticCapabilities::kD3DGroupSharedRegisterCount == D3D12_CS_TGSM_REGISTER_COUNT && RHIStaticCapabilities::kD3DConstantBufferElementCount == D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT &&
                       RHIStaticCapabilities::kD3DResourceSizeMegabytes == D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM &&
                       constant::texture::kMaxDimension2D == D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION && constant::texture::kMaxArrayLayers2D == D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION,
                   "RHIStaticCapabilities::kD3D* 나 constant::texture 가 D3D12 SDK 한도와 다르다" );
    // 큐브 한도는 2D 한도와 SDK 값이 같아 한 식에 이으면 같은 비교 둘이 된다.
    static_assert( constant::texture::kMaxDimension2D == D3D12_REQ_TEXTURECUBE_DIMENSION, "constant::texture::kMaxDimension2D 가 D3D12 큐브 텍스처 한도와 다르다" );
    static_assert( constant::texture::kMaxDimension3D == D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION, "constant::texture::kMaxDimension3D 가 D3D12 3D 텍스처 한도와 다르다" );

    namespace
    {
        /// @brief 자원의 사적 데이터 열쇠 — 자기 메모리(D3D12MA 할당). 자원이 사라질 때 D3D12 가 놓아 구간이 돌아간다.
        struct __declspec( uuid( "8f5b3d1e-2c47-4e0a-9b61-5d0e7a93441c" ) ) D3D12OwnAllocationKey;
        /// @brief 자원의 사적 데이터 열쇠 — 놓인 힙(트랜지언트 힙의 할당). 힙 핸들을 먼저 놓아도 이 자원이 사라질 때까지 메모리가 남는다.
        struct __declspec( uuid( "3a70c9d4-91ef-4b52-a80d-16c352be7f08" ) ) D3D12PlacedHeapKey;

        struct D3D12RHIDeviceInternal
        {
            static constexpr uint32 kNameLength = 17; ///< 16 진 16 자리와 끝 0

            // D3D12MA 의 CPU 쪽 관리 메모리를 엔진 할당기로 돌리는 콜백 둘이다(`D3D12MA::ALLOCATION_CALLBACKS`).
            static void* allocateMemory( size_t size, size_t alignment, void* /*pPrivateData*/ ) { return Memory::allocateAligned( size, alignment ); }
            static void  freeMemory( void* pBlock, void* /*pPrivateData*/ ) { Memory::free( pBlock ); }

            static void appendShader( Hasher& inoutHasher, const D3D12_SHADER_BYTECODE& code )
            {
                inoutHasher.add( static_cast<uint64>( code.BytecodeLength ) ).add( static_cast<const uint8*>( code.pShaderBytecode ), code.BytecodeLength );
            }

            static void appendStencil( Hasher& inoutHasher, const D3D12_DEPTH_STENCILOP_DESC& face )
            {
                for ( const uint32 word : { static_cast<uint32>( face.StencilFailOp ), static_cast<uint32>( face.StencilDepthFailOp ), static_cast<uint32>( face.StencilPassOp ), static_cast<uint32>( face.StencilFunc ) } )
                {
                    inoutHasher.add( word );
                }
            }

            /** @brief 그래픽스 파이프라인의 이름 해시입니다 — 포인터가 가리키는 내용과 값을 넣고 포인터는 넣지 않는다. 해시가 겹쳐도 라이브러리가 서술을 견줘 거절하므로(E_INVALIDARG) 다른 파이프라인이 나오지 않는다. */
            static uint64 computeHash( const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64 rootSignatureHash )
            {
                Hasher hasher;
                hasher.add( rootSignatureHash );
                for ( const D3D12_SHADER_BYTECODE* pCode : { &desc.VS, &desc.PS, &desc.DS, &desc.HS, &desc.GS } )
                {
                    appendShader( hasher, *pCode );
                }
                // 원소 수와 시맨틱 이름 길이를 넣어 이웃 원소와 경계가 섞이지 않게 한다("TEXCOORD" + "1…" 과 "TEXCOORD1" + "…" 이 갈린다).
                hasher.add( static_cast<uint32>( desc.InputLayout.NumElements ) );
                for ( UINT elementIndex = 0; elementIndex < desc.InputLayout.NumElements; ++elementIndex )
                {
                    const D3D12_INPUT_ELEMENT_DESC& element = desc.InputLayout.pInputElementDescs[elementIndex];
                    hasher.add( string_view( element.SemanticName ), TextCase::Exact );
                    for ( const uint32 word : { element.SemanticIndex, static_cast<uint32>( element.Format ), element.InputSlot, element.AlignedByteOffset,
                                                static_cast<uint32>( element.InputSlotClass ), element.InstanceDataStepRate } )
                    {
                        hasher.add( word );
                    }
                }
                // 블렌드 · 깊이 서술은 채움 바이트가 있어 칸마다 넣는다(채움이 다르면 같은 파이프라인이 다른 이름이 된다).
                hasher.add( desc.BlendState.AlphaToCoverageEnable ).add( desc.BlendState.IndependentBlendEnable );
                for ( const D3D12_RENDER_TARGET_BLEND_DESC& target : desc.BlendState.RenderTarget )
                {
                    for ( const uint32 word : { static_cast<uint32>( target.BlendEnable ), static_cast<uint32>( target.LogicOpEnable ), static_cast<uint32>( target.SrcBlend ), static_cast<uint32>( target.DestBlend ),
                                                static_cast<uint32>( target.BlendOp ), static_cast<uint32>( target.SrcBlendAlpha ), static_cast<uint32>( target.DestBlendAlpha ), static_cast<uint32>( target.BlendOpAlpha ),
                                                static_cast<uint32>( target.LogicOp ), static_cast<uint32>( target.RenderTargetWriteMask ) } )
                    {
                        hasher.add( word );
                    }
                }
                const D3D12_DEPTH_STENCIL_DESC& depth = desc.DepthStencilState;
                for ( const uint32 word : { static_cast<uint32>( depth.DepthEnable ), static_cast<uint32>( depth.DepthWriteMask ), static_cast<uint32>( depth.DepthFunc ), static_cast<uint32>( depth.StencilEnable ),
                                            static_cast<uint32>( depth.StencilReadMask ), static_cast<uint32>( depth.StencilWriteMask ) } )
                {
                    hasher.add( word );
                }
                appendStencil( hasher, depth.FrontFace );
                appendStencil( hasher, depth.BackFace );
                // 래스터 서술은 4 바이트 칸만이라 채움이 없다.
                hasher.add( reinterpret_cast<const uint8*>( &desc.RasterizerState ), sizeof( desc.RasterizerState ) );
                hasher.add( desc.SampleMask ).add( desc.PrimitiveTopologyType ).add( desc.NumRenderTargets );
                for ( const DXGI_FORMAT format : desc.RTVFormats )
                {
                    hasher.add( format );
                }
                return hasher.add( desc.DSVFormat ).add( desc.SampleDesc.Count ).add( desc.SampleDesc.Quality ).finish();
            }

            static void makeName( uint64 hash, utf16 ( &outName )[kNameLength] )
            {
                (void)swprintf_s( outName, L"%016llx", hash );
            }

            /**
             * @brief 라이브러리에서 @p pName 으로 꺼내고(@p load), 없으면 새로 만들어(@p create) 라이브러리에 넣습니다. 그래픽스 · 컴퓨트가 같이 쓴다.
             * @details 꺼내기만 락 안이다. 같은 이름을 다른 스레드가 먼저 넣었으면 StorePipeline 이 E_INVALIDARG 인데 같은 파이프라인이라 버린다.
             */
            template <class LoadFunction, class CreateFunction>
            static HRESULT loadOrCreate( ID3D12PipelineLibrary& library, mutex& libraryMutex, const utf16* pName, Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO, LoadFunction&& load, CreateFunction&& create )
            {
                {
                    scoped_lock<mutex> lock{ libraryMutex };
                    if ( SUCCEEDED( load( pName, outPSO.GetAddressOf() ) ) )
                        return S_OK;
                }
                const HRESULT hr = create( outPSO.ReleaseAndGetAddressOf() );
                if ( SUCCEEDED( hr ) )
                    (void)library.StorePipeline( pName, outPSO.Get() );
                return hr;
            }
        };
    } // namespace

    D3D12RHIDevice::D3D12RHIDevice( uint32 deviceGeneration )
        : IRHIDevice{ deviceGeneration }
        , _device{ nullptr }
        , _allocator{ nullptr }
        , _commandQueue{ nullptr }
        , _asyncComputeQueue{}
        , _rtvHeap{ nullptr }
        , _cbvHeap{ nullptr }
        , _offlineViewHeap{ nullptr }
        , _rootSignature{ nullptr }
        , _pipelineLibrary{}
        , _drawCommandSignature{ nullptr }
        , _drawIndexedCommandSignature{ nullptr }
        , _dispatchCommandSignature{ nullptr }
        , _arrCommandAllocator{}
        , _commandList{ nullptr }
        , _pActiveFrameList{ nullptr }
        , _commandListPoolMutex{}
        , _listFreeCmdListEntry{}
        , _listFreeComputeCmdListEntry{}
        , _onlineBlockPool{}
        , _timestampFrequency{ 0 }
        , _computeClockOffsetTick{ 0 }
        , _computeClockAgeFrames{ 0 }
        , _gpuBuffers{ _frameFenceRing }
        , _gpuTextures{ _frameFenceRing }
        , _offscreenViewHeap{}
        , _constantBufferMirror{}
        , _pipelineStates{ _frameFenceRing }
        , _swapChain{}
        , _bValidationLayer{ SW_FALSE }
        , _bDRED{ SW_FALSE }
        , _bWaveOperations{ SW_FALSE }
        , _bVertexPipelineShaderWrites{ SW_FALSE }
        , _reservedPassFlags{ 0 }
        , _bDeviceRemovedLogged{ SW_FALSE }
        , _bComputeTimestampComparable{ SW_FALSE }
        , _commandListEntryCreated{ 0 }
        , _arrBreadcrumb{}
        , _validationMessageCount{ 0 }
        , _validationCallbackCookie{ 0 }
        , _frameStreamState{}
        , _bindlessIndexAllocator{ kBindlessDescriptorCapacity, kNullTextureBindlessIndex + 1 }
        , _bindless{ _bindlessIndexAllocator }
        , _arrBindlessReadSlot{ makeFixedCountArray<RHIBindlessReadSlot, kBindlessDescriptorCapacity>() }
        , _rtvDescriptorSize{ 0 }
        , _cbvDescriptorSize{ 0 }
        , _fence{ nullptr }
        , _idleFence{ nullptr }
        , _idleFenceValue{ 0 }
        , _transferQueue{ _transferSerials }
        , _uploadRing{}
        , _readbackRing{}
        , _readbackTable{}
        , _frameStreamContext{ nullptr }
    {
    }

    D3D12RHIDevice::~D3D12RHIDevice()
    {
        shutdown();
    }

    void* D3D12RHIDevice::getNativeTexturePointer( RHITextureHandle texture ) const
    {
        return resolveTexture( texture );
    }

    // ------------------------------------------------------------------------------
    // 리소스 조회 · 디스크립터 힙 · 온라인 블록 (D3D12RHIDevice 와 컨텍스트가 쓴다)
    // ------------------------------------------------------------------------------

    ID3D12Resource* D3D12RHIDevice::resolveBuffer( RHIBufferHandle handle ) const
    {
        const BufferRecord* const pRecord = _gpuBuffers.find( handle );
        return pRecord != nullptr ? pRecord->_resource.Get() : nullptr;
    }

    ID3D12Resource* D3D12RHIDevice::resolveTexture( RHITextureHandle handle ) const
    {
        const TextureRecord* const pRecord = _gpuTextures.find( handle );
        return pRecord != nullptr ? pRecord->_resource.Get() : nullptr;
    }

    static_assert( RHITrackedSubresourceState<D3D12_RESOURCE_STATES>::kWholeResource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, "the whole-resource index must be the D3D12 all-subresources value" );

    void D3D12RHIDevice::recordTemporaryStateTransition( ID3D12GraphicsCommandList* pList, RHITextureHandle texture, ID3D12Resource* pResource, D3D12_RESOURCE_STATES detourState,
                                                         bool bLeave )
    {
        // 전송 리스트의 복사는 추적 상태에서 잠시 @p detourState 로 갔다가 같은 상태로 돌아온다 — 추적 값은 바꾸지 않는다. 서브리소스마다 상태가 갈라졌으면
        // 서브리소스마다 배리어를 낸다. 추적하지 않는 텍스처는 COMMON 에서 출발한다.
        // 복사 큐 리스트에는 배리어를 내지 않는다. 복사 큐는 COMMON 에서 시작한 리소스만 받고(shouldUploadOnCopyQueue 가 보장), 복사가 COPY_DEST · COPY_SOURCE 로
        // 암시적 승격하며, ExecuteCommandLists 가 끝나면 COMMON 으로 감쇠한다. COPY_DEST 로 바꾸는 배리어는 디버그 레이어가 오류로 본다(enhanced barriers 의 복사 큐는
        // COMMON 레이아웃만 쓴다). https://learn.microsoft.com/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#implicit-state-transitions
        if ( pList->GetType() == D3D12_COMMAND_LIST_TYPE_COPY )
            return;
        const auto emit = [pList, pResource, detourState, bLeave]( uint32 subresource, D3D12_RESOURCE_STATES tracked )
        {
            if ( tracked == detourState )
                return;
            // kWholeResource 는 D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES 와 같은 값이다
            const D3D12_RESOURCE_BARRIER barrier = D3D12RHIResourcePreset::makeTransitionBarrier( pResource, bLeave ? tracked : detourState, bLeave ? detourState : tracked, subresource );
            pList->ResourceBarrier( 1, &barrier );
        };
        const TextureRecord* const pRecord = _gpuTextures.find( texture );
        if ( pRecord == nullptr )
        {
            emit( D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON );
            return;
        }
        pRecord->_state.forEachState( emit );
    }

    bool D3D12RHIDevice::tryGetOffscreenTargetView( RHITextureHandle texture, uint32 slice, uint32 mip, OffscreenTargetView& outView )
    {
        const TextureRecord* const pTextureRecord = _gpuTextures.find( texture );
        if ( pTextureRecord == nullptr )
            return false;

        const OffscreenTextureRecord& record = pTextureRecord->_offscreen;
        outView                              = OffscreenTargetView{};
        outView._format                      = record._format;
        outView._bHasRTV                     = record._bHasRTV;
        outView._bHasDSV                     = record._bHasDSV;
        outView._extent                      = RHIPhysicalExtent{ MathUtil::getMipExtent( record._info._width, mip ), MathUtil::getMipExtent( record._info._height, mip ) };
        if ( slice >= record._info._arraySize || mip >= record._info._mipLevels )
            return true;

        // (밉 0, 면 0) 은 레코드의 첫 뷰, 나머지는 추가 칸 `mip * 면 수 + slice - 1` 이다.
        const uint32 viewIndex  = RHISubresourceRange::getViewIndex( mip, slice, record._info._arraySize );
        const size_t extraIndex = static_cast<size_t>( viewIndex ) - 1u;
        if ( record._bHasRTV != SW_FALSE )
        {
            if ( viewIndex == 0 )
                outView._rtvHandle = record._rtvHandle;
            else if ( extraIndex < record._listExtraRTVHandle.size() )
                outView._rtvHandle = record._listExtraRTVHandle[extraIndex];
        }
        if ( record._bHasDSV != SW_FALSE )
        {
            if ( viewIndex == 0 )
                outView._dsvHandle = record._dsvHandle;
            else if ( extraIndex < record._listExtraDSVHandle.size() )
                outView._dsvHandle = record._listExtraDSVHandle[extraIndex];
        }
        outView._bSliceInRange = ( outView._rtvHandle.ptr != 0 || outView._dsvHandle.ptr != 0 ) ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool D3D12RHIDevice::OffscreenViewHeap::ViewPageList::allocate( ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE heapType, uint32& outSlot, D3D12_CPU_DESCRIPTOR_HANDLE& outHandle )
    {
        uint32 slot{ 0 };
        if ( _freeSlot.tryPop( slot ) == false )
        {
            slot = _nextSlot;
            if ( slot / kPageSize >= _listPage.size() )
            {
                D3D12_DESCRIPTOR_HEAP_DESC pageDesc{};
                pageDesc.NumDescriptors = kPageSize;
                pageDesc.Type           = heapType;
                pageDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
                Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> page;
                if ( D3DInfoQueueUtil::isHrSuccess( device.CreateDescriptorHeap( &pageDesc, IID_PPV_ARGS( page.GetAddressOf() ) ), "CreateDescriptorHeap (offscreen view page)" ) == false )
                    return false;
                _listPage.push_back( std::move( page ) );
            }
            ++_nextSlot;
        }
        outSlot   = slot;
        outHandle = _listPage[slot / kPageSize]->GetCPUDescriptorHandleForHeapStart();
        outHandle.ptr += static_cast<SIZE_T>( slot % kPageSize ) * device.GetDescriptorHandleIncrementSize( heapType );
        return true;
    }

    void D3D12RHIDevice::OffscreenViewHeap::releaseViews( const OffscreenTextureRecord& record )
    {
        scoped_lock<mutex> lock{ _mutex };
        releaseViewsLocked( record );
    }

    void D3D12RHIDevice::OffscreenViewHeap::releaseViewsLocked( const OffscreenTextureRecord& record )
    {
        if ( record._bHasRTV != SW_FALSE )
            _rtv._freeSlot.push( record._rtvIndex );
        if ( record._bHasDSV != SW_FALSE )
            _dsv._freeSlot.push( record._dsvIndex );
        for ( const uint32 rtvSlot : record._listExtraRTVIndex )
        {
            _rtv._freeSlot.push( rtvSlot );
        }
        for ( const uint32 dsvSlot : record._listExtraDSVIndex )
        {
            _dsv._freeSlot.push( dsvSlot );
        }
    }

    void D3D12RHIDevice::OffscreenViewHeap::shutdown()
    {
        scoped_lock<mutex> lock{ _mutex };
        _rtv = ViewPageList{};
        _dsv = ViewPageList{};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE D3D12RHIDevice::offlineDescriptorAt( uint32 index ) const
    {
        D3D12_CPU_DESCRIPTOR_HANDLE handle{};
        if ( _offlineViewHeap == nullptr || index >= kOfflineDescriptorCount )
            return handle;
        handle = _offlineViewHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>( index ) * _cbvDescriptorSize;
        return handle;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE D3D12RHIDevice::shaderVisibleCPUAt( uint32 index ) const
    {
        D3D12_CPU_DESCRIPTOR_HANDLE handle{};
        if ( _cbvHeap == nullptr || index >= kShaderVisibleHeapDescriptorCount )
            return handle;
        handle = _cbvHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>( index ) * _cbvDescriptorSize;
        return handle;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE D3D12RHIDevice::shaderVisibleGPUAt( uint32 index ) const
    {
        D3D12_GPU_DESCRIPTOR_HANDLE handle{};
        if ( _cbvHeap == nullptr || index >= kShaderVisibleHeapDescriptorCount )
            return handle;
        handle = _cbvHeap->GetGPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<UINT64>( index ) * _cbvDescriptorSize;
        return handle;
    }

    void D3D12RHIDevice::copyBindlessDescriptorToRingSlot( uint32 slot, RHIDescriptorIndex index )
    {
        const bool bCannotCopy = _cbvHeap == nullptr || _offlineViewHeap == nullptr || index >= kBindlessDescriptorCapacity;
        if ( bCannotCopy )
            return;
        _device->CopyDescriptorsSimple( 1, shaderVisibleCPUAt( getBindlessRingBase( slot ) + index ), offlineDescriptorAt( index ), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV );
    }

    void D3D12RHIDevice::copyBindlessDescriptorToAllRingSlots( RHIDescriptorIndex index )
    {
        // 슬롯 0 은 등록이 같은 칸(힙 시작 구간)에 이미 만들었다 — 나머지 사본만 채운다.
        for ( uint32 slot = 1; slot < kBindlessRingCopyCount; ++slot )
        {
            copyBindlessDescriptorToRingSlot( slot, index );
        }
    }

    void D3D12RHIDevice::flushBindlessRingSlot()
    {
        // 미러를 비우므로 배타 락이다(rebind 가 같은 락 아래에서 예약한다). 죽은 번호(그 사이 해제)는 건너뛴다 — 번호는 펜스 뒤에야 다시 나간다.
        const ScopedDeferredLog       deferredLog;
        unique_lock<RHIBindlessMutex> registryLock{ _bindless._mutex };
        const uint32                  slot = _frameFenceRing.getRecordingSlot();
        _bindlessRingMirror.flushSlot( slot, [this, slot]( RHIDescriptorIndex index )
        {
            if ( _bindless._texture.isLive( index ) ) // 예약된 다시 쓰기는 텍스처 다시 묶기뿐이다
            {
                copyBindlessDescriptorToRingSlot( slot, index );
                SW_PROFILE_COUNT( "RT.Bindless.mirrorWrites", 1 );
            }
        } );
    }

    uint32 D3D12RHIDevice::allocateOnlineBlock()
    {
        return _onlineBlockPool.allocate( *_fence.Get() );
    }

    void D3D12RHIDevice::freeOnlineBlocksDeferred( RecordingState& state )
    {
        state._onlineCursor = 0;
        state._onlineEnd    = 0;
        if ( state._listOnlineBlock.empty() == false )
            _onlineBlockPool.freeDeferred( state._listOnlineBlock, _frameFenceRing.getRecordingSerial() ); // GPU 가 이 리스트의 테이블을 아직 읽는 중이다
    }

    void D3D12RHIDevice::OnlineBlockPool::initialize()
    {
        scoped_lock<mutex> lock{ _mutex };
        _freeBlock.clear();
        _listPendingRecycle.clear();
        for ( uint32 block = kOnlineBlockCount; block > 0; --block )
        {
            _freeBlock.push( block - 1 );
        }
        _bExhaustedLogged = SW_FALSE;
    }

    void D3D12RHIDevice::OnlineBlockPool::shutdown()
    {
        scoped_lock<mutex> lock{ _mutex };
        _freeBlock.clear();
        _listPendingRecycle.clear();
    }

    uint32 D3D12RHIDevice::OnlineBlockPool::allocate( ID3D12Fence& fence )
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        // 프레임 끝까지 기다리지 않고 펜스가 지난 묶음을 먼저 거둔다 — 한 프레임에 리스트가 많으면(미리보기 씬 · 컴퓨트) 블록 수보다 리스트가 많다.
        if ( _freeBlock.empty() )
            recycleCompletedLocked( fence.GetCompletedValue() );
        if ( _freeBlock.empty() )
        {
            if ( _bExhaustedLogged == SW_FALSE )
            {
                _bExhaustedLogged = SW_TRUE;
                // 실제 동작은 건너뛰기다 — flushBindings 가 false 를 받아 드로우 · 디스패치를 내지 않는다(앞 테이블로 그리지 않는다).
                SW_LOG_ERROR_ID( "D3D12.OutOnlineDescriptorBlocks", "Out of online descriptor blocks (%#x%#) - draws and dispatches that need a new slot table are skipped.",
                                 kOnlineBlockCount, kOnlineBlockDescriptorCount );
            }
            return UINT32_MAX;
        }
        uint32 block{ 0 };
        (void)_freeBlock.tryPop( block ); // 위에서 비지 않았음을 봤다
        return block;
    }

    void D3D12RHIDevice::OnlineBlockPool::freeDeferred( vector<uint32>& inoutListBlock, uint64 fenceValue )
    {
        // 벡터를 복사하지 않고 통째로 묶음에 옮긴다. 상태는 풀에서 온 빈 벡터를 받아 다음 기록에 그대로 쓴다.
        scoped_lock<mutex> lock{ _mutex };
        RecycleBatch       batch{};
        batch._fence = fenceValue;
        if ( _listEmptyList.empty() == false )
        {
            batch._listBlock.swap( _listEmptyList.back() );
            _listEmptyList.pop_back();
        }
        batch._listBlock.swap( inoutListBlock );
        _listPendingRecycle.push_back( std::move( batch ) );
    }

    void D3D12RHIDevice::OnlineBlockPool::recycleCompleted( uint64 completedFence )
    {
        scoped_lock<mutex> lock{ _mutex };
        recycleCompletedLocked( completedFence );
    }

    void D3D12RHIDevice::OnlineBlockPool::recycleCompletedLocked( uint64 completedFence )
    {
        for ( size_t index = 0; index < _listPendingRecycle.size(); )
        {
            RecycleBatch& batch = _listPendingRecycle[index];
            if ( batch._fence > completedFence )
            {
                ++index;
                continue;
            }
            for ( const uint32 block : batch._listBlock )
            {
                _freeBlock.push( block );
            }
            batch._listBlock.clear();
            _listEmptyList.push_back( std::move( batch._listBlock ) );
            VectorUtil::removeAtSwap( _listPendingRecycle, index );
        }
    }

    RHIBufferHandle D3D12RHIDevice::storeBuffer( Microsoft::WRL::ComPtr<ID3D12Resource> buffer )
    {
        if ( buffer == nullptr )
            return nullptr;
    #if defined( SW_DO_CHECKS )
        ID3D12Resource* pNamed = buffer.Get();
    #endif
        BufferRecord record{};
        record._resource             = std::move( buffer );
        const RHIBufferHandle handle = _gpuBuffers.insert( std::move( record ) );
    #if defined( SW_DO_CHECKS )
        nameResourceForDiagnostics( pNamed, L"Buffer", handle.getPacked() );
    #endif
        return handle;
    }

    uint64 D3D12RHIDevice::computeAllocationBytes( ID3D12Resource* pResource ) const
    {
        if ( pResource == nullptr || _device == nullptr )
            return kRHIMemoryUnknownBytes;
        const D3D12_RESOURCE_DESC            desc = pResource->GetDesc();
        const D3D12_RESOURCE_ALLOCATION_INFO info = _device->GetResourceAllocationInfo( 0, 1, &desc );
        // 서술이 잘못됐으면 SizeInBytes 가 UINT64_MAX 다. 지어내지 않고 "크기 모름" 으로 센다.
        return info.SizeInBytes == UINT64_MAX ? kRHIMemoryUnknownBytes : static_cast<uint64>( info.SizeInBytes );
    }

    bool D3D12RHIDevice::createAllocator( IDXGIAdapter* pAdapter )
    {
        D3D12MA::ALLOCATOR_DESC allocatorDesc{};
        // 32 KB 이하 버퍼도 블록에 놓는다. 기본값은 작은 버퍼를 커밋 자원으로 만들어 버퍼마다 새 힙을 할당한다 — 버퍼 하나에 0.2~0.3 ms 라 렌더러 하나를 세우는 프레임(힙 45~50 개)이 길게 섰다.
        // 맞바꿈: 버퍼 하나가 블록에서 64 KB 자리를 쓴다(Tight Alignment 가 없는 장치). 큰 버퍼 · Vulkan 과 같은 길이다.
        // 출처: https://gpuopen-librariesandsdks.github.io/D3D12MemoryAllocator/html/optimal_allocation.html (committed vs placed · small buffers)
        allocatorDesc.Flags    = static_cast<D3D12MA::ALLOCATOR_FLAGS>( D3D12MA_RECOMMENDED_ALLOCATOR_FLAGS | D3D12MA::ALLOCATOR_FLAG_DONT_PREFER_SMALL_BUFFERS_COMMITTED ); // 새 블록을 0 으로 채우지 않는다 — 나눠 준 구간은 어차피 앞 자원의 바이트다(만든 쪽이 첫 쓰기를 한다, Vulkan 과 같다)
        allocatorDesc.pDevice  = _device.Get();
        allocatorDesc.pAdapter = pAdapter;
        // 출처: https://gpuopen-librariesandsdks.github.io/D3D12MemoryAllocator/html/struct_d3_d12_m_a_1_1_a_l_l_o_c_a_t_i_o_n___c_a_l_l_b_a_c_k_s.html
        const D3D12MA::ALLOCATION_CALLBACKS allocationCallbacks{ &D3D12RHIDeviceInternal::allocateMemory, &D3D12RHIDeviceInternal::freeMemory, nullptr };
        allocatorDesc.pAllocationCallbacks = &allocationCallbacks;
        return D3DInfoQueueUtil::isHrSuccess( D3D12MA::CreateAllocator( &allocatorDesc, _allocator.ReleaseAndGetAddressOf() ), "D3D12MA::CreateAllocator" );
    }

    void D3D12RHIDevice::releaseAllocator()
    {
        if ( _allocator == nullptr )
            return;
        D3D12MA::TotalStatistics statistics{};
        _allocator->CalculateStatistics( &statistics );
        if ( statistics.Total.Stats.AllocationCount == 0 )
        {
            _allocator.Reset();
            return;
        }
        WCHAR* pStats{ nullptr };
        _allocator->BuildStatsString( &pStats, TRUE );
        const string stats = StringUtil::utf16ToUTF8( pStats );
        _allocator->FreeStatsString( pStats );
        RHIMemoryTracker::reportAllocatorLeaks( getBackendName(), statistics.Total.Stats.AllocationCount, stats.c_str() );
        (void)_allocator.Detach(); // 남은 자원이 나중에 놓일 때 부서진 할당기를 만지지 않게 할당기를 놓지 않는다(위에서 오류로 알렸다)
    }

    bool D3D12RHIDevice::createResource( D3D12_HEAP_TYPE heapType, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES initialState, const D3D12_CLEAR_VALUE* pClearValue, const utf16* pName,
                                         Microsoft::WRL::ComPtr<ID3D12Resource>& outResource )
    {
        outResource.Reset();
        if ( _allocator == nullptr )
            return false;
        D3D12MA::ALLOCATION_DESC allocationDesc{};
        allocationDesc.HeapType = heapType;
        // 렌더 타깃 · 깊이는 커밋 자원이다 — 놓인(placed) 렌더 타깃은 첫 사용이 Clear · Discard · Copy 여야 하는데 트랜지언트 풀 밖의 첨부(히스토리 · 캡처)는 그 약속이 없다.
        // https://gpuopen-librariesandsdks.github.io/D3D12MemoryAllocator/html/optimal_allocation.html (committed vs placed)
        if ( ( desc.Flags & ( D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL ) ) != 0 )
            allocationDesc.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;

        Microsoft::WRL::ComPtr<D3D12MA::Allocation> allocation;
        if ( D3DInfoQueueUtil::isHrSuccess( _allocator->CreateResource( &allocationDesc, &desc, initialState, pClearValue, allocation.GetAddressOf(), IID_PPV_ARGS( outResource.GetAddressOf() ) ),
                                            "D3D12MA::Allocator::CreateResource" ) == false )
        {
            outResource.Reset();
            return false;
        }
        allocation->SetName( pName );
        // 할당은 자원을 들고 태어난다 — 거꾸로 자원이 할당을 들게 하고 할당의 참조를 끊는다(서로 들면 둘 다 사라지지 않는다).
        if ( D3DInfoQueueUtil::isHrSuccess( outResource->SetPrivateDataInterface( __uuidof( D3D12OwnAllocationKey ), allocation.Get() ), "SetPrivateDataInterface (allocation owner)" ) == false )
        {
            outResource.Reset();
            return false;
        }
        allocation->SetResource( nullptr );
        return true;
    }

    bool D3D12RHIDevice::createAliasingResource( D3D12MA::Allocation* pHeap, uint64 offsetBytes, const D3D12_RESOURCE_DESC& desc, const D3D12_CLEAR_VALUE* pClearValue,
                                                 Microsoft::WRL::ComPtr<ID3D12Resource>& outResource )
    {
        outResource.Reset();
        if ( _allocator == nullptr || pHeap == nullptr )
            return false;
        if ( D3DInfoQueueUtil::isHrSuccess( _allocator->CreateAliasingResource( pHeap, offsetBytes, &desc, D3D12_RESOURCE_STATE_COMMON, pClearValue, IID_PPV_ARGS( outResource.GetAddressOf() ) ),
                                            "D3D12MA::Allocator::CreateAliasingResource" ) == false )
        {
            outResource.Reset();
            return false;
        }
        if ( D3DInfoQueueUtil::isHrSuccess( outResource->SetPrivateDataInterface( __uuidof( D3D12PlacedHeapKey ), pHeap ), "SetPrivateDataInterface (heap owner)" ) == false )
        {
            outResource.Reset();
            return false;
        }
        return true;
    }

    void D3D12RHIDevice::setResourceName( ID3D12Resource* pResource, const utf16* pName )
    {
        pResource->SetName( pName );
        Microsoft::WRL::ComPtr<IUnknown> owner;
        UINT                             byteCount = sizeof( IUnknown* );
        if ( SUCCEEDED( pResource->GetPrivateData( __uuidof( D3D12OwnAllocationKey ), &byteCount, static_cast<void*>( owner.GetAddressOf() ) ) ) && owner != nullptr )
            static_cast<D3D12MA::Allocation*>( owner.Get() )->SetName( pName );
    }

    bool D3D12RHIDevice::createMappedUploadBuffer( uint64 sizeBytes, const utf16* pName, Microsoft::WRL::ComPtr<ID3D12Resource>& outBuffer, void*& pOutMapped )
    {
        pOutMapped = nullptr;
        if ( createResource( D3D12_HEAP_TYPE_UPLOAD, D3D12RHIResourcePreset::makeBufferDesc( sizeBytes ), D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, pName, outBuffer ) == false )
            return false;

        if ( D3DInfoQueueUtil::isHrSuccess( outBuffer->Map( 0, nullptr, &pOutMapped ), "ID3D12Resource::Map (mapped upload buffer)" ) == false || pOutMapped == nullptr )
        {
            pOutMapped = nullptr;
            outBuffer.Reset();
            return false;
        }
        return true;
    }

    bool D3D12RHIDevice::createMappedReadbackBuffer( uint64 sizeBytes, const utf16* pName, Microsoft::WRL::ComPtr<ID3D12Resource>& outBuffer, void*& pOutMapped )
    {
        pOutMapped = nullptr;
        if ( createResource( D3D12_HEAP_TYPE_READBACK, D3D12RHIResourcePreset::makeBufferDesc( sizeBytes ), D3D12_RESOURCE_STATE_COPY_DEST, nullptr, pName, outBuffer ) == false )
            return false;

        // CPU 접근 힙은 영속 매핑할 수 있다(ID3D12Resource::Map 비고 — https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12resource-map). 가져가기가 읽기 범위로 다시 Map 해 CPU 캐시를 무효화한다.
        const D3D12_RANGE noRead{ 0, 0 };
        if ( D3DInfoQueueUtil::isHrSuccess( outBuffer->Map( 0, &noRead, &pOutMapped ), "ID3D12Resource::Map (mapped readback buffer)" ) == false || pOutMapped == nullptr )
        {
            pOutMapped = nullptr;
            outBuffer.Reset();
            return false;
        }
        return true;
    }

    RHITextureHandle D3D12RHIDevice::storeTexture( Microsoft::WRL::ComPtr<ID3D12Resource> texture )
    {
        if ( texture == nullptr )
            return nullptr;
    #if defined( SW_DO_CHECKS )
        ID3D12Resource* pNamed = texture.Get();
    #endif
        TextureRecord record{};
        record._resource              = std::move( texture );
        const RHITextureHandle handle = _gpuTextures.insert( std::move( record ) );
    #if defined( SW_DO_CHECKS )
        nameResourceForDiagnostics( pNamed, L"Texture", handle.getPacked() );
    #endif
        return handle;
    }

    #if defined( SW_DO_CHECKS )
    void D3D12RHIDevice::nameResourceForDiagnostics( ID3D12Resource* pResource, const utf16* pType, uint64 handle )
    {
        if ( pResource == nullptr || pType == nullptr )
            return;
        // DRED 페이지 폴트 출력(flushDebugMessages)은 폴트 주소를 덮는 할당을 이 이름으로 보여 준다. 이름이 없으면 "unnamed" 뿐이다.
        // 핸들 번호를 넣어 RHI 로그(핸들로 적는다)와 맞춰 볼 수 있게 한다. 크기 · 포맷은 같은 종류의 여러 할당을 가린다.
        const D3D12_RESOURCE_DESC desc = pResource->GetDesc();
        utf16                     arrName[constant::buffer::kMax128]{};
        (void)swprintf_s( arrName, L"SW %ls %llu (%llux%u fmt %u)", pType, handle, static_cast<uint64>( desc.Width ),
                          static_cast<uint32>( desc.Height ), static_cast<uint32>( desc.Format ) );
        setResourceName( pResource, arrName );
    }
    #endif

    void CALLBACK D3D12RHIDevice::onValidationMessage( D3D12_MESSAGE_CATEGORY /*category*/, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                                       LPCSTR pDescription, void* pContext )
    {
        D3D12RHIDevice* pDevice = static_cast<D3D12RHIDevice*>( pContext );
        if ( pDevice == nullptr || severity > D3D12_MESSAGE_SEVERITY_WARNING )
            return;
        // 같은 결함은 드로우마다 되풀이된다. 앞의 몇 개만 적는다.
        constexpr uint32 kMaxLoggedMessages = 16;
        const uint32     count              = pDevice->_validationMessageCount.fetch_add( 1, std::memory_order_relaxed ) + 1;
        if ( count <= kMaxLoggedMessages )
        {
            SW_LOG_WARNING_ID( "D3D12.D3D12DebugLayerSeverity", "D3D12 debug layer (severity %#, id %#): %#", static_cast<int32>( severity ), static_cast<int32>( id ),
                               pDescription != nullptr ? pDescription : "" );
        }
    }

    void D3D12RHIDevice::flushDebugMessages( [[maybe_unused]] const utf8* pStage )
    {
        if ( build::kShipping && _bDRED == SW_FALSE )
            return; // 배포본 — 디버그 레이어가 없고 DRED 도 켜지 않았다(`-rhi-dred` 면 아래 소실 보고를 한다)
        // 디바이스가 이미 제거된 상태로 한 번 로그를 남겼으면, 프레임마다 똑같은 검증 메시지
        // 수십 줄 + DRED 덤프를 무한 반복하지 않는다. 자동 복구가 없어서 그 이후 매 프레임
        // 여기로 다시 들어오는데, 정보량 없이 로그만 무한히 쌓인다.
        const bool bAlreadyDeviceRemoved = _bDeviceRemovedLogged.load( std::memory_order_relaxed ) != SW_FALSE;

    #if defined( SW_DO_CHECKS )
        Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
        const bool                              bQueriedInfoQueue = _bValidationLayer != SW_FALSE && SUCCEEDED( _device.As( &infoQueue ) );
        if ( bQueriedInfoQueue && infoQueue != nullptr )
        {
            D3DInfoQueueUtil::flushMessages<D3D12_MESSAGE>( *infoQueue.Get(), [pStage, bAlreadyDeviceRemoved]( const D3D12_MESSAGE& message )
            {
                if ( bAlreadyDeviceRemoved )
                    return;
                // 메시지의 심각도대로 남긴다 — 정보성 메시지(객체 생성 · 파괴 기록)까지 오류로 남기면 실패 하나에 수백 줄이 쌓여 원인 줄이 묻힌다.
                switch ( message.Severity )
                {
                    case D3D12_MESSAGE_SEVERITY_CORRUPTION:
                    case D3D12_MESSAGE_SEVERITY_ERROR:
                        SW_LOG_ERROR_ID( "D3D12.DebugLayer", "[%#] %#", pStage, message.pDescription );
                        break;
                    case D3D12_MESSAGE_SEVERITY_WARNING:
                        SW_LOG_WARNING_ID( "D3D12.DebugLayerWarning", "[%#] %#", pStage, message.pDescription );
                        break;
                    case D3D12_MESSAGE_SEVERITY_INFO:
                    case D3D12_MESSAGE_SEVERITY_MESSAGE:
                        SW_LOG_TRACE_ID( "D3D12.DebugLayerInfo", "[%#] %#", pStage, message.pDescription );
                        break;
                }
            } );
        }
    #endif

        if ( bAlreadyDeviceRemoved )
            return;

        // 손실을 처음 본 쪽이 `reportDeviceLost` 로 보고했다(브레드크럼 · DRED 는 `reportDeviceFaultInternal`). 여기서는 반복 로그만 막는다.
        if ( pollDeviceRemoved() )
            _bDeviceRemovedLogged.store( SW_TRUE, std::memory_order_relaxed );
    }

    void D3D12RHIDevice::reportDeviceFaultInternal()
    {
        if ( _device == nullptr )
            return;
        Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedData> dred;
        if ( SUCCEEDED( _device.As( &dred ) ) && dred != nullptr )
        {
            D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT autoBreadcrumbsOutput{};
            if ( SUCCEEDED( dred->GetAutoBreadcrumbsOutput( &autoBreadcrumbsOutput ) ) )
            {
                const D3D12_AUTO_BREADCRUMB_NODE* pNode = autoBreadcrumbsOutput.pHeadAutoBreadcrumbNode;
                while ( pNode != nullptr )
                {
                    const uint32 executed = ( pNode->pCommandHistory != nullptr && pNode->pLastBreadcrumbValue != nullptr )
                                              ? *pNode->pLastBreadcrumbValue
                                              : 0;
                    SW_LOG_ERROR_ID( "D3D12.CommandListTotalExecuted", "CommandList='%#', Total=%#, Executed=%#",
                                     pNode->pCommandListDebugNameA ? pNode->pCommandListDebugNameA : "unnamed",
                                     pNode->BreadcrumbCount, executed );
                    const bool bHasCompletedBreadcrumb = pNode->pCommandHistory != nullptr && 0 < executed && executed <= pNode->BreadcrumbCount;
                    if ( bHasCompletedBreadcrumb )
                    {
                        SW_LOG_ERROR_ID( "D3D12.LastCompletedOpIndex", "Last completed Op index=%#, OpType=%#",
                                         executed - 1, static_cast<uint32>( pNode->pCommandHistory[executed - 1] ) );
                        if ( executed < pNode->BreadcrumbCount )
                        {
                            SW_LOG_ERROR_ID( "D3D12.FailedFlightOpIndex", "Failed/In-Flight Op index=%#, OpType=%#",
                                             executed, static_cast<uint32>( pNode->pCommandHistory[executed] ) );
                        }
                    }
                    pNode = pNode->pNext;
                }
            }

            D3D12_DRED_PAGE_FAULT_OUTPUT pageFaultOutput{};
            // 주소 0 은 DRED 가 페이지 폴트를 기록하지 않았다는 뜻이다(요청 제거 · 폴트 아닌 TDR) — 폴트로 보고하지 않는다.
            if ( SUCCEEDED( dred->GetPageFaultAllocationOutput( &pageFaultOutput ) ) && pageFaultOutput.PageFaultVA != 0 )
            {
                SW_LOG_ERROR_ID( "D3D12.PageFaultVAX", "PageFault VA=0x%016X", static_cast<uint64>( pageFaultOutput.PageFaultVA ) );
                // 폴트 주소를 덮는 할당을 이름으로 되짚는다 — 살아 있는 것과 최근에 해제된 것(해제 뒤 사용이면 여기 나온다).
                // 이름은 storeBuffer · storeTexture 가 붙인다(nameResourceForDiagnostics, `SW Buffer <핸들>`).
                for ( const D3D12_DRED_ALLOCATION_NODE* pAllocation = pageFaultOutput.pHeadExistingAllocationNode; pAllocation != nullptr;
                      pAllocation                                   = pAllocation->pNext )
                {
                    SW_LOG_ERROR_ID( "D3D12.PageFaultVAInsideLive", "  PageFault VA is inside live allocation '%#' (type %#)",
                                     pAllocation->ObjectNameA != nullptr ? pAllocation->ObjectNameA : "unnamed", static_cast<uint32>( pAllocation->AllocationType ) );
                }
                for ( const D3D12_DRED_ALLOCATION_NODE* pAllocation = pageFaultOutput.pHeadRecentFreedAllocationNode; pAllocation != nullptr;
                      pAllocation                                   = pAllocation->pNext )
                {
                    SW_LOG_ERROR_ID( "D3D12.PageFaultVAInsideRecently", "  PageFault VA is inside recently freed allocation '%#' (type %#) — use after free",
                                     pAllocation->ObjectNameA != nullptr ? pAllocation->ObjectNameA : "unnamed", static_cast<uint32>( pAllocation->AllocationType ) );
                }
            }
        }
    }

    bool D3D12RHIDevice::queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget )
    {
        if ( _allocator == nullptr )
            return false;
        D3D12MA::Budget localBudget{};
        D3D12MA::Budget nonLocalBudget{};
        _allocator->GetBudget( &localBudget, &nonLocalBudget );
        // 사용량은 로컬(비디오 메모리)과 비로컬(업로드 · 되읽기 힙)의 합이다 — 추적기가 업로드 힙 버퍼도 센다. 예산 · 남은 양은 로컬만 본다.
        outBudget = RHIMemoryBudget::makeKnown( RHIMemoryScope::Process, localBudget.UsageBytes + nonLocalBudget.UsageBytes, localBudget.UsageBytes, localBudget.BudgetBytes );
        return true;
    }

    optional<vector<RHIMemoryHeapStats>> D3D12RHIDevice::queryGPUMemoryHeaps() const
    {
        if ( _allocator == nullptr )
            return nullopt;
        D3D12MA::TotalStatistics statistics{};
        _allocator->CalculateStatistics( &statistics );
        D3D12MA::Budget arrBudget[2]{}; // MemorySegmentGroup 과 같은 차례(0 로컬 · 1 비로컬)
        _allocator->GetBudget( &arrBudget[0], &arrBudget[1] );
        optional<vector<RHIMemoryHeapStats>> listHeap{ std::in_place };
        for ( uint32 groupIndex = 0; groupIndex < SW_COUNT_OF( arrBudget ); ++groupIndex )
        {
            const D3D12MA::DetailedStatistics& detail = statistics.MemorySegmentGroup[groupIndex];
            RHIMemoryHeapStats                 heap{};
            heap._blockBytes            = detail.Stats.BlockBytes;
            heap._allocationBytes       = detail.Stats.AllocationBytes;
            heap._largestFreeRangeBytes = detail.UnusedRangeSizeMax;
            heap._budgetBytes           = arrBudget[groupIndex].BudgetBytes;
            heap._bBudgetKnown          = SW_TRUE;
            heap._heapIndex             = groupIndex;
            heap._bDeviceLocal          = groupIndex == 0 ? SW_TRUE : SW_FALSE;
            listHeap->push_back( heap );
        }
        return listHeap;
    }

    IRHICommandContext* D3D12RHIDevice::getFrameStreamContext()
    {
        return _frameStreamContext.get();
    }

    // 길이 유지(긴 함수 정리 기준): 디바이스 · 큐 · 힙 · 전역 리소스 생성의 순서가 곧 의미라 나누지 않는다.
    bool D3D12RHIDevice::initializeInternal( const RHIDeviceDesc& deviceDesc )
    {
        const RHISwapChainDesc& desc = deviceDesc._swapChain;
    #if defined( SW_DO_CHECKS )
        // 디버그 레이어는 배포가 아닌 구성에 컴파일돼 있고 켤지는 장치를 만들 때 정한다(EngineConfig `_rhi._validationLayer`, `-rhi-validation` — 언리얼 `-d3ddebug`).
        _bValidationLayer = deviceDesc._bValidationLayer ? SW_TRUE : SW_FALSE;
        if ( deviceDesc._bValidationLayer )
        {
            Microsoft::WRL::ComPtr<ID3D12Debug> debugController;
            if ( SUCCEEDED( D3D12GetDebugInterface( IID_PPV_ARGS( debugController.GetAddressOf() ) ) ) )
            {
                debugController->EnableDebugLayer();
                SW_LOG_INFO_ID( "D3D12.DebugLayerEnabled", "Debug layer enabled." );
                // GPU 기반 검증(GBV)은 장치를 만들기 전에만 켤 수 있다(ID3D12Debug1::SetEnableGPUBasedValidation 문서). 켜 달라고 했는데 인터페이스가 없으면 멈춘다.
                if ( deviceDesc._bGPUBasedValidation )
                {
                    Microsoft::WRL::ComPtr<ID3D12Debug1> debugController1;
                    if ( FAILED( debugController.As( &debugController1 ) ) )
                    {
                        SW_LOG_ERROR_ID( "D3D12.GPUBasedValidationUnavailable", "EngineConfig _rhi._bGPUBasedValidation is on, but ID3D12Debug1 is not available" );
                        return false;
                    }
                    debugController1->SetEnableGPUBasedValidation( TRUE );
                    SW_LOG_INFO_ID( "D3D12.GPUBasedValidationEnabled", "GPU-based validation enabled." );
                }
            }
            else if ( deviceDesc._bGPUBasedValidation )
            {
                SW_LOG_ERROR_ID( "D3D12.GPUBasedValidationNoDebugLayer", "EngineConfig _rhi._bGPUBasedValidation is on, but the D3D12 debug layer is not installed" );
                return false;
            }
        }
        else if ( deviceDesc._bGPUBasedValidation )
        {
            SW_LOG_WARNING_ID( "D3D12.GPUBasedValidationWithoutLayer", "EngineConfig _rhi._bGPUBasedValidation is on, but the debug layer is off (_rhi._validationLayer, -rhi-validation) - ignored" );
        }
    #else
        if ( deviceDesc._bGPUBasedValidation )
            SW_LOG_WARNING_ID( "D3D12.GPUBasedValidationWithoutLayer", "EngineConfig _rhi._bGPUBasedValidation is on, but this build has no D3D12 debug layer - ignored" );
    #endif
        // DRED(Device Removed Extended Data)의 자동 브레드크럼 · 페이지 폴트 - 디바이스를 만들기 전에 켜야 한다. 켤지는 EngineConfig `_rhi._dred`(배포가 아닌 구성 기본 켬)와
        // `-rhi-dred` 가 정한다 — 배포 구성도 인자로 켠다(언리얼 `-gpucrashdebugging`). 소실 뒤 마지막 패스 이름은 우리 표지(`createBreadcrumbBuffer`, `-rhi-breadcrumbs`)가 싣고,
        // DRED 는 명령 종류별 진행과 폴트 주소를 싣는다.
        _bDRED = deviceDesc._bDRED ? SW_TRUE : SW_FALSE;
        if ( deviceDesc._bDRED )
        {
            Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dredSettings;
            if ( SUCCEEDED( D3D12GetDebugInterface( IID_PPV_ARGS( dredSettings.GetAddressOf() ) ) ) )
            {
                dredSettings->SetAutoBreadcrumbsEnablement( D3D12_DRED_ENABLEMENT_FORCED_ON );
                dredSettings->SetPageFaultEnablement( D3D12_DRED_ENABLEMENT_FORCED_ON );
                SW_LOG_INFO_ID( "D3D12.DREDDeviceRemovedExtended", "DRED (Device Removed Extended Data) diagnostic enabled." );
            }
        }

        if ( FAILED( CreateDXGIFactory1( IID_PPV_ARGS( _factory.ReleaseAndGetAddressOf() ) ) ) )
            return false;

        // 소프트웨어 어댑터(WARP) — CI 러너와 같은 래스터라이저(_rhi._bSoftwareAdapter).
        Microsoft::WRL::ComPtr<IDXGIAdapter1> softwareAdapter;
        if ( deviceDesc._bSoftwareAdapter && FAILED( _factory->EnumWarpAdapter( IID_PPV_ARGS( softwareAdapter.GetAddressOf() ) ) ) )
        {
            SW_LOG_ERROR_ID( "D3D12.WARPAdapterNotAvailable", "WARP adapter is not available (_rhi._bSoftwareAdapter)" );
            return false;
        }

        // 하드웨어는 고성능 순서의 첫 어댑터다 — nullptr(기본 어댑터)은 하이브리드 노트북에서 내장 GPU 다(RHIDxgiAdapter.h).
        const Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter = softwareAdapter != nullptr ? softwareAdapter : DXGIAdapterUtil::findPreferredAdapter( _factory.Get(), deviceDesc._bPreferMinimumPower );
        if ( adapter == nullptr )
        {
            SW_LOG_ERROR_ID( "D3D12.NoHardwareAdapter", "No hardware DXGI adapter (IDXGIFactory6 high-performance enumeration found none)" );
            return false;
        }
        // 크래시 리포트 · 로그에 실제로 쓰는 어댑터를 남긴다.
        DXGI_ADAPTER_DESC1 adapterDesc{};
        if ( SUCCEEDED( adapter->GetDesc1( &adapterDesc ) ) )
        {
            utf8         arrName[constant::buffer::kMax256]{};
            const string name = StringUtil::utf16ToUTF8( adapterDesc.Description );
            formatstring( arrName, constant::buffer::kMax256, "%# (vendor %#, device %#, VRAM %# MB)", name.c_str(), adapterDesc.VendorId, adapterDesc.DeviceId,
                          static_cast<uint32>( adapterDesc.DedicatedVideoMemory / constant::memory::kBytesPerMegabyte ) );
            engine::EngineScopeUtil::getSubsystem<CrashHandler>().setContextValue( &CrashContextKeys::_pGPU, arrName );
            SW_LOG_INFO_ID( "D3D12.AdapterSelected", "Direct3D 12 adapter: %#", arrName );
        }
        markInitPhase( "adapter" );

        if ( FAILED( D3D12CreateDevice( adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS( _device.GetAddressOf() ) ) ) )
            return false;
        if ( createAllocator( adapter.Get() ) == false )
            return false;
        createBreadcrumbBuffer();
        // 실제로 선 어댑터가 소프트웨어인지 — 요청이 아니라 결과를 적는다.
        if ( softwareAdapter != nullptr )
        {
            DXGI_ADAPTER_DESC1 softwareDesc{};
            const LUID         deviceLuid = _device->GetAdapterLuid();
            _bSoftwareAdapter             = SUCCEEDED( softwareAdapter->GetDesc1( &softwareDesc ) ) && softwareDesc.AdapterLuid.LowPart == deviceLuid.LowPart &&
                                            softwareDesc.AdapterLuid.HighPart == deviceLuid.HighPart;
        }

        // 루트 시그니처의 끝없는 텍스처 배열(bindless)은 Resource Binding Tier 2 이상이 있어야 만든다. 필수 기능이 없으면 경고 뒤 `DriverUnsupported` 로 물러나
        // 다른 백엔드(DX11)로 넘어간다(GL 의 필수 기능 · 한도와 같은 정책). 로그만 남기고 이어 가면 루트 시그니처 생성에서 진다.
        D3D12_FEATURE_DATA_D3D12_OPTIONS featureData{};
        if ( FAILED( _device->CheckFeatureSupport( D3D12_FEATURE_D3D12_OPTIONS, &featureData, sizeof( featureData ) ) ) || featureData.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_2 )
        {
            SW_LOG_WARNING_ID( "D3D12.ResourceBindingTierUnbounded", "The Direct3D 12 backend is unusable - Resource Binding Tier %# (unbounded texture arrays need Tier 2 or higher).",
                               static_cast<uint32>( featureData.ResourceBindingTier ) );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        SW_LOG_TRACE_ID( "D3D12.DeviceSupportsResourceBinding", "Device supports Resource Binding Tier %#.", static_cast<uint32>( featureData.ResourceBindingTier ) );
        // SM6.0 은 웨이브 연산을 보장하지 않는다 — 드라이버가 OPTIONS1 로 알린다(https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options1).
        D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
        _bWaveOperations = SUCCEEDED( _device->CheckFeatureSupport( D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof( options1 ) ) ) && options1.WaveOps != FALSE ? SW_TRUE : SW_FALSE;
        // 정점 ~ 지오메트리 단계의 UAV 는 기능 수준 11_1 부터다(https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-devices-downlevel-intro "UAVs at every stage"). 장치를 11_0 으로 만들어도 어댑터가 가진 수준을 묻는다.
        constexpr D3D_FEATURE_LEVEL       arrFeatureLevel[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1 };
        D3D12_FEATURE_DATA_FEATURE_LEVELS featureLevels{};
        featureLevels.NumFeatureLevels        = SW_COUNT_OF( arrFeatureLevel );
        featureLevels.pFeatureLevelsRequested = arrFeatureLevel;
        const bool bFeatureLevelKnown         = SUCCEEDED( _device->CheckFeatureSupport( D3D12_FEATURE_FEATURE_LEVELS, &featureLevels, sizeof( featureLevels ) ) );
        _bVertexPipelineShaderWrites          = bFeatureLevelKnown && featureLevels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_11_1 ? SW_TRUE : SW_FALSE;

    #if defined( SW_DO_CHECKS )
        if ( _bValidationLayer != SW_FALSE )
        {
            Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
            if ( SUCCEEDED( _device.As( &infoQueue ) ) )
            {
                infoQueue->SetBreakOnSeverity( D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE );
                infoQueue->SetBreakOnSeverity( D3D12_MESSAGE_SEVERITY_ERROR, FALSE );
                // 생성 때 준 최적 클리어 값과 다른 색으로 지우면 "느릴 수 있다" 는 성능 안내뿐이다(지우기는 맞게 된다). 렌더 타깃을 여러 클리어 색으로 다시 쓰는
                // 그래프 · 에디터 뷰에서 늘 나므로 언리얼 D3D12RHI 처럼 거른다.
                D3D12_MESSAGE_ID        arrDeniedID[] = { D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE, D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE };
                D3D12_INFO_QUEUE_FILTER filter{};
                filter.DenyList.NumIDs  = static_cast<UINT>( SW_COUNT_OF( arrDeniedID ) );
                filter.DenyList.pIDList = arrDeniedID;
                if ( FAILED( infoQueue->PushStorageFilter( &filter ) ) )
                    SW_LOG_INFO_ID( "D3D12.D3D12DebugLayerStorage", "D3D12 debug layer storage filter was not applied" );
            }
            // 큐는 장치 실패 때만 비운다(flushDebugMessages). 경고가 나는 그 자리에서 보이게 콜백을 단다(Windows 11 의 디버그 레이어부터 있다).
            Microsoft::WRL::ComPtr<ID3D12InfoQueue1> infoQueue1;
            const bool                               bCallbackRegistered = SUCCEEDED( _device.As( &infoQueue1 ) ) &&
                                                                           SUCCEEDED( infoQueue1->RegisterMessageCallback( &D3D12RHIDevice::onValidationMessage, D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                                                                                                                           this, &_validationCallbackCookie ) );
            if ( bCallbackRegistered == false )
            {
                _validationCallbackCookie = 0;
                SW_LOG_INFO_ID( "D3D12.D3D12DebugLayerNo", "D3D12 debug layer has no message callback (ID3D12InfoQueue1) - validation warnings show only when the device fails" );
            }
        }
    #endif

        markInitPhase( "device" );
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type  = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateCommandQueue( &queueDesc, IID_PPV_ARGS( _commandQueue.GetAddressOf() ) ), "CreateCommandQueue" ) == false )
            return false;
        _asyncComputeQueue.initialize( *_device.Get() );
        _transferQueue.createCopyQueue( *_device.Get() );

        if ( _swapChain.initialize( _factory.Get(), _commandQueue.Get(), desc ) == false )
            return false;
        markInitPhase( "swapchain" );

        _frameStreamState = RecordingState{};

        // 메인 스왑체인 백버퍼의 RTV 힙이다(디바이스가 소유한다 — resize 가 같은 힙에 다시 만든다). 오프스크린 RTV · DSV 는 쪽 목록(`OffscreenViewHeap`)이다.
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
        rtvHeapDesc.NumDescriptors = _swapChain.getBufferCount();
        rtvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateDescriptorHeap( &rtvHeapDesc, IID_PPV_ARGS( _rtvHeap.GetAddressOf() ) ), "CreateDescriptorHeap" ) == false )
            return false;

        _rtvDescriptorSize = _device->GetDescriptorHandleIncrementSize( D3D12_DESCRIPTOR_HEAP_TYPE_RTV );

        D3D12_DESCRIPTOR_HEAP_DESC cbvHeapDesc{};
        cbvHeapDesc.NumDescriptors = kShaderVisibleHeapDescriptorCount; // bindless 구간을 링 슬롯마다 한 벌
        cbvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        cbvHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateDescriptorHeap( &cbvHeapDesc, IID_PPV_ARGS( _cbvHeap.GetAddressOf() ) ), "CreateDescriptorHeap" ) == false )
            return false;

        _cbvDescriptorSize = _device->GetDescriptorHandleIncrementSize( D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV );
        // GPU 메모리를 차지하는 것은 셰이더 가시 힙뿐이다(RTV · DSV · 오프라인 힙은 CPU 메모리). 크기는 칸 수 × 칸 크기다.
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( _cbvHeap.Get() ), RHIMemoryType::Descriptor,
                                             static_cast<uint64>( cbvHeapDesc.NumDescriptors ) * _cbvDescriptorSize );

        // 오프라인(CPU 전용) 뷰 힙. 슬롯 테이블은 CopyDescriptors 로 굳히는데 셰이더 가시 힙은 복사 원본이 될 수 없다.
        // 등록은 뷰를 두 힙에 같은 인덱스로 만들고, 마지막 두 칸은 안 걸린 슬롯을 채우는 null 뷰다.
        D3D12_DESCRIPTOR_HEAP_DESC offlineHeapDesc{};
        offlineHeapDesc.NumDescriptors = kOfflineDescriptorCount;
        offlineHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        offlineHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateDescriptorHeap( &offlineHeapDesc, IID_PPV_ARGS( _offlineViewHeap.GetAddressOf() ) ), "CreateDescriptorHeap" ) == false )
            return false;
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC nullSRV{};
            nullSRV.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
            nullSRV.Format                  = DXGI_FORMAT_R32_TYPELESS;
            nullSRV.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            nullSRV.Buffer.NumElements      = 1;
            nullSRV.Buffer.Flags            = D3D12_BUFFER_SRV_FLAG_RAW;
            _device->CreateShaderResourceView( nullptr, &nullSRV, offlineDescriptorAt( kOfflineNullSRVIndex ) );

            D3D12_UNORDERED_ACCESS_VIEW_DESC nullUAV{};
            nullUAV.ViewDimension      = D3D12_UAV_DIMENSION_BUFFER;
            nullUAV.Format             = DXGI_FORMAT_R32_TYPELESS;
            nullUAV.Buffer.NumElements = 1;
            nullUAV.Buffer.Flags       = D3D12_BUFFER_UAV_FLAG_RAW;
            _device->CreateUnorderedAccessView( nullptr, nullptr, &nullUAV, offlineDescriptorAt( kOfflineNullUAVIndex ) );

            // 레지스트리 0 번 = null Texture2D SRV(kNullTextureBindlessIndex). 등록은 그 다음 칸부터 받는다 — 0 으로 남은 텍스처 인덱스가
            // 상수버퍼 · 구조버퍼 뷰를 Texture2D 로 읽지 않고 0 을 읽는다.
            D3D12_SHADER_RESOURCE_VIEW_DESC nullTexture{};
            nullTexture.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
            nullTexture.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
            nullTexture.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            nullTexture.Texture2D.MipLevels     = 1;
            _device->CreateShaderResourceView( nullptr, &nullTexture, shaderVisibleCPUAt( kNullTextureBindlessIndex ) );
            _device->CreateShaderResourceView( nullptr, &nullTexture, offlineDescriptorAt( kNullTextureBindlessIndex ) );
            copyBindlessDescriptorToAllRingSlots( RHIDescriptorIndex{ kNullTextureBindlessIndex } );
            unique_lock<RHIBindlessMutex> registryLock{ _bindless._mutex };
            _bindlessIndexAllocator.reset( kNullTextureBindlessIndex + 1 );
        }
        _onlineBlockPool.initialize();

        for ( uint32 frameIndex = 0; frameIndex < constant::render::kMaxFrameCountInFlight; ++frameIndex )
        {
            if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateCommandAllocator( D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS( _arrCommandAllocator[frameIndex].GetAddressOf() ) ), "CreateCommandAllocator" ) == false )
                return false;
            // 디버그 레이어의 "allocator is being reset [in use]" 메시지는 객체 이름을 찍는다. 이름이 없으면
            // 어느 얼로케이터가 문제인지 주소만 남아 추적이 안 된다.
            utf16 arrName[constant::buffer::kMax64]{};
            (void)swprintf_s( arrName, L"FrameStreamAllocator%u", frameIndex );
            _arrCommandAllocator[frameIndex]->SetName( arrName );
        }

        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateCommandList( 0, D3D12_COMMAND_LIST_TYPE_DIRECT, _arrCommandAllocator[0].Get(), nullptr, IID_PPV_ARGS( _commandList.GetAddressOf() ) ), "CreateCommandList" ) == false )
            return false;

        // 갓 만든 리스트는 열린 채라 닫아 둔다(첫 프레임이 Reset 으로 연다). 빈 리스트 닫기가 실패하면 장치가 쓸 수 없는 상태다.
        if ( D3DInfoQueueUtil::isHrSuccess( _commandList->Close(), "ID3D12GraphicsCommandList::Close (initial)" ) == false )
            return false;
        _frameStreamState._bRecording = SW_FALSE;

        _swapChain.createBackBuffers( _device.Get(), _rtvHeap.Get(), _rtvDescriptorSize );

        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _fence.GetAddressOf() ) ), "CreateFence" ) == false )
            return false;
        _frameFenceRing.reset();
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _idleFence.GetAddressOf() ) ), "CreateFence (idle)" ) == false )
            return false;
        _idleFenceValue = 0;
        if ( _transferQueue.createDirectFence( *_device.Get() ) == false )
            return false;
        if ( initializeTransfers( deviceDesc ) == false )
            return false;

        if ( createGlobalResources() == false )
            return false;
        if ( deviceDesc._pipelineCacheSaveInterval <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "D3D12.PipelineCacheSaveIntervalMissing", "EngineConfig _rhi._pipelineCacheSaveInterval must be > 0 - the D3D12 backend does not start" );
            return false;
        }
        _pipelineLibrary.open( _device, *adapter.Get(), deviceDesc._pipelineCacheSaveInterval, _bValidationLayer != SW_FALSE );

        _frameStreamContext = sw::make_unique<D3D12RHICommandContext>( this, _commandList.Get(), &_frameStreamState );

        return true;
    }

    void D3D12RHIDevice::detachCommandRecordingInternal()
    {
        _frameStreamContext.reset();
        _liveCommandLists.detachAll();
    }

    void D3D12RHIDevice::createBreadcrumbBuffer()
    {
        if ( isGPUBreadcrumbsEnabled() == false || _device == nullptr )
            return;
        // 큐마다 읽기 힙(CPU 가 읽는 시스템 메모리) uint32 둘 — [0] 시작 표지 · [1] 끝 표지. GPU 가 소실 중에 쓴 값이 소실 뒤에도 CPU 에서 읽힌다. 읽기 힙 버퍼의 상태는 COPY_DEST 로 고정이다.
        const D3D12_RESOURCE_DESC bufferDesc = D3D12RHIResourcePreset::makeBufferDesc( sizeof( uint32 ) * kBreadcrumbSlotCount );
        for ( BreadcrumbTrack& track : _arrBreadcrumb )
        {
            if ( createResource( D3D12_HEAP_TYPE_READBACK, bufferDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, L"Breadcrumbs", track._buffer ) == false )
            {
                SW_LOG_WARNING_ID( "D3D12.D3D12GPUBreadcrumbBuffer", "The D3D12 GPU breadcrumb buffer could not be created - device lost reports only the CPU-recorded last pass" );
                return;
            }
            void*       pMapped = nullptr;
            D3D12_RANGE noRead{ 0, 0 };
            if ( D3DInfoQueueUtil::isHrSuccess( track._buffer->Map( 0, &noRead, &pMapped ), "Map(breadcrumb)" ) == false || pMapped == nullptr )
            {
                track._buffer.Reset();
                return;
            }
            static_cast<uint32*>( pMapped )[0] = 0;
            static_cast<uint32*>( pMapped )[1] = 0;
            track._pMapped                     = static_cast<const volatile uint32*>( pMapped );
            track._address                     = track._buffer->GetGPUVirtualAddress();
        }
        SW_LOG_INFO_ID( "D3D12.D3D12GPUBreadcrumbsEnabled", "D3D12 GPU breadcrumbs enabled (WriteBufferImmediate markers, one buffer per queue)" );
    }

    D3D12_GPU_VIRTUAL_ADDRESS D3D12RHIDevice::getBreadcrumbAddress( bool bComputeQueue ) const
    {
        return _arrBreadcrumb[bComputeQueue ? 1 : 0]._address;
    }

    uint32 D3D12RHIDevice::readLastBreadcrumbs( uint32* pOutID, uint32 capacity )
    {
        if ( pOutID == nullptr || capacity == 0 )
            return 0;
        // 큐마다 [0] 시작 표지 · [1] 끝 표지 — 그래픽스 다음 컴퓨트. 푸는 일은 GPUBreadcrumbs::parse 가 한다.
        uint32 filled = 0;
        for ( const BreadcrumbTrack& track : _arrBreadcrumb )
        {
            if ( track._pMapped != nullptr )
                filled = GPUBreadcrumbs::appendFilledMarkers( track._pMapped, kBreadcrumbSlotCount, pOutID, filled, capacity );
        }
        return filled;
    }

    void D3D12RHIDevice::PipelineLibrary::open( const Microsoft::WRL::ComPtr<ID3D12Device>& device, IDXGIAdapter1& adapter, Duration saveInterval, bool bValidationLayer )
    {
        D3D12_FEATURE_DATA_SHADER_CACHE       shaderCache{};
        Microsoft::WRL::ComPtr<ID3D12Device1> device1;
        const bool                            bSupported = SUCCEEDED( device->CheckFeatureSupport( D3D12_FEATURE_SHADER_CACHE, &shaderCache, sizeof( shaderCache ) ) ) &&
                                                           ( shaderCache.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY ) != 0 && SUCCEEDED( device.As( &device1 ) );
        if ( bSupported == false || bValidationLayer )
        {
            SW_LOG_INFO_ID( "D3D12.PipelineLibraryOff", "Pipeline library is not used (%#) - pipelines are built from scratch", bSupported ? "validation layer is on" : "the driver does not support it" );
            return;
        }
        DXGI_ADAPTER_DESC1 adapterDesc{};
        LARGE_INTEGER      driverVersion{};
        (void)adapter.GetDesc1( &adapterDesc );
        (void)adapter.CheckInterfaceSupport( __uuidof( IDXGIDevice ), &driverVersion ); // 못 물으면(WARP) 0 — 드라이버가 바뀌면 아래 CreatePipelineLibrary 가 거절한다
        const AbsolutePath path = ProcessRoots::get()._cache.join(
            RHIPipelineCacheFile::makeRelativePath( "d3d12_pipeline_library", adapterDesc.VendorId, adapterDesc.DeviceId, static_cast<uint64>( driverVersion.QuadPart ) ) );
        _file.open( path, saveInterval, SW_DELEGATE_METHOD( RHIPipelineCacheSerializeDelegate, &PipelineLibrary::serialize, this ), _listByte );

        HRESULT hr = device1->CreatePipelineLibrary( _listByte.data(), _listByte.size(), IID_PPV_ARGS( _library.GetAddressOf() ) );
        if ( FAILED( hr ) && _listByte.empty() == false )
        {
            SW_LOG_INFO_ID( "D3D12.PipelineLibraryDiscarded", "Saved pipeline library was discarded (hr=0x%08x, other driver or damaged file) - starting empty", static_cast<uint32>( hr ) );
            _listByte.clear();
            hr = device1->CreatePipelineLibrary( nullptr, 0, IID_PPV_ARGS( _library.GetAddressOf() ) );
        }
        if ( FAILED( hr ) )
        {
            SW_LOG_WARNING_ID( "D3D12.PipelineLibraryCreateFailed", "CreatePipelineLibrary failed (hr=0x%08x) - pipelines are built from scratch", static_cast<uint32>( hr ) );
            _library.Reset();
            return;
        }
        if ( _listByte.empty() == false )
            SW_LOG_INFO_ID( "D3D12.LoadedPipelineLibraryBytes", "Loaded pipeline library (%# bytes).", _listByte.size() );
    }

    void D3D12RHIDevice::PipelineLibrary::saveIfDue()
    {
        if ( _library != nullptr && _file.isIntervalPassed() )
            _file.saveIfDue( static_cast<uint64>( _library->GetSerializedSize() ) ); // 실행 중에 죽어도 주기 앞까지의 컴파일이 남는다
    }

    void D3D12RHIDevice::PipelineLibrary::saveNow()
    {
        if ( _library != nullptr )
            _file.saveNow();
    }

    void D3D12RHIDevice::PipelineLibrary::saveAndRelease( bool bDeviceLost )
    {
        // 장치를 잃었으면 저장하지 않는다 — 직렬화가 실패하고, 주기 저장이 남긴 파일이 있다. 워커에 맡긴 주기 저장은 두 길 모두 기다린다(라이브러리를 읽는 중이다).
        if ( bDeviceLost )
            _file.closeWithoutSaving();
        else
            _file.saveAndClose();
        _library.Reset();
    }

    bool D3D12RHIDevice::PipelineLibrary::serialize( vector<uint8>& outBytes )
    {
        const SIZE_T sizeBytes = _library != nullptr ? _library->GetSerializedSize() : 0;
        if ( sizeBytes == 0 )
            return false;
        outBytes.resize( sizeBytes );
        // 크기를 물은 뒤 다른 스레드가 파이프라인을 더하면 모자라 실패한다 — 다음 주기에 다시 쓴다.
        return SUCCEEDED( _library->Serialize( outBytes.data(), outBytes.size() ) );
    }

    HRESULT D3D12RHIDevice::PipelineLibrary::createGraphicsPipeline( ID3D12Device& device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64 rootSignatureHash, Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO )
    {
        if ( _library == nullptr )
            return device.CreateGraphicsPipelineState( &desc, IID_PPV_ARGS( outPSO.GetAddressOf() ) );
        utf16 arrName[D3D12RHIDeviceInternal::kNameLength]{};
        D3D12RHIDeviceInternal::makeName( D3D12RHIDeviceInternal::computeHash( desc, rootSignatureHash ), arrName );
        return D3D12RHIDeviceInternal::loadOrCreate(
            *_library.Get(), _mutex, arrName, outPSO,
            [this, &desc]( const utf16* pName, ID3D12PipelineState** ppPSO )
        { return _library->LoadGraphicsPipeline( pName, &desc, IID_PPV_ARGS( ppPSO ) ); },
            [&device, &desc]( ID3D12PipelineState** ppPSO )
        { return device.CreateGraphicsPipelineState( &desc, IID_PPV_ARGS( ppPSO ) ); } );
    }

    HRESULT D3D12RHIDevice::PipelineLibrary::createComputePipeline( ID3D12Device& device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, uint64 rootSignatureHash, Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO )
    {
        if ( _library == nullptr )
            return device.CreateComputePipelineState( &desc, IID_PPV_ARGS( outPSO.GetAddressOf() ) );
        utf16  arrName[D3D12RHIDeviceInternal::kNameLength]{};
        Hasher computeHasher;
        computeHasher.add( rootSignatureHash );
        D3D12RHIDeviceInternal::appendShader( computeHasher, desc.CS );
        D3D12RHIDeviceInternal::makeName( computeHasher.finish(), arrName );
        return D3D12RHIDeviceInternal::loadOrCreate(
            *_library.Get(), _mutex, arrName, outPSO,
            [this, &desc]( const utf16* pName, ID3D12PipelineState** ppPSO )
        { return _library->LoadComputePipeline( pName, &desc, IID_PPV_ARGS( ppPSO ) ); },
            [&device, &desc]( ID3D12PipelineState** ppPSO )
        { return device.CreateComputePipelineState( &desc, IID_PPV_ARGS( ppPSO ) ); } );
    }

    void D3D12RHIDevice::AsyncComputeQueue::initialize( ID3D12Device& device )
    {
        // 큐와 두 큐를 잇는 펜스 둘이다. 셋 중 하나라도 없으면 능력이 거짓이다 — 렌더 그래프가 AsyncCompute 패스를 그래픽스 큐에서 돌린다(장치를 실패로 보지 않는다).
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type    = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        queueDesc.Flags   = D3D12_COMMAND_QUEUE_FLAG_NONE;
        const bool bReady = D3DInfoQueueUtil::isHrSuccess( device.CreateCommandQueue( &queueDesc, IID_PPV_ARGS( _queue.GetAddressOf() ) ), "CreateCommandQueue (compute)" ) &&
                            D3DInfoQueueUtil::isHrSuccess( device.CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _queueSyncFence.GetAddressOf() ) ), "CreateFence (queue sync)" ) &&
                            D3DInfoQueueUtil::isHrSuccess( device.CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _computeFence.GetAddressOf() ) ), "CreateFence (compute)" );
        if ( bReady == false )
        {
            shutdown();
            SW_LOG_WARNING_ID( "D3D12.AsyncComputeQueueUnavailable", "D3D12 async compute queue could not be created - AsyncCompute passes run on the graphics queue" );
        }
        _queueSyncValue    = 0;
        _computeFenceValue = 0;
        _waitedValue       = 0;
    }

    void D3D12RHIDevice::AsyncComputeQueue::shutdown()
    {
        _queueSyncFence.Reset();
        _computeFence.Reset();
        _queue.Reset();
    }

    RHIQueueSyncPoint D3D12RHIDevice::AsyncComputeQueue::submit( ID3D12CommandQueue& graphicsQueue, ID3D12CommandList* pList )
    {
        ++_queueSyncValue;
        D3DInfoQueueUtil::requireHr( graphicsQueue.Signal( _queueSyncFence.Get(), _queueSyncValue ), "ID3D12CommandQueue::Signal (fork)" );
        D3DInfoQueueUtil::requireHr( _queue->Wait( _queueSyncFence.Get(), _queueSyncValue ), "ID3D12CommandQueue::Wait (fork)" );
        ID3D12CommandList* arrList[] = { pList };
        _queue->ExecuteCommandLists( 1, arrList );
        ++_computeFenceValue;
        D3DInfoQueueUtil::requireHr( _queue->Signal( _computeFence.Get(), _computeFenceValue ), "ID3D12CommandQueue::Signal (compute)" );
        return RHIQueueSyncPoint{ _computeFenceValue };
    }

    void D3D12RHIDevice::AsyncComputeQueue::waitOnGraphicsQueue( ID3D12CommandQueue& graphicsQueue, RHIQueueSyncPoint point )
    {
        D3DInfoQueueUtil::requireHr( graphicsQueue.Wait( _computeFence.Get(), point._value ), "ID3D12CommandQueue::Wait (join)" );
        _waitedValue = point._value;
    }

    void D3D12RHIDevice::AsyncComputeQueue::waitForRemaining( ID3D12CommandQueue& graphicsQueue )
    {
        if ( isReady() == false || _computeFenceValue <= _waitedValue )
            return;
        D3DInfoQueueUtil::requireHr( graphicsQueue.Wait( _computeFence.Get(), _computeFenceValue ), "ID3D12CommandQueue::Wait (end of frame)" );
        _waitedValue = _computeFenceValue;
    }

    void D3D12RHIDevice::shutdownInternal()
    {
        _pipelineLibrary.saveAndRelease( isDeviceLost() );
        logShutdownPhase( "pipelineCache" );
        for ( BreadcrumbTrack& track : _arrBreadcrumb )
        {
            if ( track._buffer != nullptr && track._pMapped != nullptr )
                track._buffer->Unmap( 0, nullptr );
            track = BreadcrumbTrack{};
        }
        _pipelineStates.clear();
        logShutdownPhase( "pipelines" );
        _bindless._texture.clear();
        _bindless._buffer.clear();
        _bindless._uav.clear();
        {
            unique_lock<RHIBindlessMutex> registryLock{ _bindless._mutex };
            _bindlessRingMirror.clear();
            _bindlessIndexAllocator.reset( kNullTextureBindlessIndex + 1 );
        }
        _arrBindlessReadSlot = makeFixedCountArray<RHIBindlessReadSlot, kBindlessDescriptorCapacity>(); // 읽는 쪽은 앞 단계(`detachCommandRecordingInternal`)에서 떼었다
        _gpuBuffers.clear();
        _gpuTextures.clear();
        logShutdownPhase( "resources" );
        _frameStreamState = RecordingState{};
        _offscreenViewHeap.shutdown();

        _windowSwapChains.clearFrame();
        for ( D3D12RHISwapChain* const pWindow : _windowSwapChains.collectOwned() )
        {
            ScopedThreadRoleBorrow borrow{ pWindow->getRenderThreadRole() };
            pWindow->shutdown();
        }
        _windowSwapChains.clear();
        _swapChain.shutdown();
        logShutdownPhase( "swapChain" );
        _rootSignature.Reset();
        _nullConstantBuffer.Reset();
        _drawCommandSignature.Reset();
        _drawIndexedCommandSignature.Reset();
        _dispatchCommandSignature.Reset();
        getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( _cbvHeap.Get() ) );
        _cbvHeap.Reset();
        _offlineViewHeap.Reset();
        _onlineBlockPool.shutdown();
        _rtvHeap.Reset();
        _commandList.Reset();
        for ( Microsoft::WRL::ComPtr<ID3D12CommandAllocator>& allocator : _arrCommandAllocator )
        {
            allocator.Reset();
        }
        {
            scoped_lock<mutex> lock{ _commandListPoolMutex };
            _listFreeCmdListEntry.clear();
            _listFreeComputeCmdListEntry.clear();
        }
        _frameStreamState._bRecording = SW_FALSE;
        // 전송 작업 · 스테이징 링 · 전송을 기다리던 해제는 큐와 펜스를 놓기 전에 정리한다(GPU 는 종료 2단계에서 쉬었다).
        shutdownTransfers();
        _fence.Reset();
        _idleFence.Reset();
        _asyncComputeQueue.shutdown();
        _transferQueue.releaseQueue();
        _commandQueue.Reset();
        logShutdownPhase( "queues" );
        // 할당기보다 자원이 먼저 사라진다 — 표 밖에 든 것(구조 버퍼 업로드 칸 · 타임스탬프 읽기 버퍼 · 트랜지언트 힙)까지 여기서 놓는다.
        for ( StructuredUploadSlot& slot : _arrStructuredUploadSlot )
        {
            slot = StructuredUploadSlot{};
        }
        _openUploadSlotIndex.reset();
        _timestampReadback.Reset();
        _timestampHeap.Reset();
        releaseTransientHeaps();
        releaseAllocator();
        logShutdownPhase( "allocator" );
        Microsoft::WRL::ComPtr<ID3D12InfoQueue1> infoQueue1;
        const bool                               bHasValidationCallback = _validationCallbackCookie != 0 && _device != nullptr && SUCCEEDED( _device.As( &infoQueue1 ) );
        if ( bHasValidationCallback )
            infoQueue1->UnregisterMessageCallback( _validationCallbackCookie );
        _validationCallbackCookie = 0;
        infoQueue1.Reset();
        _device.Reset();
        _factory.Reset();
        _pipelineLibrary.releaseBytes(); // 라이브러리에서 나온 파이프라인이 모두 사라진 뒤다

        _frameFenceRing.reset();
        _rtvDescriptorSize = 0;
        _cbvDescriptorSize = 0;
    }

    bool D3D12RHIDevice::resizeInternal( RHILogicalExtent extent )
    {
        const bool bZeroExtent = extent._width == 0 && extent._height == 0;
        if ( _swapChain.isValid() == false || bZeroExtent )
            return true; // 창 없는 장치 · 최소화는 바꿀 버퍼가 없다
        // 이미지는 실제 크기다(개발 강제 회전이면 너비 · 높이가 맞바뀐다). DXGI 가 창에 맞춰 늘려 보인다(DXGI_SCALING_STRETCH).
        return resizeSwapChainBuffers( _swapChain, getSurfaceRotation() );
    }

    unique_ptr<IRHISwapChain> D3D12RHIDevice::buildSwapChainInternal( const RHISwapChainDesc& desc )
    {
        // 메인 창과 같은 버퍼 수여야 같은 프레임 링 규칙을 쓴다. 팩터리도 메인 창의 것이다. 창마다 새로 만들면 어댑터를 다시 열거하느라 창을 띄운 프레임이 멈춘다.
        // 여기서 읽는 장치 상태(버퍼 수 · 팩터리 · 큐 · RTV 간격)는 초기화 뒤로 바뀌지 않아 다른 스레드에서 지어도 된다. 명령 큐 · 장치는 여러 스레드가 함께 부를 수 있다.
        // 출처: https://microsoft.github.io/DirectX-Specs/d3d/CPUEfficiency.html ,
        //       https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/d3d10-graphics-programming-guide-dxgi ("Multithread Considerations" — 창 스레드가 이 호출을 막고 기다리지만 않으면 된다)
        RHISwapChainDesc windowDesc = desc;
        windowDesc._bufferCount     = _swapChain.getBufferCount();

        unique_ptr<D3D12RHISwapChain> pSwapChain = make_unique<D3D12RHISwapChain>();
        ScopedThreadRoleBorrow        borrow{ pSwapChain->getRenderThreadRole() }; // 아직 이 스레드만 아는 객체다. 렌더 스레드 역할은 `attachSwapChainInternal` 이 정한다
        const bool                    bCreated = pSwapChain->initialize( _factory.Get(), _commandQueue.Get(), windowDesc ) && pSwapChain->isValid() && pSwapChain->createOwnedRTVHeap( _device.Get() );
        if ( bCreated == false )
            return nullptr;
        pSwapChain->createBackBuffers( _device.Get(), pSwapChain->getOwnedRTVHeap(), _rtvDescriptorSize );
        if ( pSwapChain->isBackBufferReady() == false )
            return nullptr;
        return pSwapChain;
    }

    IRHISwapChain* D3D12RHIDevice::attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain )
    {
        static_cast<D3D12RHISwapChain&>( *pSwapChain ).attachRenderThread( _renderThreadLink.getThreadID() ); // `buildSwapChainInternal` 이 지은 것만 들어온다
        return _windowSwapChains.add( std::move( pSwapChain ) );
    }

    void D3D12RHIDevice::resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        // 이 디바이스가 만든 것만 들어온다(`createSwapChain`). 다른 창은 돌리지 않는다.
        // 실패해도 스왑체인이 옛 크기를 기록한 채라 버퍼와 어긋나지 않는다(`DXGISwapChain::resize`). 알림은 그쪽이 남겼다.
        (void)resizeSwapChainBuffers( static_cast<D3D12RHISwapChain&>( swapChain ), RHISurfaceRotation{ RHISurfaceTransform::Identity, extent } );
    }

    void D3D12RHIDevice::destroySwapChainInternal( IRHISwapChain& swapChain )
    {
        D3D12RHISwapChain& window = static_cast<D3D12RHISwapChain&>( swapChain );
        {
            ScopedThreadRoleBorrow borrow{ window.getRenderThreadRole() };
            window.shutdown();
        }
        _windowSwapChains.remove( window );
    }

    D3D12RHISwapChain& D3D12RHIDevice::useSwapChain( IRHISwapChain* pSwapChain )
    {
        if ( pSwapChain == nullptr || pSwapChain == &_swapChain )
            return _swapChain;
        D3D12RHISwapChain& swapChain = static_cast<D3D12RHISwapChain&>( *pSwapChain ); // 이 디바이스가 만든 것만 들어온다(`createSwapChain`)
        if ( _windowSwapChains.markUsedThisFrame( swapChain ) )
            swapChain.selectNextImage();
        return swapChain;
    }

    bool D3D12RHIDevice::resizeSwapChainBuffers( D3D12RHISwapChain& swapChain, const RHISurfaceRotation& rotation )
    {
        // resize 는 렌더 스레드를 세운 뒤(`Engine::onMainWindowResize` · `IRHIDevice::resizeSwapChain` 의 `waitIdle`) 부른다 — 그동안 프레임 진행 상태(백 버퍼 · 프레임 펜스)는
        // 이 스레드가 렌더 스레드 역할을 빌려 만진다. 프레임 펜스 대기(`waitForPreviousFrame`)는 메인 창의 백 버퍼를 다시 고르므로 다른 창을 바꿀 때도 메인 창의 역할을 빌린다.
        ScopedThreadRoleBorrow mainBorrow{ _swapChain.getRenderThreadRole() };
        ScopedThreadRoleBorrow borrow{ swapChain.getRenderThreadRole() };
        releaseSwapChainBuffersForRebuild( swapChain );
        // 실패해도 버퍼는 옛 크기로 다시 만든다(색 공간 바꿈과 같은 길). 놓은 채 돌아가면 다음 크기 변경까지 모든 백버퍼 패스가 NoBackBuffer 로 버려진다.
        const bool bResized = swapChain.resize( rotation );
        recreateSwapChainBuffers( swapChain );
        return bResized;
    }

    bool D3D12RHIDevice::setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata )
    {
        if ( _swapChain.isValid() == false )
            return false;
        // 크기 바꿈과 같은 길로 포맷만 바꿔 `ResizeBuffers` 한다. 실패해도 버퍼는 다시 만든다(옛 포맷 그대로, `setColorSpace` 가 되돌렸다).
        ScopedThreadRoleBorrow borrow{ _swapChain.getRenderThreadRole() };
        releaseSwapChainBuffersForRebuild( _swapChain );
        const bool bChanged = _swapChain.setColorSpace( colorSpace, metadata );
        recreateSwapChainBuffers( _swapChain );
        return bChanged;
    }

    void D3D12RHIDevice::releaseSwapChainBuffersForRebuild( D3D12RHISwapChain& swapChain )
    {
        if ( _frameStreamState._bRecording != SW_FALSE && _commandList != nullptr )
        {
            {
                const ScopedDeferredLog deferredLog;
                scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
                flushPendingUploads( true );
            }
            _frameStreamContext->endRenderPass();
            D3DInfoQueueUtil::requireHr( _commandList->Close(), "ID3D12GraphicsCommandList::Close (resize)" );
            ID3D12CommandList* arrCommandList[] = { _commandList.Get() };
            if ( _commandQueue != nullptr )
                _commandQueue->ExecuteCommandLists( 1, arrCommandList );
            _frameStreamState._bRecording = SW_FALSE;
            freeOnlineBlocksDeferred( _frameStreamState );
            _frameThreadID.store( thread::id{}, std::memory_order_relaxed );
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
            retireFrameCopies();
        }

        (void)waitForPreviousFrame(); // 잃은 장치여도 백 버퍼는 놓는다
        swapChain.releaseBackBuffers();
    }

    void D3D12RHIDevice::recreateSwapChainBuffers( D3D12RHISwapChain& swapChain )
    {
        ID3D12DescriptorHeap* const pRTVHeap = &swapChain == &_swapChain ? _rtvHeap.Get() : swapChain.getOwnedRTVHeap();
        swapChain.createBackBuffers( _device.Get(), pRTVHeap, _rtvDescriptorSize );
        swapChain.selectNextImage();
    }

    void D3D12RHIDevice::onRenderThreadRoleChanged( thread::id owner )
    {
        _swapChain.attachRenderThread( owner );
        for ( D3D12RHISwapChain* const pWindow : _windowSwapChains.collectOwned() )
        {
            pWindow->attachRenderThread( owner );
        }
    }

    bool D3D12RHIDevice::waitIdleInternal()
    {
        // 다른 스레드가 렌더 스레드를 `waitIdle` 로 세운 채 부른다(`Engine::onMainWindowResize`) — 그동안 프레임 진행 상태는 이 스레드가 빌려 만진다.
        ScopedThreadRoleBorrow borrow{ _swapChain.getRenderThreadRole() };
        const bool             bIdle = waitForPreviousFrame();
        // 프레임 안에서 낸 비동기 컴퓨트 일은 프레임 펜스가 덮지만, 프레임 도중에 세웠으면 아직 돌 수 있다 — 끝날 때까지 기다린다.
        if ( ID3D12Fence* const pComputeFence = _asyncComputeQueue.getFence() )
            (void)waitForFenceValue( *pComputeFence, _asyncComputeQueue.getFenceValue(), "waitIdle: compute queue fence" );
        // 복사 큐는 프레임 펜스가 덮지 않는다(그래픽스 큐가 기다리기 전에 낸 복사가 남을 수 있다) — 컴퓨트와 같이 끝날 때까지 기다린다.
        if ( ID3D12Fence* const pCopyFence = _transferQueue.getCopyFence() )
            (void)waitForFenceValue( *pCopyFence, _transferQueue.getCopyFenceValue(), "waitIdle: copy queue fence" );
        retireCompletedTransfers(); // 그래픽스 큐 전송은 프레임 펜스보다 먼저 끝났고 복사 큐는 위에서 기다렸다 — 워터마크 · 스테이징 구간을 거둔다
        return bIdle;               // 제거된 장치는 끝났는지 모른다
    }

    unique_ptr<IRHICommandList> D3D12RHIDevice::createCommandList()
    {
        unique_ptr<D3D12RHICommandContext> list = make_unique<D3D12RHICommandContext>( this, D3D12_COMMAND_LIST_TYPE_DIRECT );
        if ( list->isValid() == false )
        {
            if ( isDeviceLost() == false ) // 잃은 장치면 acquireCommandListEntry 가 빈 쌍을 줬다
                SW_LOG_ERROR_ONCE_ID( "D3D12.D3D12RHIDeviceCreateCommandListFailedCreate", "D3D12RHIDevice::createCommandList: failed to create the native command list." );
            return nullptr;
        }
        return list;
    }

    ID3D12GraphicsCommandList4* D3D12RHIDevice::beginNextFrameSegment()
    {
        CommandListEntry entry = acquireCommandListEntry();
        if ( entry._list == nullptr || entry._allocator == nullptr )
            return nullptr;

        // 풀에서 나온 쌍은 이미 펜스를 통과했으므로 곧바로 Reset 해도 된다.
        if ( D3DInfoQueueUtil::isHrSuccess( entry._allocator->Reset(), "Reset" ) == false || D3DInfoQueueUtil::isHrSuccess( entry._list->Reset( entry._allocator.Get(), nullptr ), "Reset" ) == false )
            return nullptr;

        bindBindlessRootState( entry._list.Get() );

        ID3D12GraphicsCommandList4* pList = entry._list.Get();
        _listFrameSegment.push_back( std::move( entry ) );
        return pList;
    }

    void D3D12RHIDevice::executeCommandListInternal( IRHICommandList* pCmdList )
    {
        D3D12RHICommandContext* pNative = static_cast<D3D12RHICommandContext*>( pCmdList );
        if ( pNative == nullptr )
            return;
        if ( _commandQueue == nullptr || _pActiveFrameList == nullptr )
        {
            reportCommandListDropped( "no open frame stream - submit inside beginFrame/endFrame" );
            return;
        }
        ID3D12GraphicsCommandList* pList = pNative->getNativeCommandList();
        if ( pList == nullptr )
        {
            reportCommandListDropped( "the list holds no native command list" );
            return;
        }

        // 병렬로 기록한 리스트면 그 사이 앞 리스트가 옮긴 자원을 맞추는 배리어가 지금 조각의 끝에 들어간다.
        pNative->publishListStates( *_frameStreamContext );

        // 프레임 스트림을 이 지점에서 자르고 [지금까지의 조각][이 리스트] 순서로 모아 endFrame 에서 한 번에
        // 제출한다(Vulkan 과 같다). 같은 큐의 제출 순서가 곧 실행 순서다. 주의: 여기서 곧바로 ExecuteCommandLists 를
        // 부르면 프레임 스트림은 endFrame 에 제출되므로, 그래프보다 먼저 기록한 것(오프스크린 게임 RT 클리어 등)이
        // 그래프 뒤에 실행된다.
        //
        // 빈 조각은 자르지 않는다. 이 조각에 아무것도 기록되지 않았으면(레벨 배리어는 패스 리스트에 들어가므로
        // 레벨 사이가 그렇다) 패스 리스트만 넣고 조각은 열어 둔 채 다음 기록을 받는다. 그 조각은 뒤에 기록될
        // 것만 담으므로 뒤에 제출돼도 순서가 맞다. 잘라 내보내면 큐에 빈 리스트가 나가고 제출이 리스트당 ~7 us 다.
        const bool bSegmentEmpty = ( _frameStreamState._bRecordedAny == SW_FALSE );
        if ( bSegmentEmpty )
        {
            _listPendingSubmit.push_back( pList );
            submitPendingIfImmediate();
            return;
        }

        // Close 실패는 기록 중 잘못된 명령이 있었다는 뜻이다 — 제출하면 장치가 제거되므로 이유와 함께 멈춘다(아래 Close 도 같다). 네이티브 패스는 리스트를 넘지 못해 먼저 닫는다.
        _frameStreamContext->endRenderPass();
        D3DInfoQueueUtil::requireHr( _pActiveFrameList->Close(), "ID3D12GraphicsCommandList::Close (frame segment)" );
        freeOnlineBlocksDeferred( _frameStreamState );
        _listPendingSubmit.push_back( _pActiveFrameList );
        _listPendingSubmit.push_back( pList );
        submitPendingIfImmediate();
        openNextFrameSegment();
    }

    void D3D12RHIDevice::openNextFrameSegment()
    {
        ID3D12GraphicsCommandList4* pNextSegment = beginNextFrameSegment();
        // 못 열면 멈춘다 — 프레임 스트림 컨텍스트가 닫은 앞 세그먼트를 계속 가리켜 다음 기록이 그 리스트를 Reset 하거나 닫힌 리스트에 쓰고, 백버퍼를 PRESENT 로 옮기지 못한다.
        requireFrameSegment( pNextSegment != nullptr, "D3D12" );
        _pActiveFrameList = pNextSegment;

        // 새 리스트라 바인딩 캐시가 무효다. 뷰포트/시저도 다시 깔아준다.
        _frameStreamState.resetForRecording();
        _frameStreamState._bRecording = SW_TRUE;
        _frameStreamContext->rebindCommandList( pNextSegment );
        _frameStreamContext->beginRecording();
        setFullBackBufferViewport();
    }

    void D3D12RHIDevice::setFullBackBufferViewport()
    {
        constexpr float32       kMinDepth = 0.0f;
        constexpr float32       kMaxDepth = 1.0f;
        const RHIPhysicalExtent image     = _swapChain.getImageExtent();
        D3D12_VIEWPORT          viewport{};
        viewport.Width    = static_cast<float32>( image._width );
        viewport.Height   = static_cast<float32>( image._height );
        viewport.MinDepth = kMinDepth;
        viewport.MaxDepth = kMaxDepth;
        _pActiveFrameList->RSSetViewports( 1, &viewport );

        D3D12_RECT scissor{ 0, 0, static_cast<LONG>( image._width ), static_cast<LONG>( image._height ) };
        _pActiveFrameList->RSSetScissorRects( 1, &scissor );
    }

    void D3D12RHIDevice::submitPendingIfImmediate()
    {
        if ( _bImmediateSubmit == false || _listPendingSubmit.empty() )
            return;

        // 여기까지 기록된 구조 버퍼 갱신 복사가 이 리스트들보다 먼저 가야 한다. 앞에 끼운다. 실행까지 업로드 락을 쥔다 — 닫아서 대기열에 넣은 복사
        // 리스트를 실행 전에 다른 스레드의 갱신이 `Reset` 하면 그 복사가 사라진다.
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
        flushPendingUploads( false );
        _commandQueue->ExecuteCommandLists( static_cast<UINT>( _listPendingSubmit.size() ), _listPendingSubmit.data() );
        _listPendingSubmit.clear();
    }

    void D3D12RHIDevice::submitFrameJobNow()
    {
        if ( _commandQueue == nullptr || _pActiveFrameList == nullptr )
            return;
        // 조각에 기록한 것이 있으면 닫아 대기열 끝에 넣고 새 조각을 연다(빈 조각은 그대로 둔다 — `executeCommandList` 와 같은 규칙).
        const bool bSegmentHasJobs = _frameStreamState._bRecordedAny != SW_FALSE;
        if ( bSegmentHasJobs )
        {
            _frameStreamContext->endRenderPass();
            D3DInfoQueueUtil::requireHr( _pActiveFrameList->Close(), "ID3D12GraphicsCommandList::Close (frame segment, queue sync)" );
            freeOnlineBlocksDeferred( _frameStreamState );
            _listPendingSubmit.push_back( _pActiveFrameList );
        }
        // 구조 버퍼 복사가 앞에 끼고, 실행까지 업로드 락을 쥔다(submitPendingIfImmediate 와 같은 이유).
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
            flushPendingUploads( false );
            SW_PROFILE_SCOPE( "RT.QueueCut.execute" ); // 포크 · 조인마다 드는 제출 — 프레임 끝의 `RT.Present.submit.execute` 와 따로 센다
            if ( _listPendingSubmit.empty() == false )
                _commandQueue->ExecuteCommandLists( static_cast<UINT>( _listPendingSubmit.size() ), _listPendingSubmit.data() );
            _listPendingSubmit.clear();
        }
        if ( bSegmentHasJobs )
        {
            SW_PROFILE_SCOPE( "RT.QueueCut.openSegment" );
            openNextFrameSegment();
        }
    }

    unique_ptr<IRHICommandList> D3D12RHIDevice::createAsyncComputeCommandList()
    {
        if ( _asyncComputeQueue.isReady() == false )
            return IRHIDevice::createAsyncComputeCommandList(); // 능력이 거짓인 길 — 오류를 남기고 nullptr
        unique_ptr<D3D12RHICommandContext> list = make_unique<D3D12RHICommandContext>( this, D3D12_COMMAND_LIST_TYPE_COMPUTE );
        if ( list->isValid() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "D3D12.CreateAsyncComputeListFailed", "D3D12RHIDevice::createAsyncComputeCommandList: failed to create the native compute command list." );
            return nullptr;
        }
        return list;
    }

    RHIQueueSyncPoint D3D12RHIDevice::submitAsyncComputeInternal( IRHICommandList* pCmdList )
    {
        D3D12RHICommandContext* pNative = static_cast<D3D12RHICommandContext*>( pCmdList );
        if ( _asyncComputeQueue.isReady() == false )
            return IRHIDevice::submitAsyncComputeInternal( pCmdList );
        if ( pNative == nullptr || pNative->getNativeCommandList() == nullptr )
            return RHIQueueSyncPoint{};
        // 포크: 지금까지 넘긴 그래픽스 일(프레임 스트림 · 리스트 · 구조 버퍼 복사)을 큐에 내고 그 끝을 신호한다. 컴퓨트 큐는 그 신호를 기다린 뒤 이 리스트를 실행한다.
        // 버퍼는 ExecuteCommandLists 경계에서 COMMON 으로 돌아가므로(상태 감쇠) 큐 사이 소유권 이전이 따로 없다 — 텍스처는 생산자가 컴퓨트에서 쓸 상태로 넘겨 둔다.
        submitFrameJobNow();
        SW_PROFILE_SCOPE( "RT.QueueCut.computeSubmit" );
        return _asyncComputeQueue.submit( *_commandQueue.Get(), pNative->getNativeCommandList() );
    }

    void D3D12RHIDevice::waitForAsyncCompute( RHIQueueSyncPoint point )
    {
        if ( _asyncComputeQueue.isReady() == false )
        {
            IRHIDevice::waitForAsyncCompute( point );
            return;
        }
        if ( _asyncComputeQueue.needsWait( point ) == false )
            return;
        // 조인: 그 전 그래픽스 일은 기다리지 않게 먼저 큐에 낸다 — 포크와 조인 사이의 그래픽스 일이 컴퓨트와 겹친다.
        submitFrameJobNow();
        _asyncComputeQueue.waitOnGraphicsQueue( *_commandQueue.Get(), point );
    }

    void D3D12RHIDevice::flushPendingUploads( bool bExecuteNow )
    {
        if ( _commandQueue == nullptr )
            return;
        // 프레임 제출은 모두 이 함수를 거친다 — 여기서 복사 큐를 기다리면 뒤에 실행할 프레임 리스트가 복사 큐의 첫 업로드를 앞지르지 않는다.
        _transferQueue.waitForCopyQueue( *_commandQueue.Get() );
        SW_PROFILE_SCOPE( "RT.Upload.flush" ); // 기다리지 않고 제출만 한다
        if ( _openUploadSlotIndex.has_value() == false )
            return;
        StructuredUploadSlot& slot = _arrStructuredUploadSlot[*_openUploadSlotIndex];
        _openUploadSlotIndex.reset();
        D3DInfoQueueUtil::requireHr( slot._copyCommandList->Close(), "ID3D12GraphicsCommandList::Close (structured upload)" );
        // 이 얼로케이터의 기록이 모두 끝났다고 믿어도 되는 펜스는 이 제출 뒤 첫 Signal 이다. 주의: 리스트를 열 때 적으면, 프레임 제출 뒤 ·
        // Signal 전에 연 복사(다음 프레임에 제출된다)가 한 프레임 이른 펜스를 달고, 세 프레임 뒤 그 펜스만 기다리고 얼로케이터를 Reset 한다 —
        // `_resetFence` 가 막으려는 "실행 중 Reset" 그대로다. 부르는 쪽은 업로드 락을 쥐고 있고, 실행은 다음 Signal 보다 먼저다.
        slot._resetFence = _frameFenceRing.getRecordingSerial();
        if ( bExecuteNow )
        {
            ID3D12CommandList* arrList[] = { slot._copyCommandList.Get() };
            _commandQueue->ExecuteCommandLists( 1, arrList );
        }
        else
        {
            // 프레임 리스트 앞에 넣는다. 큐 순서가 실행 순서다.
            _listPendingSubmit.insert( _listPendingSubmit.begin(), slot._copyCommandList.Get() );
        }
    }

    void D3D12RHIDevice::retireFrameCopies()
    {
        for ( StructuredUploadSlot& slot : _arrStructuredUploadSlot )
        {
            if ( slot._bFrameCopies == SW_FALSE )
                continue;
            slot._bFrameCopies = SW_FALSE;
            slot._resetFence   = _frameFenceRing.getRecordingSerial(); // 이 제출 뒤 첫 Signal 이 복사의 끝을 덮는다(`flushPendingUploads` 와 같은 까닭)
        }
    }

    bool D3D12RHIDevice::debugRemoveDevice()
    {
        Microsoft::WRL::ComPtr<ID3D12Device5> device5;
        if ( _device == nullptr || FAILED( _device.As( &device5 ) ) )
            return false;
        SW_LOG_WARNING_ID( "D3D12.RemovingD3D12DeviceRequest", "Removing the D3D12 device on request (rhi.removeDevice) - every later GPU call fails as after a TDR" );
        // 표시를 제거보다 먼저 한다. 렌더 스레드가 기록 중이면 제거와 표시 사이에 실패한 호출이 잃지 않은 장치의 결함처럼 오류를 남긴다. 표시 뒤로는 제출 진입이 Rejected 를 준다.
        reportDeviceLost( "rhi.removeDevice" );
        device5->RemoveDevice();
        return true;
    }

    bool D3D12RHIDevice::pollDeviceRemoved()
    {
        if ( _device == nullptr || SUCCEEDED( _device->GetDeviceRemovedReason() ) )
            return false;
        reportDeviceLost( "GetDeviceRemovedReason" );
        return true;
    }

    bool D3D12RHIDevice::pollDeviceLost()
    {
        return _transferSerials.isLost() || pollDeviceRemoved();
    }

    bool D3D12RHIDevice::waitForPreviousFrame()
    {
        const bool bNoFence = _fence == nullptr || _idleFence == nullptr;
        if ( _commandQueue == nullptr || bNoFence )
            return false;

        if ( pollDeviceRemoved() )
            return false;

        // 업로드 내보내기와 Signal · 올리기를 한 락 안에서 한다(`_fence` 의 설명). 기다리는 것은 락 밖에서다.
        // 프레임 스트림이 기록 중이면 시리얼을 올리지 않는다. 기록 칸(`getRecordingSlot`)이 프레임 도중에 바뀌면 얼로케이터 · 상수 버퍼 칸이 어긋나므로 유휴 펜스로 큐 끝을 기다린다.
        const bool         bRecording = _frameStreamState._bRecording != SW_FALSE;
        ID3D12Fence* const pWaitFence = bRecording ? _idleFence.Get() : _fence.Get();
        UINT64             fenceToWait{ 0 };
        HRESULT            signalHr{ S_OK };
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
            flushPendingUploads( true );
            fenceToWait = bRecording ? ++_idleFenceValue : _frameFenceRing.getRecordingSerial();
            signalHr    = _commandQueue->Signal( pWaitFence, fenceToWait );
            if ( bRecording == false )
                (void)_frameFenceRing.markSubmitted();
        }

        if ( FAILED( signalHr ) )
        {
            SW_LOG_ERROR_ID( "D3D12.FenceSignalFailedHr", "Fence Signal failed hr=0x%# (DeviceRemoved=0x%#)",
                             static_cast<uint32>( signalHr ),
                             static_cast<uint32>( _device ? _device->GetDeviceRemovedReason() : S_OK ) );
            return false;
        }

        if ( waitForFenceValue( *pWaitFence, fenceToWait, "waitForPreviousFrame" ) == false )
            return false;
        _frameFenceRing.markAllCompleted(); // 큐는 낸 차례대로 실행한다 — 방금 Signal 이 지났으면 앞서 낸 프레임도 모두 끝났다

        if ( pollDeviceRemoved() )
            return false;
        _swapChain.selectNextImage();
        return true;
    }

    void D3D12RHIDevice::prepareRecordingSlot()
    {
        if ( _fence == nullptr )
            return;

        if ( pollDeviceRemoved() )
            return;

        // 기록 칸을 앞 프레임이 아직 쓰면 그 프레임의 펜스 값(= 시리얼)을 기다린다. 기다리지 못했으면(시한 · 장치 제거) 칸을 GPU 가 아직 읽을 수 있어
        // 얼로케이터 Reset · 상수 버퍼 칸 채우기를 하지 않는다.
        const bool bSlotFree = _frameFenceRing.waitForRecordingSlot( [this]( uint32 /*slot*/, uint64 busySerial )
        {
            return waitForFenceValue( *_fence.Get(), busySerial, "beginFrame: frame ring slot" );
        } );
        if ( bSlotFree == false )
            return;
        // 칸의 GPU 사용이 끝났다. 값이 바뀔 때만 쓰는 상수버퍼 가운데 이 칸이 옛 값인 것을 채운다.
        fillConstantBufferSlot();
        flushBindlessRingSlot();
    }

    bool D3D12RHIDevice::waitForFenceValue( ID3D12Fence& fence, uint64 fenceValue, const utf8* pWhat )
    {
        if ( fence.GetCompletedValue() >= fenceValue )
            return true;
        // 이벤트는 기다리는 호출마다 만든다. 렌더 스레드(링 슬롯 · 이전 프레임)와 다른 스레드(업로드 슬롯의 얼로케이터)가 동시에 기다리는데, 장치의
        // 자동 리셋 이벤트 하나를 나눠 쓰면 먼저 끝난 쪽의 신호를 다른 쪽이 가져가 아직 오지 않은 펜스를 지났다고 믿고 쓰는 중인 얼로케이터를 Reset 한다.
        const ScopedWindowsHandle ownedFenceEvent{ CreateEventW( nullptr, FALSE, FALSE, nullptr ) };
        const HANDLE              fenceEvent = ownedFenceEvent.get();
        if ( fenceEvent == nullptr )
        {
            SW_LOG_ERROR_ID( "D3D12.FenceWaitFailedCreateEventW", "Fence %# wait failed: CreateEventW returned null (GetLastError=%#)", fenceValue, static_cast<uint32>( GetLastError() ) );
            return false;
        }
        if ( FAILED( fence.SetEventOnCompletion( fenceValue, fenceEvent ) ) )
            return pollDeviceRemoved() == false && fence.GetCompletedValue() >= fenceValue;
        // 장치가 제거되면 모든 펜스가 UINT64_MAX 로 신호돼 이벤트도 깨어난다(ID3D12Device::GetDeviceRemovedReason 문서). 그래서 깨어난 뒤에도 제거 사유를 묻는다 —
        // 제거된 장치의 펜스 값은 GPU 가 그 지점을 지났다는 뜻이 아니다.
        return waitForGPU( pWhat, [this, &fence, fenceValue, fenceEvent]( Duration slice )
        {
            const bool bDone = WaitForSingleObject( fenceEvent, static_cast<DWORD>( slice.toMilliseconds() ) ) == WAIT_OBJECT_0 || fence.GetCompletedValue() >= fenceValue;
            if ( pollDeviceRemoved() )
                return RHIFenceWaitStep::DeviceLost;
            return bDone ? RHIFenceWaitStep::Reached : RHIFenceWaitStep::Pending;
        } );
    }

    void D3D12RHIDevice::signalCurrentFrame()
    {
        if ( _commandQueue == nullptr || _fence == nullptr )
            return;

        if ( pollDeviceRemoved() )
            return;

        // Signal 과 올리기를 업로드 락 안에서 한 덩어리로 한다. 다른 스레드의 업로드가 그 사이에 기록 시리얼을 읽고 복사를 실행하면
        // 복사는 Signal 뒤에 나가는데 앞 값을 받아, 그 펜스를 기다린 얼로케이터 Reset 이 아직 도는 복사를 지운다(`_fence` 의 설명).
        UINT64  fenceToSignal{ 0 };
        HRESULT signalHr{ S_OK };
        {
            scoped_lock<mutex> uploadLock{ _uploadSlotMutex };
            fenceToSignal = _frameFenceRing.getRecordingSerial();
            signalHr      = _commandQueue->Signal( _fence.Get(), fenceToSignal );
            (void)_frameFenceRing.markSubmitted();
        }
        if ( FAILED( signalHr ) )
        {
            SW_LOG_ERROR_ONCE_ID( "D3D12.FenceSignalFailedHr2", "Fence Signal failed hr=0x%#", static_cast<uint32>( signalHr ) );
            return;
        }
        const uint64 completedFence = _fence->GetCompletedValue();
        _frameFenceRing.markCompleted( completedFence );
        releaseCompletedFrames();
        _onlineBlockPool.recycleCompleted( completedFence );
        // 프레임을 돌리는 동안 폴링하는 쪽이 없어도 끝난 전송의 작업 · 스테이징 구간 · 전송을 기다리던 해제가 돌아오게 한다(기다리지 않는다).
        retireCompletedTransfers();
    }

    ID3D12CommandAllocator* D3D12RHIDevice::currentAllocator()
    {
        return _arrCommandAllocator[_frameFenceRing.getRecordingSlot()].Get();
    }

    D3D12RHIDevice::CommandListEntry D3D12RHIDevice::acquireCommandListEntry( D3D12_COMMAND_LIST_TYPE type )
    {
        // 반환 대상은 이 하나다. 이름 있는 반환 객체가 여럿이면 NRVO 가 걸리지 않아
        // 반환할 때마다 엔트리(ComPtr 두 개)가 복사된다.
        CommandListEntry entry;
        entry._type = type;
        {
            scoped_lock<mutex>        lock{ _commandListPoolMutex };
            vector<CommandListEntry>& listFree = ( type == D3D12_COMMAND_LIST_TYPE_COMPUTE ) ? _listFreeComputeCmdListEntry : _listFreeCmdListEntry;
            if ( listFree.empty() == false )
            {
                entry = std::move( listFree.back() );
                listFree.pop_back();
                return entry;
            }
        }

        SW_PROFILE_SCOPE( "RT.CommandList.create" ); // 여유분(`refillSpareCommandLists`)이 모자라 기록 · 제출하는 스레드가 만드는 시간
        entry = createCommandListEntry( type );
        return entry;
    }

    uint32 D3D12RHIDevice::countMissingSpareCommandListsInternal( uint32 recordedListCount ) const
    {
        // 리스트 하나를 낼 때마다 그 앞의 프레임 스트림을 닫고 새 조각을 열어 쌍이 하나 더 든다(`executeCommandListInternal`).
        constexpr uint32   kEntriesPerList = 2;
        const uint32       spareCount      = recordedListCount * kEntriesPerList;
        scoped_lock<mutex> lock{ _commandListPoolMutex };
        const uint32       freeCount = static_cast<uint32>( _listFreeCmdListEntry.size() );
        return freeCount < spareCount ? spareCount - freeCount : 0u;
    }

    void D3D12RHIDevice::createSpareCommandListsInternal( uint32 listCount )
    {
        for ( uint32 index = 0; index < listCount; ++index )
        {
            CommandListEntry entry = createCommandListEntry( D3D12_COMMAND_LIST_TYPE_DIRECT );
            if ( entry._list == nullptr )
                return; // 장치를 잃었거나 만들지 못했다(까닭은 `createCommandListEntry` 가 남겼다)
            scoped_lock<mutex> lock{ _commandListPoolMutex };
            _listFreeCmdListEntry.push_back( std::move( entry ) );
        }
    }

    D3D12RHIDevice::CommandListEntry D3D12RHIDevice::createCommandListEntry( D3D12_COMMAND_LIST_TYPE type )
    {
        CommandListEntry entry; // 반환 대상은 이 하나다(`acquireCommandListEntry` 와 같은 이유)
        entry._type = type;

        // 생성 직후의 리스트는 열린 상태라 바로 Close 해 둔다
        // (beginCommandList 가 Reset 으로 다시 연다).
        // 잃은 장치로는 만들지 않는다. 다시 만들기가 프레임 끝에 장치를 바꾸고, 그때까지 빈 쌍을 받은 기록은 버려진다(언리얼 GIsGPUCrashed 뒤의 RHI 와 같다).
        if ( _device == nullptr || pollDeviceLost() )
            return entry;

        // HRESULT 를 여기서 남긴다. 부르는 쪽은 "생성 실패" 한 줄만 남기므로 원인(메모리 부족인지 디바이스 제거인지)은 여기서만 보인다.
        // 위 확인 뒤에 제거됐으면 실패는 손실의 결과다. pollDeviceLost 가 손실을 한 입구(reportDeviceLost)로 알리고 여기서는 남기지 않는다.
        const HRESULT allocHr = _device->CreateCommandAllocator( type, IID_PPV_ARGS( entry._allocator.GetAddressOf() ) );
        if ( FAILED( allocHr ) )
        {
            if ( pollDeviceLost() == false )
            {
                SW_LOG_ERROR_ONCE_ID( "D3D12.AcquireCommandListEntryCreateCommandAllocatorFailedHr", "acquireCommandListEntry: CreateCommandAllocator failed hr=0x%# removed=0x%# pooled=%#",
                                      static_cast<uint32>( allocHr ),
                                      static_cast<uint32>( _device->GetDeviceRemovedReason() ),
                                      static_cast<uint32>( _commandListEntryCreated ) );
            }
            flushDebugMessages( "acquireCommandListEntry" );
            entry = CommandListEntry{};
            return entry;
        }
        const HRESULT listHr = _device->CreateCommandList( 0, type, entry._allocator.Get(), nullptr,
                                                           IID_PPV_ARGS( entry._list.GetAddressOf() ) );
        if ( FAILED( listHr ) )
        {
            if ( pollDeviceLost() == false )
            {
                SW_LOG_ERROR_ONCE_ID( "D3D12.AcquireCommandListEntryCreateCommandListFailedHr", "acquireCommandListEntry: CreateCommandList failed hr=0x%# removed=0x%# pooled=%#",
                                      static_cast<uint32>( listHr ),
                                      static_cast<uint32>( _device->GetDeviceRemovedReason() ),
                                      static_cast<uint32>( _commandListEntryCreated ) );
            }
            entry = CommandListEntry{};
            return entry;
        }
        const uint32 entryIndex = _commandListEntryCreated++;
        utf16        arrName[constant::buffer::kMax64]{};
        (void)swprintf_s( arrName, L"PoolAllocator%u", entryIndex );
        entry._allocator->SetName( arrName );
        (void)swprintf_s( arrName, L"PoolList%u", entryIndex );
        entry._list->SetName( arrName );
        // 빈 리스트 닫기가 실패하면 장치가 쓸 수 없는 상태다 — 빈 쌍을 돌려줘 부르는 쪽이 생성 실패로 다룬다.
        if ( D3DInfoQueueUtil::isHrSuccess( entry._list->Close(), "ID3D12GraphicsCommandList::Close (pool entry)" ) == false )
            entry = CommandListEntry{};
        return entry;
    }

    void D3D12RHIDevice::releaseCommandListEntryDeferred( CommandListEntry&& entry )
    {
        if ( entry._list == nullptr || entry._allocator == nullptr )
            return;

        // 제출 직후 리스트 객체가 사라져도 GPU 는 아직 이 얼로케이터의 커맨드 메모리를 읽고 있다.
        // 해제 큐에 실어 현재 펜스가 통과한 뒤에야 재사용 풀로 돌려보낸다. 그래야 다음 사용자가
        // Reset 해도 안전하다.
        // 컴퓨트 큐 쌍도 같은 프레임 펜스를 기다린다 — 프레임 끝이 컴퓨트 큐의 일을 모두 기다린 뒤 프레임 펜스를 신호한다(`endFrameInternal`).
        // 람다는 인라인 버퍼에 담겨 힙 할당이 없다. 쌍은 이동으로 넘겨 ComPtr 의 AddRef · Release 를 줄이고, 콜백은 한 번만 불리므로 풀에도 이동으로 넣는다.
        enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [this, entry = std::move( entry )]() mutable
        {
            scoped_lock<mutex> lock{ _commandListPoolMutex };
            if ( entry._type == D3D12_COMMAND_LIST_TYPE_COMPUTE )
                _listFreeComputeCmdListEntry.push_back( std::move( entry ) );
            else
                _listFreeCmdListEntry.push_back( std::move( entry ) );
        } ) );
    }

    uint32 D3D12RHIDevice::getTimestampSlotCount() const
    {
        return ( _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampHeap != nullptr && _timestampFrequency != 0 )
                 ? constant::render::kMaxGPUTimestampSlot
                 : 0u;
    }

    bool D3D12RHIDevice::readGPUClockNanos( int64& outGPUNanos )
    {
        outGPUNanos = 0;
        if ( _commandQueue == nullptr )
            return false;
        uint64 frequency = _timestampFrequency;
        if ( frequency == 0 && FAILED( _commandQueue->GetTimestampFrequency( &frequency ) ) )
            return false;
        if ( frequency == 0 )
            return false;
        // 큐의 GPU 시계와 CPU 시계를 한 순간에 읽는다(기다리지 않는다). GPU 값만 쓴다 — CPU 쪽은 Tracy 가 자기 시계로 찍는다.
        uint64 gpuTick{ 0 };
        uint64 cpuTick{ 0 };
        if ( FAILED( _commandQueue->GetClockCalibration( &gpuTick, &cpuTick ) ) )
            return false;
        outGPUNanos = RHITimestampFrame::convertTickToNanos( gpuTick, constant::time::kNanosecondsPerSecond / static_cast<float64>( frequency ) );
        return true;
    }

    void D3D12RHIDevice::ensureTimestampResources()
    {
        const bool bTimestampResourcesNotNeeded = _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE || _timestampHeap != nullptr || _device == nullptr ||
                                                  _commandQueue == nullptr;
        if ( bTimestampResourcesNotNeeded )
            return;

        UINT64 frequency{ 0 };
        if ( FAILED( _commandQueue->GetTimestampFrequency( &frequency ) ) || frequency == 0 )
            return;

        D3D12_QUERY_HEAP_DESC heapDesc{};
        heapDesc.Type  = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        heapDesc.Count = constant::render::kMaxGPUTimestampSlot * constant::render::kMaxFrameCountInFlight;
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateQueryHeap( &heapDesc, IID_PPV_ARGS( &_timestampHeap ) ), "CreateQueryHeap" ) == false )
            return;

        // 읽기 전용 버퍼 하나에 링 전체 분량을 담는다. 슬롯마다 구간이 겹치지 않는다.
        const D3D12_RESOURCE_DESC bufferDesc = D3D12RHIResourcePreset::makeBufferDesc( sizeof( uint64 ) * heapDesc.Count );
        if ( createResource( D3D12_HEAP_TYPE_READBACK, bufferDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, L"TimestampReadback", _timestampReadback ) == false )
        {
            _timestampHeap.Reset();
            return;
        }
        _timestampFrequency    = frequency;
        const bool bComparable = measureComputeQueueClock( frequency );
        if ( bComparable )
            SW_LOG_INFO_ID( "D3D12.ComputeTimestampClock", "Async compute pass timings are on: compute queue ticks move by %# to the direct queue clock (%# ticks/s)", _computeClockOffsetTick, frequency );
        _bComputeTimestampComparable.store( bComparable ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    bool D3D12RHIDevice::measureComputeQueueClock( uint64 directFrequency )
    {
        const bool bNoQueue = _asyncComputeQueue.isReady() == false || _commandQueue == nullptr;
        if ( bNoQueue || directFrequency == 0 )
            return false;
        // 표본의 중앙값에 남는 호출 잡음보다 넉넉한 어긋남은 같은 시계로 본다 — 잡음을 패스 시간에 더하지 않는다.
        constexpr Duration kSameClockTolerance = Duration::fromMicroseconds( 100 );
        UINT64             computeFrequency{ 0 };
        if ( FAILED( _asyncComputeQueue.getQueue()->GetTimestampFrequency( &computeFrequency ) ) || computeFrequency != directFrequency )
        {
            SW_LOG_INFO_ID( "D3D12.ComputeTimestampFrequency", "Async compute pass timings are off: the compute queue timestamp frequency (%#) differs from the direct queue (%#)",
                            computeFrequency, directFrequency );
            return false;
        }
        // GetClockCalibration 의 CPU 눈금은 QueryPerformanceCounter 값이라 MonotonicClock 의 Windows 카운터와 눈금이 같다.
        const int64 cpuFrequency = MonotonicClock::getCountsPerSecond();
        if ( cpuFrequency <= 0 )
            return false;
        RHITimestampFrame::QueueClockSample arrSample[RHITimestampFrame::kQueueClockSampleCount]{};
        for ( RHITimestampFrame::QueueClockSample& outSample : arrSample )
        {
            UINT64     directGPUTick{ 0 };
            UINT64     directCPUTick{ 0 };
            UINT64     computeGPUTick{ 0 };
            UINT64     computeCPUTick{ 0 };
            const bool bSampled = SUCCEEDED( _commandQueue->GetClockCalibration( &directGPUTick, &directCPUTick ) ) &&
                                  SUCCEEDED( _asyncComputeQueue.getQueue()->GetClockCalibration( &computeGPUTick, &computeCPUTick ) );
            if ( bSampled == false )
                return false;
            outSample = RHITimestampFrame::QueueClockSample{ directGPUTick, directCPUTick, computeGPUTick, computeCPUTick };
        }
        _computeClockOffsetTick = RHITimestampFrame::computeComputeQueueTickOffset( arrSample, directFrequency, static_cast<uint64>( cpuFrequency ), kSameClockTolerance );
        _computeClockAgeFrames  = 0;
        return true;
    }

    void D3D12RHIDevice::collectTimestampsForSlot()
    {
        // 이 슬롯은 방금 펜스를 통과했다. 지난번 이 슬롯에 적은 값이 GPU 에서 이미 끝나 있다.
        _timestampFrame._listMicro.clear();
        const GPUTimestampSlotMask writtenMask         = _timestampRing.getSlotMask( _frameFenceRing.getRecordingSlot() );
        const bool                 bNoTimestampsToRead = _timestampReadback == nullptr || _timestampFrequency == 0 || writtenMask.any() == false;
        if ( bNoTimestampsToRead )
            return;

        const uint32 base       = getTimestampBase();
        const size_t byteOffset = sizeof( uint64 ) * base;
        D3D12_RANGE  range{ byteOffset, byteOffset + sizeof( uint64 ) * constant::render::kMaxGPUTimestampSlot };

        void* pMapped{ nullptr };
        if ( D3DInfoQueueUtil::isHrSuccess( _timestampReadback->Map( 0, &range, &pMapped ), "ID3D12Resource::Map (timestamp readback)" ) == false || pMapped == nullptr )
            return;

        // DX12 는 쿼리 힙을 리셋하지 않는다. 안 적은 칸에는 지난 사이클의 값이 그대로 남는다.
        // 그래서 어느 칸이 이번 것인지 비트로 가려야 한다. 안 그러면 건너뛴 패스가 0us 로 보고된다.
        uint64 arrTick[constant::render::kMaxGPUTimestampSlot]{};
        Memory::copy( arrTick, static_cast<const uint8*>( pMapped ) + byteOffset, sizeof( arrTick ) );
        // 컴퓨트 큐의 시계가 다른 장치는 그 큐의 틱을 직접 큐 시계로 옮긴다(같은 장치는 0 이라 할 일이 없다).
        const GPUTimestampSlotMask& computeQueueMask = _timestampRing.getComputeQueueMask( _frameFenceRing.getRecordingSlot() );
        if ( _computeClockOffsetTick != 0 && computeQueueMask.any() )
        {
            constexpr uint32 kResyncFrameInterval = 240; // 시계가 흐르는 속도에 비해 드물고, 호출 비용(커널 열 번)이 프레임에 묻히는 간격
            if ( ++_computeClockAgeFrames >= kResyncFrameInterval )
                (void)measureComputeQueueClock( _timestampFrequency ); // 못 재면 지난 값을 그대로 쓴다
            for ( uint32 slotIndex = 0; slotIndex < constant::render::kMaxGPUTimestampSlot; ++slotIndex )
            {
                if ( computeQueueMask.test( slotIndex ) )
                    arrTick[slotIndex] += static_cast<uint64>( _computeClockOffsetTick ); // 부호는 2 의 보수 덧셈이 지킨다
            }
        }
        // 그래서 writtenMask 가 곧 준비 비트다. 이 슬롯은 방금 펜스를 통과했다.
        RHITimestampFrame::tryResolve( arrTick, writtenMask, computeQueueMask, constant::time::kNanosecondsPerSecond / static_cast<float64>( _timestampFrequency ),
                                       _timestampFrame );

        const D3D12_RANGE emptyRange{ 0, 0 };
        _timestampReadback->Unmap( 0, &emptyRange );
    }

    void D3D12RHIDevice::collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const
    {
        _bindless.collectOccupancy( outValue );
    }

    void D3D12RHIDevice::beginFrameInternal()
    {
        _pipelineLibrary.saveIfDue();
        if ( _frameStreamState._bRecording == SW_FALSE )
        {
            prepareRecordingSlot();
            _allocator->SetCurrentFrameIndex( static_cast<UINT>( _frameFenceRing.getRecordingSerial() ) ); // 예산을 다시 읽는다
            D3D12MA::Budget localBudget{};
            D3D12MA::Budget nonLocalBudget{};
            _allocator->GetBudget( &localBudget, &nonLocalBudget );
            SW_PROFILE_COUNT( "RT.DX12.allocationCount", localBudget.Stats.BlockCount + nonLocalBudget.Stats.BlockCount ); // 살아 있는 힙 + 커밋 자원(Vulkan 의 RT.Vulkan.allocationCount 자리)
            // 여기가 타임스탬프를 읽는 유일한 안전한 자리다. 이 슬롯의 펜스를 방금 통과했으므로
            // 지난번 이 슬롯에 적은 값이 GPU 에서 끝나 있다. 기다리지 않으니 파이프라인이 안 멈춘다.
            ensureTimestampResources();
            collectTimestampsForSlot();
            _timestampRing.beginFrame( _frameFenceRing.getRecordingSlot() );
            // 프레임 스트림은 세그먼트로 나뉜다. 첫 세그먼트는 디바이스 소유 리스트를 그대로 쓰고,
            // 커맨드 리스트가 제출될 때마다 executeCommandList 가 잘라 새 세그먼트를 연다.
            _listPendingSubmit.clear();
            ID3D12CommandAllocator* pAllocator = currentAllocator();
            if ( pAllocator == nullptr || _commandList == nullptr )
                return;
            // 디바이스가 제거된 상태에서는 Reset() 이 실패해 커맨드 리스트가 여전히 closed 로 남는다.
            // 그것을 무시하고 _bRecording=1 로 넘어가면 이후의 모든 커맨드 리스트 호출이 "closed command
            // list" 에러를 매번 뱉으며 프레임마다 반복 폭주하게 된다. 실패하면 이번 프레임을 건너뛴다.
            if ( D3DInfoQueueUtil::isHrSuccess( pAllocator->Reset(), "Reset" ) == false || D3DInfoQueueUtil::isHrSuccess( _commandList->Reset( pAllocator, nullptr ), "Reset" ) == false )
                return;
            _frameStreamState.resetForRecording(); // 새 리스트라 PSO · 슬롯 테이블은 첫 드로우가 다시 굳힌다
            _frameStreamState._bRecording = SW_TRUE;
            _pActiveFrameList             = _commandList.Get();
            _frameThreadID.store( ThreadUtil::getCurrentThreadID(), std::memory_order_relaxed );
            _frameStreamContext->rebindCommandList( _pActiveFrameList );
            _frameStreamContext->beginRecording();
            bindBindlessRootState( _pActiveFrameList );
        }
        _swapChain.selectNextImage();

        // resize() 가 ResizeBuffers 실패로 일찍 반환하면 백버퍼가 비워진 채로 남는다. 그 상태로
        // 계속 진행하면 null 리소스가 배리어에 들어간다. 디바이스가 이미 맛이 간 프레임이므로
        // 이번 프레임은 조용히 건너뛴다.
        if ( _swapChain.isBackBufferReady() == false )
            return;

        // 백버퍼 바인딩(RENDER_TARGET 배리어 + OMSetRenderTargets + Clear)은 여기서 하지 않는다.
        // beginFrame 은 프레임 수명주기 전용이고, 백버퍼 타깃팅은 RenderThread 가 여는 beginRenderPass(`kRHIBackBufferTexture`) 가
        // 배리어까지 포함해 명시적으로 한다. 뷰포트/시저는 기본값으로 남긴다.
        setFullBackBufferViewport();
    }

    // 길이를 나누지 않는다: 닫기 · 타임스탬프 해석 · 제출 · 펜스 · Present 의 프레임 끝 순서가 곧 뜻이고,
    // 업로드 리스트를 프레임 리스트 앞에 끼우는 규칙이 한곳에 있어야 한다.
    void D3D12RHIDevice::endFrameInternal( bool bVsync, bool bPresent )
    {
        // 열린 렌더 패스는 공용 `IRHIDevice::endFrame` 이 이미 닫았다(아래 Present 전이 · 타임스탬프 Resolve 는 패스 밖의 일이다).
        if ( bPresent )
        {
            _swapChain.transitionTo( _pActiveFrameList, _swapChain.getTrackedState(), D3D12_RESOURCE_STATE_PRESENT );
            for ( D3D12RHISwapChain* pWindow : _windowSwapChains.getFrameList() )
            {
                pWindow->transitionTo( _pActiveFrameList, pWindow->getTrackedState(), D3D12_RESOURCE_STATE_PRESENT );
            }
        }

        // Present 의 300 us 가 어디로 가는지 측정하려고 닫기 · 제출 / DXGI Present / 펜스 신호 · 다음 이미지로 나눠 측정한다.
        {
            SW_PROFILE_SCOPE( "RT.Present.submit" );
            static const uint32 s_slotSubmitListCount = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerScope( "RT.Present.submit.listCount" );
            if ( _frameStreamState._bRecording != SW_FALSE && _pActiveFrameList != nullptr )
            {
                SW_PROFILE_SCOPE( "RT.Present.submit.close" );
                // 구간 전체를 읽기 버퍼로 옮긴다. 32 칸이면 256 바이트라 옮기는 값이 사실상 공짜고,
                // 어느 칸이 이번 것인지는 비트로 따로 굳혀 둔다(안 적은 칸에는 지난 사이클 값이 남아 있다).
                // 슬롯 번호는 패스 인덱스로 고정이라 병렬 기록에도 경쟁이 없다.
                const GPUTimestampSlotMask writtenMask              = _timestampRing.closeFrame( _frameFenceRing.getRecordingSlot() );
                const bool                 bShouldResolveTimestamps = _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampHeap != nullptr && _timestampReadback != nullptr &&
                                                                      writtenMask.any();
                if ( bShouldResolveTimestamps )
                {
                    // 적힌 칸의 연속 구간만 옮긴다. 한 번도 적지 않은 칸을 Resolve 하면 디버그 레이어 오류(1319 "Cannot Resolve query that has never been performed")다.
                    const uint32 base = getTimestampBase();
                    uint32       slot = 0;
                    while ( slot < constant::render::kMaxGPUTimestampSlot )
                    {
                        if ( writtenMask.test( slot ) == false )
                        {
                            ++slot;
                            continue;
                        }
                        const uint32 runStart = slot;
                        while ( slot < constant::render::kMaxGPUTimestampSlot && writtenMask.test( slot ) )
                        {
                            ++slot;
                        }
                        _pActiveFrameList->ResolveQueryData( _timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + runStart, slot - runStart,
                                                             _timestampReadback.Get(), sizeof( uint64 ) * ( base + runStart ) );
                    }
                }
                D3DInfoQueueUtil::requireHr( _pActiveFrameList->Close(), "ID3D12GraphicsCommandList::Close (end frame)" );
                _listPendingSubmit.push_back( _pActiveFrameList );
                _frameStreamState._bRecording = SW_FALSE;
                freeOnlineBlocksDeferred( _frameStreamState );
            }

            // 열어 둔 구조 버퍼 갱신 복사 리스트를 프레임 리스트 앞에 끼우고 한 번에 제출한다. 실행까지 업로드 락을 쥔다 — 닫아서 대기열에 넣은 복사
            // 리스트를 실행 전에 다른 스레드의 갱신이 `Reset` 하면 GPUScene 복사가 사라진다(submitPendingIfImmediate 와 같은 이유).
            // 텍스처 전송은 제출 때 이미 큐에 나갔다 — 이 프레임 리스트들보다 먼저 실행된다(계약 3).
            // 아직 기다리지 않은 비동기 컴퓨트 일이 있으면 마지막 그래픽스 일 앞에서 기다린다 — 뒤의 프레임 펜스 하나가 두 큐의 끝을 덮어야
            // 컴퓨트 리스트 얼로케이터와 지연 해제가 프레임 펜스로 충분하다.
            _asyncComputeQueue.waitForRemaining( *_commandQueue.Get() );
            {
                const ScopedDeferredLog deferredLog;
                scoped_lock<mutex>      uploadLock{ _uploadSlotMutex };
                flushPendingUploads( false );

                // 프레임 세그먼트와 패스 리스트를 기록 순서 그대로 한 번에 제출한다.
                if ( _listPendingSubmit.empty() == false && _commandQueue != nullptr )
                {
                    SW_PROFILE_SCOPE( "RT.Present.submit.execute" );
                    engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().addCount( s_slotSubmitListCount, _listPendingSubmit.size() );
                    _commandQueue->ExecuteCommandLists( static_cast<UINT>( _listPendingSubmit.size() ),
                                                        _listPendingSubmit.data() );
                }
                _listPendingSubmit.clear();
                retireFrameCopies();
            }
            _pActiveFrameList = nullptr;
        }
        _frameThreadID.store( thread::id{}, std::memory_order_relaxed );

        // 빌려 쓴 추가 세그먼트는 이번 프레임 펜스를 통과한 뒤 풀로 돌아간다.
        for ( CommandListEntry& segment : _listFrameSegment )
        {
            releaseCommandListEntryDeferred( std::move( segment ) );
        }
        _listFrameSegment.clear();

        if ( bPresent )
        {
            HRESULT presentHr = S_OK;
            {
                SW_PROFILE_SCOPE( "RT.Present.present" );
                presentHr = _swapChain.present( bVsync );
                // 이 프레임에 그린 다른 창도 같은 제출 뒤에 표시한다(Godot 의 execute_and_present 가 여러 스왑체인을 함께 내는 자리).
                for ( D3D12RHISwapChain* pWindow : _windowSwapChains.getFrameList() )
                {
                    const HRESULT windowHr = pWindow->present( bVsync );
                    if ( FAILED( windowHr ) )
                        SW_LOG_ERROR_ONCE_ID( "D3D12.WindowPresentFailedHr", "Present of a window swap chain failed hr=%#", static_cast<uint32>( windowHr ) );
                    pWindow->markPresented();
                }
            }
            if ( FAILED( presentHr ) )
            {
                const HRESULT removed = _device->GetDeviceRemovedReason();
                // Present 가 장치 제거 · 리셋으로 실패하면(DXGI_ERROR_DEVICE_REMOVED / DEVICE_RESET) 전송 손실로 표시한다. 디버그 전용인 flushDebugMessages 에 맡기지 않는다.
                const bool bPresentLostDevice = presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET || FAILED( removed );
                // 장치 손실은 reportDeviceLost 한 입구(RHI.DeviceLost)로만 알린다. 손실을 Present 가 먼저 보든 앞 호출이 먼저 보든 같은 로그가 남는다.
                if ( bPresentLostDevice )
                {
                    reportDeviceLost( "Present" );
                }
                else // %# 는 10진 출력이다(DXGI_ERROR_DEVICE_REMOVED 0x887A0005 = 2289696773, DEVICE_HUNG 0x887A0006)
                {
                    SW_LOG_ERROR_ONCE_ID( "D3D12.PresentFailedHr", "Present failed hr=%#, DeviceRemovedReason=%#", static_cast<uint32>( presentHr ),
                                          static_cast<uint32>( removed ) );
                }
                flushDebugMessages( "after Present" );
            }
        }
        {
            SW_PROFILE_SCOPE( "RT.Present.signalAcquire" );
            signalCurrentFrame();
            _swapChain.selectNextImage();
        }
        if ( bPresent )
            _swapChain.markPresented();
        _windowSwapChains.clearFrame();
    }

    void D3D12RHIDevice::bindBindlessRootState( ID3D12GraphicsCommandList* pList )
    {
        if ( pList == nullptr || _cbvHeap == nullptr )
            return;
        // 같은 루트 시그니처를 그래픽스/컴퓨트 두 바인드 포인트에 건다(루트 인자는 바인드 포인트별로 따로 산다). 컴퓨트 쪽은 `bindBindlessComputeRootState` 와 같다.
        bindBindlessComputeRootState( pList );
        if ( _rootSignature == nullptr )
            return;
        // 유일한 테이블(텍스처 배열)이 이번 링 슬롯의 bindless 사본을 가리킨다(산 번호 다시 쓰기는 슬롯의 차례에만 그 사본에 쓴다). 리스트가 사는 동안 바뀌지 않는다.
        // 상수버퍼는 이후 루트 CBV 로, t/u 는 슬롯 테이블로 건다.
        pList->SetGraphicsRootSignature( _rootSignature.Get() );
        pList->SetGraphicsRootDescriptorTable( kBindlessTextureTableParam, shaderVisibleGPUAt( getBindlessRingBase( _frameFenceRing.getRecordingSlot() ) ) );
        for ( uint32 slot = 0; slot < shaderslot::kConstantBufferSlotCount; ++slot )
        {
            pList->SetGraphicsRootConstantBufferView( kCBVRootParam0 + slot, getNullConstantBufferAddress() ); // 걸지 않은 b 슬롯은 0 을 읽는다
        }
    }

    void D3D12RHIDevice::bindBindlessComputeRootState( ID3D12GraphicsCommandList* pList )
    {
        if ( pList == nullptr || _cbvHeap == nullptr )
            return;
        ID3D12DescriptorHeap* arrHeap[] = { _cbvHeap.Get() };
        pList->SetDescriptorHeaps( 1, arrHeap );
        if ( _rootSignature == nullptr )
            return;
        pList->SetComputeRootSignature( _rootSignature.Get() );
        const D3D12_GPU_DESCRIPTOR_HANDLE heapStart = shaderVisibleGPUAt( getBindlessRingBase( _frameFenceRing.getRecordingSlot() ) ); // 이번 링 슬롯의 bindless 사본
        pList->SetComputeRootDescriptorTable( kBindlessTextureTableParam, heapStart );
        for ( uint32 slot = 0; slot < shaderslot::kConstantBufferSlotCount; ++slot )
        {
            pList->SetComputeRootConstantBufferView( kCBVRootParam0 + slot, getNullConstantBufferAddress() );
        }
    }

    void D3D12RHIDevice::writeConstantBufferSlot( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size )
    {
        const BufferRecord* const pRecord    = findBufferRecord( buffer );
        const bool                bNotMapped = pRecord == nullptr || pRecord->_pConstantMapped == nullptr || pRecord->_resource == nullptr;
        if ( bNotMapped || pData == nullptr )
            return;
        // 칸 밖 쓰기는 자르지 않고 거절한다(Vulkan 과 같은 검사). 잘라 쓰면 상수 일부만 갱신된 채 그려진다.
        uint64 writeOffset{ 0 };
        if ( RHIConstantBufferMirror::tryGetSlotWriteOffset( pRecord->_constantAlignedSize, slot, offset, size, BufferRecord::computeConstantRingBytes( pRecord->_constantAlignedSize ), writeOffset ) == false )
        {
            SW_LOG_ERROR_ID( "D3D12RHIDevice.ConstantSlotWriteOutside", "Constant buffer write outside its ring slot (slot %#, offset %#, %# bytes, slot %# bytes)", slot, offset, size,
                             pRecord->_constantAlignedSize );
            return;
        }
        Memory::copy( static_cast<uint8*>( pRecord->_pConstantMapped ) + writeOffset, pData, size );
    }

    void D3D12RHIDevice::fillConstantBufferSlot()
    {
        _constantBufferMirror.fillSlot( _frameFenceRing.getRecordingSlot(), [this]( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size )
        { writeConstantBufferSlot( buffer, slot, offset, pData, size ); } );
    }

    // 길이 유지(긴 함수 정리 기준): 루트 시그니처 · 힙 · 전역 리소스 생성의 순서가 곧 의미라 나누지 않는다.
    bool D3D12RHIDevice::createGlobalResources()
    {
        // 루트 시그니처(binding_slots.h). 언리얼 FD3D12RootSignature 와 같은 배치: CB 는 루트 CBV, t/u 슬롯은 테이블, 텍스처는 배열 테이블.
        //  [0..2]  루트 CBV  b0..b2 (PassCB / MaterialCB · 컴퓨트 CB / 예비)
        //  [3]     테이블: t0..t11 space0 (컴퓨트 읽기 t0..t3, 인스턴스 t4, 머티리얼 데이터 t5. 오프라인 뷰를 드로우 직전 온라인 블록에 복사)
        //  [4]     테이블: u0..u7 space0 (컴퓨트 쓰기 — u4..u6 은 빈 자리, u7 은 셰이더 메시지 링)
        //  [5]     테이블: t0 space1 무제한 텍스처 배열 + u0 space1 무제한 RW 텍스처 배열 (둘 다 힙 시작). SM6.6 ResourceDescriptorHeap 은 쓰지 않는다.
        //  [6]     32비트 루트 상수 b0 space2 (set*RootConstants)
        //  정적 샘플러 s0..s7 (binding_slots.h 4 의 세트), space0.
        // 비용: shaderslot::dx12::kRootSignatureDwords = 3*2 + 3*1 + 16 = 25 dword (한계 64). t/u 를 루트 디스크립터로 두면 51 이 된다.
        // [5] 의 무제한 배열이 요구하는 Resource Binding Tier 2 는 장치를 만들 때 이미 봤다(못 미치면 DriverUnsupported).

        D3D12_ROOT_PARAMETER arrParam[kRootParameterCount]{};
        auto                 setRootDescriptor = [&]( uint32 paramIndex, D3D12_ROOT_PARAMETER_TYPE type, uint32 shaderRegister )
        {
            arrParam[paramIndex].ParameterType             = type;
            arrParam[paramIndex].Descriptor.ShaderRegister = shaderRegister;
            arrParam[paramIndex].Descriptor.RegisterSpace  = 0;
            arrParam[paramIndex].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        };
        for ( uint32 slot = 0; slot < shaderslot::kConstantBufferSlotCount; ++slot )
        {
            setRootDescriptor( kCBVRootParam0 + slot, D3D12_ROOT_PARAMETER_TYPE_CBV, slot );
        }

        // t/u 슬롯 테이블. 범위 하나씩. 테이블 시작은 드로우 · 디스패치 직전 flushBindings 가 온라인 블록에 굳혀 건다.
        D3D12_DESCRIPTOR_RANGE srvSlotRange{};
        srvSlotRange.RangeType                                       = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvSlotRange.NumDescriptors                                  = shaderslot::kSRVSlotCount;
        srvSlotRange.BaseShaderRegister                              = 0;
        srvSlotRange.RegisterSpace                                   = 0;
        srvSlotRange.OffsetInDescriptorsFromTableStart               = 0;
        arrParam[kSRVTableParam].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        arrParam[kSRVTableParam].DescriptorTable.NumDescriptorRanges = 1;
        arrParam[kSRVTableParam].DescriptorTable.pDescriptorRanges   = &srvSlotRange;
        arrParam[kSRVTableParam].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_DESCRIPTOR_RANGE uavSlotRange{};
        uavSlotRange.RangeType                                       = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        uavSlotRange.NumDescriptors                                  = shaderslot::kComputeUAVSlotCount;
        uavSlotRange.BaseShaderRegister                              = 0;
        uavSlotRange.RegisterSpace                                   = 0;
        uavSlotRange.OffsetInDescriptorsFromTableStart               = 0;
        arrParam[kUAVTableParam].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        arrParam[kUAVTableParam].DescriptorTable.NumDescriptorRanges = 1;
        arrParam[kUAVTableParam].DescriptorTable.pDescriptorRanges   = &uavSlotRange;
        arrParam[kUAVTableParam].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_ALL;

        // 텍스처 테이블. 범위 둘이 같은 힙 시작을 가리킨다: t0 space1 = Texture2D g_SwBindlessTexture2D[], u0 space1 = RWTexture2D
        // g_SwBindlessRWTexture2D[] (컴퓨트). 인덱스는 등록이 준 힙 슬롯이라 둘 다 offset 0 이다.
        D3D12_DESCRIPTOR_RANGE arrTextureRange[2]{};
        arrTextureRange[0].RangeType                                             = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        arrTextureRange[0].NumDescriptors                                        = UINT_MAX; // 무제한
        arrTextureRange[0].BaseShaderRegister                                    = 0;
        arrTextureRange[0].RegisterSpace                                         = shaderslot::bindless::kTextureSpace;
        arrTextureRange[0].OffsetInDescriptorsFromTableStart                     = 0;
        arrTextureRange[1].RangeType                                             = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        arrTextureRange[1].NumDescriptors                                        = UINT_MAX;
        arrTextureRange[1].BaseShaderRegister                                    = 0;
        arrTextureRange[1].RegisterSpace                                         = shaderslot::bindless::kTextureSpace;
        arrTextureRange[1].OffsetInDescriptorsFromTableStart                     = 0;
        arrParam[kBindlessTextureTableParam].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        arrParam[kBindlessTextureTableParam].DescriptorTable.NumDescriptorRanges = 2;
        arrParam[kBindlessTextureTableParam].DescriptorTable.pDescriptorRanges   = arrTextureRange;
        arrParam[kBindlessTextureTableParam].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_ALL;

        arrParam[kRootConstantsParam].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        arrParam[kRootConstantsParam].Constants.ShaderRegister = shaderslot::kRootConstantRegister;
        arrParam[kRootConstantsParam].Constants.RegisterSpace  = shaderslot::kRootConstantSpace;
        arrParam[kRootConstantsParam].Constants.Num32BitValues = shaderslot::kRootConstantDwords;
        arrParam[kRootConstantsParam].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;

        // 정적 샘플러 세트 s0..s7 (binding_slots.h 4, 언리얼의 정적 샘플러와 같은 자리). 셰이더는 g_SwSamplers[SW_SAMPLER_*].
        // 서술은 RHIStaticSamplerDesc.h 의 표다. 비교 샘플러는 그림자 맵이 밉 하나라 밉 필터를 최근접으로 둔다.
        D3D12_STATIC_SAMPLER_DESC arrStaticSampler[shaderslot::kStaticSamplerCount]{};
        constexpr auto            kArrFilter  = EnumArray<RHISamplerFilter, D3D12_FILTER>::makeKeyed( {
            {      RHISamplerFilter::Point,  D3D12_FILTER_MIN_MAG_MIP_POINT},
            {     RHISamplerFilter::Linear, D3D12_FILTER_MIN_MAG_MIP_LINEAR},
            {RHISamplerFilter::Anisotropic,        D3D12_FILTER_ANISOTROPIC},
        } );
        constexpr auto            kArrAddress = EnumArray<RHISamplerAddress, D3D12_TEXTURE_ADDRESS_MODE>::makeKeyed( {
            {  RHISamplerAddress::Wrap,   D3D12_TEXTURE_ADDRESS_MODE_WRAP},
            { RHISamplerAddress::Clamp,  D3D12_TEXTURE_ADDRESS_MODE_CLAMP},
            {RHISamplerAddress::Mirror, D3D12_TEXTURE_ADDRESS_MODE_MIRROR},
            {RHISamplerAddress::Border, D3D12_TEXTURE_ADDRESS_MODE_BORDER},
        } );
        static_assert( kShadowCompareSamplerDesc._filter == RHISamplerFilter::Linear, "D3D12 비교 샘플러 필터(COMPARISON_MIN_MAG_LINEAR_MIP_POINT)가 서술과 다르다" );
        for ( uint32 samplerIndex = 0; samplerIndex < shaderslot::kStaticSamplerCount; ++samplerIndex )
        {
            const RHIStaticSamplerDesc& samplerDesc = RHIStaticSamplerDesc::get( samplerIndex );
            D3D12_STATIC_SAMPLER_DESC&  sampler     = arrStaticSampler[samplerIndex];
            sampler.Filter                          = samplerDesc._bCompare != 0 ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT : kArrFilter[samplerDesc._filter];
            sampler.AddressU                        = kArrAddress[samplerDesc._address];
            sampler.AddressV                        = kArrAddress[samplerDesc._address];
            sampler.AddressW                        = kArrAddress[samplerDesc._address];
            sampler.MipLODBias                      = 0.0f;
            sampler.MaxAnisotropy                   = samplerDesc._maxAnisotropy;
            sampler.ComparisonFunc                  = samplerDesc._bCompare != 0 ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_ALWAYS;
            sampler.BorderColor                     = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            sampler.MinLOD                          = 0.0f;
            sampler.MaxLOD                          = D3D12_FLOAT32_MAX;
            sampler.ShaderRegister                  = samplerIndex;
            sampler.RegisterSpace                   = 0;
            sampler.ShaderVisibility                = D3D12_SHADER_VISIBILITY_ALL;
        }

        D3D12_ROOT_SIGNATURE_DESC rootSigDesc{};
        rootSigDesc.NumParameters     = kRootParameterCount;
        rootSigDesc.pParameters       = arrParam;
        rootSigDesc.NumStaticSamplers = _countof( arrStaticSampler );
        rootSigDesc.pStaticSamplers   = arrStaticSampler;
        rootSigDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        Microsoft::WRL::ComPtr<ID3DBlob> signatureBlob;
        Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
        if ( FAILED( D3D12SerializeRootSignature( &rootSigDesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &signatureBlob, &errorBlob ) ) )
        {
            if ( errorBlob )
                SW_LOG_ERROR_ID( "D3D12.RootSignatureSerializeError", "Root Signature Serialize Error: %#", static_cast<const utf8*>( errorBlob->GetBufferPointer() ) );
            return false;
        }
        if ( D3DInfoQueueUtil::isHrSuccess( _device->CreateRootSignature( 0, signatureBlob->GetBufferPointer(), signatureBlob->GetBufferSize(), IID_PPV_ARGS( _rootSignature.GetAddressOf() ) ), "CreateRootSignature" ) == false )
        {
            SW_LOG_ERROR_ID( "D3D12.CreateRootSignatureFailed", "CreateRootSignature failed." );
            return false;
        }
        _rootSignatureHash = Hash::compute( static_cast<const uint8*>( signatureBlob->GetBufferPointer() ), signatureBlob->GetBufferSize() );

        // 간접 드로우 · 디스패치 서명은 장치 초기화의 필수 조건이다. 못 만들면 간접 호출이 조용히 빠지지 않게 초기화를 실패시킨다.
        const auto createSignature = [this]( D3D12_INDIRECT_ARGUMENT_TYPE type, UINT byteStride, Microsoft::WRL::ComPtr<ID3D12CommandSignature>& outSignature, const utf8* pLabel )
        {
            D3D12_INDIRECT_ARGUMENT_DESC argument{};
            argument.Type = type;
            D3D12_COMMAND_SIGNATURE_DESC signatureDesc{};
            signatureDesc.ByteStride       = byteStride;
            signatureDesc.NumArgumentDescs = 1;
            signatureDesc.pArgumentDescs   = &argument;
            return D3DInfoQueueUtil::isHrSuccess( _device->CreateCommandSignature( &signatureDesc, nullptr, IID_PPV_ARGS( outSignature.GetAddressOf() ) ), pLabel );
        };
        const bool bSignaturesReady = createSignature( D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, sizeof( D3D12_DRAW_ARGUMENTS ), _drawCommandSignature, "CreateCommandSignature (draw)" ) &&
                                      createSignature( D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof( D3D12_DRAW_INDEXED_ARGUMENTS ), _drawIndexedCommandSignature,
                                                       "CreateCommandSignature (drawIndexed)" ) &&
                                      createSignature( D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof( D3D12_DISPATCH_ARGUMENTS ), _dispatchCommandSignature, "CreateCommandSignature (dispatch)" );
        if ( bSignaturesReady == false )
            return false;

        // cbuffer 하나의 상한(64 KB)만큼이라 어떤 선언도 버퍼 밖을 읽지 않는다.
        void*            pNullConstantMapped{ nullptr };
        constexpr uint64 kNullConstantBytes = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 4u * sizeof( uint32 );
        if ( createMappedUploadBuffer( kNullConstantBytes, L"NullConstantBuffer", _nullConstantBuffer, pNullConstantMapped ) == false )
            return false;
        Memory::set( pNullConstantMapped, 0, kNullConstantBytes );
        return true;
    }

    void D3D12RHIDevice::publishBindlessReadSlot( RHIDescriptorIndex index, RHIBindlessReadRegistry registry, const BindlessResourceRecord& record )
    {
        if ( index >= kBindlessDescriptorCapacity )
            FatalFormat::reportFatalError( "D3D12: bindless index %# is outside the read table (%#)", index.getValue(), kBindlessDescriptorCapacity );
        // 텍스처는 GPU 주소가 없다(GetGPUVirtualAddress 는 버퍼만 뜻이 있다). 상수 버퍼 크기는 등록이 같은 배타 락 안에서 읽는다. 값을 다 쓴 뒤 공개한다(`RHIBindlessReadSlot::publish`).
        const RHIBindlessResourceEntry& entry   = record._entry;
        const BufferRecord* const       pBuffer = entry._buffer != nullptr ? findBufferRecord( entry._buffer ) : nullptr;
        _arrBindlessReadSlot.get()[index].publish( registry, entry._buffer != nullptr && record._resource != nullptr ? record._resource->GetGPUVirtualAddress() + entry._sliceOffset : 0, record._offlineCPUHandle.ptr,
                                                   pBuffer != nullptr ? pBuffer->_constantAlignedSize : 0u, entry._texture != nullptr );
    }

    const RHIBindlessReadSlot* D3D12RHIDevice::findBindlessReadSlot( RHIDescriptorIndex index, bool bUAV ) const
    {
        if ( index >= kBindlessDescriptorCapacity )
            return nullptr;
        // 락이 없다 — 표는 크기가 고정이고 `_registry` 를 acquire 로 본 뒤에만 값을 읽는다(`RHIBindlessReadSlot`).
        const RHIBindlessReadSlot& slot = _arrBindlessReadSlot.get()[index];
        return slot.isLiveIn( bUAV ? RHIBindlessReadRegistry::UnorderedAccess : RHIBindlessReadRegistry::ShaderResource ) ? &slot : nullptr;
    }

    void D3D12RHIDevice::retireBindlessReadSlot( RHIDescriptorIndex index )
    {
        if ( index >= kBindlessDescriptorCapacity )
            return;
        _arrBindlessReadSlot.get()[index].retire();
    }

    bool D3D12RHIDevice::isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const
    {
        // 락이 없다. 드로우마다 묻는 진단이 `_bindless._mutex` 읽기 락을 잡던 자리다. 기록 경로와 같은 고정 표를 본다(종류까지, `RHIBindlessReadSlot::isLive`).
        return index < kBindlessDescriptorCapacity && _arrBindlessReadSlot.get()[index].isLive( space );
    }

    bool D3D12RHIDevice::initializeTransfers( const RHIDeviceDesc& desc )
    {
        if ( desc._stagingRingBytes == 0 || desc._readbackRingBytes == 0 )
        {
            SW_LOG_ERROR_ID( "D3D12.D3D12BackendNeedsStaging", "The D3D12 backend needs staging and readback ring capacities (_rhi._stagingRingMegabytes · _rhi._readbackRingMegabytes must be positive)" );
            return false;
        }
        return createStagingRing( _uploadRing, D3D12_HEAP_TYPE_UPLOAD, desc._stagingRingBytes, desc._stagingDedicatedMaxBytes ) &&
               createStagingRing( _readbackRing, D3D12_HEAP_TYPE_READBACK, desc._readbackRingBytes, desc._stagingDedicatedMaxBytes );
    }

    void D3D12RHIDevice::shutdownTransfers()
    {
        // GPU 는 종료 2단계(waitIdle)에서 쉬었다. 잃은 장치면 끝나지 않은 작업이 남아 있을 수 있지만 더 기다리지 않는다(isDeviceLost 설명).
        _transferQueue.retireAll();
        // 전송을 기다리던 해제를 프레임 해제 큐로 넘기고 바로 비운다 — 네이티브 디바이스가 사라진 뒤의 소멸자에 맡기지 않는다(종료 3 · 4단계가 넣은 해제는 부를 단계가 없다).
        abandonReleases();
        _transferQueue.releaseJobs();
        // 가져가지 않은 읽기는 읽기 버퍼와 함께 사라진다. 그 뒤의 가져가기 · 버리기는 업로드 티켓처럼 아무 일도 하지 않는다.
        _readbackTable.clear();
        destroyStagingRing( _uploadRing );
        destroyStagingRing( _readbackRing );
    }

    bool D3D12RHIDevice::createStagingRing( D3D12StagingRing& ring, D3D12_HEAP_TYPE heapType, uint64 capacityBytes, uint64 dedicatedMaxBytes )
    {
        // 구간 시작 정렬은 텍스처 복사의 배치 오프셋 규칙(512)이다 — 구간 안에서 다시 맞추지 않아도 된다.
        return ring.initialize( capacityBytes, static_cast<uint64>( D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT ), dedicatedMaxBytes, [this, heapType]( uint64 sizeBytes, D3D12StagingBuffer& outBuffer )
        { return createMappedStagingBuffer( heapType, sizeBytes, outBuffer ); } );
    }

    void D3D12RHIDevice::destroyStagingRing( D3D12StagingRing& ring )
    {
        ring.shutdown( [this]( D3D12StagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); } );
    }

    bool D3D12RHIDevice::createMappedStagingBuffer( D3D12_HEAP_TYPE heapType, uint64 sizeBytes, D3D12StagingBuffer& outBuffer )
    {
        outBuffer = D3D12StagingBuffer{};
        void*      pMapped{ nullptr };
        const bool bCreated = heapType == D3D12_HEAP_TYPE_READBACK ? createMappedReadbackBuffer( sizeBytes, L"ReadbackRing", outBuffer._resource, pMapped )
                                                                   : createMappedUploadBuffer( sizeBytes, L"UploadRing", outBuffer._resource, pMapped );
        if ( bCreated == false )
        {
            SW_LOG_ERROR_ID( "D3D12.FailedCreateMapD3D12", "Failed to create or map the D3D12 staging upload buffer (%# bytes, _rhi._stagingRingMegabytes · _rhi._stagingSingleMaxMegabytes)", sizeBytes );
            return false;
        }
        outBuffer._pMapped = static_cast<uint8*>( pMapped );
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( outBuffer._resource.Get() ), RHIMemoryType::Staging, computeAllocationBytes( outBuffer._resource.Get() ) );
        return true;
    }

    void D3D12RHIDevice::destroyMappedStagingBuffer( D3D12StagingBuffer& rBuffer )
    {
        // 자원을 놓으면 매핑도 풀린다. 추적기에는 매핑까지 끝난 버퍼만 올렸다.
        if ( rBuffer.isValid() )
            getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( rBuffer._resource.Get() ) );
        rBuffer = D3D12StagingBuffer{};
    }

    RHISubmitResult D3D12RHIDevice::allocateStagingSpan( D3D12StagingRing& ring, uint64 sizeBytes, const utf8* pCaller, RHIStagingSpan& outSpan )
    {
        const D3D12_HEAP_TYPE heapType = &ring == &_readbackRing ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_UPLOAD; // 단독 버퍼도 링과 같은 힙이다
        return ring.allocate(
            sizeBytes, _transferSerials, "D3D12", pCaller, [this]
        { retireCompletedTransfers(); },
            [this, heapType]( uint64 dedicatedBytes, D3D12StagingBuffer& outBuffer )
        { return createMappedStagingBuffer( heapType, dedicatedBytes, outBuffer ); },
            [this]( D3D12StagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); }, outSpan );
    }

    void D3D12RHIDevice::destroyIdleDedicatedBuffer( D3D12StagingRing& ring )
    {
        ring.destroyIdleDedicated( _transferSerials, [this]( D3D12StagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); } );
    }

    D3D12TransferQueue::D3D12TransferQueue( RHITransferSerials& serials )
        : _copyQueue{ nullptr }
        , _copyFence{ nullptr }
        , _copyFenceValue{ 0 }
        , _copyWaitedValue{ 0 }
        , _directFence{ nullptr }
        , _directFenceValue{ 0 }
        , _submitMutex{}
        , _pendingJobs{ serials }
        , _freeJobs{}
    {
    }

    void D3D12TransferQueue::createCopyQueue( ID3D12Device& device )
    {
        // 업로드 · 스트리밍을 복사 큐로 내는 것이 D3D12 의 다중 엔진 모델이다
        // (https://learn.microsoft.com/en-us/windows/win32/direct3d12/user-mode-heap-synchronization). 둘 중 하나라도 없으면 능력이 거짓이고 업로드는 그래픽스 큐로 간다.
        D3D12_COMMAND_QUEUE_DESC copyQueueDesc{};
        copyQueueDesc.Type         = D3D12_COMMAND_LIST_TYPE_COPY;
        copyQueueDesc.Flags        = D3D12_COMMAND_QUEUE_FLAG_NONE;
        const bool bCopyQueueReady = D3DInfoQueueUtil::isHrSuccess( device.CreateCommandQueue( &copyQueueDesc, IID_PPV_ARGS( _copyQueue.GetAddressOf() ) ), "CreateCommandQueue (copy)" ) &&
                                     D3DInfoQueueUtil::isHrSuccess( device.CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _copyFence.GetAddressOf() ) ), "CreateFence (copy)" );
        if ( bCopyQueueReady == false )
        {
            _copyQueue.Reset();
            _copyFence.Reset();
            SW_LOG_WARNING_ID( "D3D12.CopyQueueUnavailable", "D3D12 copy queue could not be created - texture uploads go to the graphics queue" );
        }
        _copyFenceValue.store( 0, std::memory_order_relaxed );
        _copyWaitedValue.store( 0, std::memory_order_relaxed );
    }

    bool D3D12TransferQueue::createDirectFence( ID3D12Device& device )
    {
        if ( D3DInfoQueueUtil::isHrSuccess( device.CreateFence( 0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS( _directFence.GetAddressOf() ) ), "CreateFence" ) == false )
            return false;
        scoped_lock<mutex> lock{ _submitMutex };
        _directFenceValue = 0;
        return true;
    }

    void D3D12TransferQueue::retireAll()
    {
        _pendingJobs.retireAll( [this]( Job& job )
        { recycle( std::move( job ) ); } );
    }

    void D3D12TransferQueue::releaseJobs()
    {
        vector<Job> listFreeJob;
        _freeJobs.takeAll( listFreeJob ); // ComPtr 를 놓는다
    }

    void D3D12TransferQueue::releaseQueue()
    {
        _directFence.Reset();
        _copyFence.Reset();
        _copyQueue.Reset();
    }

    bool D3D12TransferQueue::beginJob( ID3D12Device& device, D3D12_COMMAND_LIST_TYPE type, Job& outJob )
    {
        outJob = Job{};
        if ( _freeJobs.tryAcquire( type == D3D12_COMMAND_LIST_TYPE_COPY, outJob ) == false )
        {
            // 새 리스트는 열린 채로 만들어진다 — 바로 기록한다.
            outJob._type              = type;
            const HRESULT allocatorHr = device.CreateCommandAllocator( type, IID_PPV_ARGS( outJob._allocator.GetAddressOf() ) );
            const HRESULT listHr      = SUCCEEDED( allocatorHr ) ? device.CreateCommandList( 0, type, outJob._allocator.Get(), nullptr, IID_PPV_ARGS( outJob._list.GetAddressOf() ) )
                                                                 : allocatorHr;
            if ( FAILED( listHr ) )
            {
                SW_LOG_ERROR_ID( "D3D12.FailedCreateD3D12Transfer", "Failed to create a D3D12 transfer command allocator or list hr=0x%# (DeviceRemoved=0x%#)", static_cast<uint32>( listHr ),
                                 static_cast<uint32>( device.GetDeviceRemovedReason() ) );
                outJob = Job{};
                return false;
            }
            outJob._allocator->SetName( L"TransferAllocator" );
            return true;
        }

        // 놀고 있던 작업은 전송 펜스를 지난 것만 돌아온다 — 얼로케이터를 곧바로 Reset 해도 GPU 가 읽지 않는다.
        const HRESULT resetHr = D3DInfoQueueUtil::isHrSuccess( outJob._allocator->Reset(), "Reset" ) == false ? E_FAIL : outJob._list->Reset( outJob._allocator.Get(), nullptr );
        if ( FAILED( resetHr ) )
        {
            SW_LOG_ERROR_ID( "D3D12.FailedResetPooledD3D12", "Failed to reset a pooled D3D12 transfer command allocator or list (DeviceRemoved=0x%#)", static_cast<uint32>( device.GetDeviceRemovedReason() ) );
            outJob = Job{};
            return false;
        }
        return true;
    }

    uint64 D3D12TransferQueue::submit( ID3D12CommandQueue& graphicsQueue, Job job, const utf8* pWhere, HRESULT& outSignalHr )
    {
        outSignalHr           = S_OK;
        const HRESULT closeHr = job._list->Close();
        if ( FAILED( closeHr ) )
        {
            SW_LOG_ERROR_ID( "D3D12.FailedCloseTransferCommand", "%#: failed to close the transfer command list hr=0x%#", pWhere, static_cast<uint32>( closeHr ) );
            recycle( std::move( job ) );
            return 0;
        }

        const ScopedDeferredLog   deferredLog;
        scoped_lock<mutex>        submitLock{ _submitMutex };
        const bool                bCopyQueue = job._type == D3D12_COMMAND_LIST_TYPE_COPY;
        ID3D12CommandQueue* const pQueue     = bCopyQueue ? _copyQueue.Get() : &graphicsQueue;
        ID3D12Fence* const        pFence     = bCopyQueue ? _copyFence.Get() : _directFence.Get();
        // 그래픽스 큐의 구간 쓰기 · 되읽기가 앞서 복사 큐에 낸 같은 텍스처의 첫 업로드를 앞지르지 않게 한다.
        if ( bCopyQueue == false )
            waitForCopyQueue( graphicsQueue );
        ID3D12CommandList* arrList[] = { job._list.Get() };
        pQueue->ExecuteCommandLists( 1, arrList );
        const UINT64 fenceToSignal = ( bCopyQueue ? _copyFenceValue.load( std::memory_order_relaxed ) : _directFenceValue ) + 1;
        outSignalHr                = pQueue->Signal( pFence, fenceToSignal );
        // 리스트는 이미 큐에 났지만 끝났는지 알 방법이 없다. 작업은 돌려놓지 않고 버린다(재사용하면 실행 중인 얼로케이터를 Reset 할 수 있다).
        if ( FAILED( outSignalHr ) )
            return 0;
        if ( bCopyQueue )
            _copyFenceValue.store( fenceToSignal, std::memory_order_release );
        else
            _directFenceValue = fenceToSignal;
        job._fenceValue = fenceToSignal;
        // 시리얼은 큐에 낸 직후 같은 락 안에서 매긴다 — 락 밖에서 매기면 시리얼 순서가 큐 순서와 어긋나 워터마크가 끝나지 않은 제출을 덮는다(계약 5).
        return _pendingJobs.enqueue( std::move( job ) );
    }

    void D3D12TransferQueue::recycle( Job&& job )
    {
        job._fenceValue       = 0;
        const bool bCopyQueue = job._type == D3D12_COMMAND_LIST_TYPE_COPY;
        _freeJobs.release( bCopyQueue, std::move( job ) );
    }

    void D3D12TransferQueue::waitForCopyQueue( ID3D12CommandQueue& graphicsQueue )
    {
        if ( _copyQueue == nullptr )
            return;
        const uint64 target = _copyFenceValue.load( std::memory_order_acquire );
        uint64       waited = _copyWaitedValue.load( std::memory_order_acquire );
        if ( target <= waited )
            return;
        // GPU 쪽 기다림이다(CPU 는 멈추지 않는다). 두 스레드가 같은 값을 함께 기다려도 해가 없다 — 기다린 값은 올라가기만 한다.
        if ( D3DInfoQueueUtil::isHrSuccess( graphicsQueue.Wait( _copyFence.Get(), target ), "ID3D12CommandQueue::Wait (copy queue)" ) == false )
            return;
        while ( target > waited && _copyWaitedValue.compare_exchange_weak( waited, target, std::memory_order_acq_rel ) == false )
        {
        }
    }

    void D3D12TransferQueue::retireCompleted()
    {
        // 줄은 두 큐의 작업이 제출 순서대로 섞여 있다. 작업마다 자기 큐의 펜스로 보고 앞에서부터만 걷으므로 워터마크는 두 큐 가운데 덜 끝난 쪽에서 멈춘다.
        const UINT64 completedDirect = _directFence->GetCompletedValue();
        const UINT64 completedCopy   = _copyFence != nullptr ? _copyFence->GetCompletedValue() : 0;
        // 손실 확인(`pollDeviceLost`) 뒤에 장치가 제거되면 펜스가 UINT64_MAX 라 모든 작업이 끝난 것으로 보인다. 걷지 않으면 다음 폴링이 손실로 표시한다.
        // https://learn.microsoft.com/windows/win32/api/d3d12/nf-d3d12-id3d12fence-getcompletedvalue
        if ( completedDirect == UINT64_MAX || completedCopy == UINT64_MAX )
            return;
        (void)_pendingJobs.retireDone(
            [completedDirect, completedCopy]( const Job& job )
        { return job._fenceValue <= ( job._type == D3D12_COMMAND_LIST_TYPE_COPY ? completedCopy : completedDirect ); },
            [this]( Job& job )
        { recycle( std::move( job ) ); } );
    }

    uint64 D3D12RHIDevice::submitTransferJob( D3D12TransferQueue::Job job, const utf8* pWhere )
    {
        // 기록하는 사이에 장치를 잃었으면(다른 스레드의 손실 · rhi.removeDevice) 내지 않는다.
        if ( pollDeviceLost() )
        {
            SW_LOG_ERROR_ID( "D3D12.D3D12DeviceLostWhile", "%#: the D3D12 device was lost while the transfer was recorded; the transfer is rejected", pWhere );
            _transferQueue.recycle( std::move( job ) );
            return 0;
        }
        const bool   bCopyQueue = job._type == D3D12_COMMAND_LIST_TYPE_COPY;
        HRESULT      signalHr{ S_OK };
        const uint64 serial = _transferQueue.submit( *_commandQueue.Get(), std::move( job ), pWhere, signalHr );
        if ( FAILED( signalHr ) )
        {
            reportDeviceLost( "transfer fence Signal" );
            SW_LOG_ERROR_ONCE_ID( "D3D12.TransferFenceSignalFailed", "%#: transfer fence Signal failed hr=0x%# (DeviceRemoved=0x%#)", pWhere, static_cast<uint32>( signalHr ),
                                  static_cast<uint32>( _device->GetDeviceRemovedReason() ) );
        }
        if ( bCopyQueue && serial != 0 )
            recordCopyQueueSubmit();
        return serial;
    }

    bool D3D12RHIDevice::shouldUploadOnCopyQueue( RHITextureHandle texture )
    {
        if ( _transferQueue.hasCopyQueue() == false )
            return false;
        // 복사 큐는 COMMON 상태의 리소스만 받는다(배리어 없이 암시적 승격 · 감쇠). 만든 텍스처는 모두 추적 상태가 있고 전체 COMMON 에서 출발한다(createTextureResource).
        const TextureRecord* const pRecord = _gpuTextures.find( texture );
        if ( pRecord == nullptr || pRecord->_transferSerials.getLastSerial() != 0 )
            return false;
        D3D12_RESOURCE_STATES state{ D3D12_RESOURCE_STATE_COMMON };
        return pRecord->_state.tryLoadWhole( state ) && state == D3D12_RESOURCE_STATE_COMMON;
    }

    void D3D12RHIDevice::retireCompletedTransfers()
    {
        if ( _transferQueue.isReady() == false )
            return;
        // 잃은 장치의 펜스는 묻지 않는다: 제거된 장치의 펜스는 끝난 값(UINT64_MAX)을 돌려줘 끝나지 않은 전송이 Ready 로 보인다. 워터마크가 멈추고 남은 티켓은 Failed 다.
        if ( _device != nullptr && pollDeviceLost() == false )
            _transferQueue.retireCompleted();
        // 워터마크가 지난 전송을 기다리던 해제를 프레임 해제 큐로 넘긴다(그 프레임 펜스 뒤에 놓인다).
        releaseCompletedTransfers();
        // 할당기가 단독 구간을 돌려받았으면 그 일회성 버퍼를 지운다(업로드 힙 메모리를 링 하나 크기 넘게 쥐고 있지 않는다).
        destroyIdleDedicatedBuffer( _uploadRing );
        destroyIdleDedicatedBuffer( _readbackRing );
    }

    void D3D12RHIDevice::recordTextureUpload( RHITextureHandle texture, uint64 serial )
    {
        // 그 사이 놓인 핸들이면 적을 곳이 없다.
        if ( TextureRecord* const pRecord = _gpuTextures.find( texture ) )
            pRecord->_transferSerials.recordWrite( serial );
    }

    void D3D12RHIDevice::recordTextureReadback( RHITextureHandle texture, uint64 serial )
    {
        if ( TextureRecord* const pRecord = _gpuTextures.find( texture ) )
            pRecord->_transferSerials.recordReadback( serial );
    }
} // namespace sw
#endif
