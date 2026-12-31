#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHICommandContext.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIIndirectDrawPath.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHIResourcePreset.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Rendering/Graphics/RHI/DX/RHIDxRenderState.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#if defined( SW_PLATFORM_WINDOWS )
    #if __has_include( <pix3.h> )
        #include <pix3.h>
        #define SW_HAS_PIX 1
    #endif

namespace sw
{
    IRHIDevice& D3D12RHICommandContext::getContextDevice() const
    {
        return *_pDevice;
    }

    D3D12RHICommandContext::D3D12RHICommandContext( D3D12RHIDevice* pDevice, D3D12_COMMAND_LIST_TYPE type )
        : _pDevice{ pDevice }
        , _pCommandList{ nullptr }
        , _pState{ nullptr }
        , _listBarrierScratch{}
        , _entry{ pDevice != nullptr ? pDevice->acquireCommandListEntry( type ) : D3D12RHIDevice::CommandListEntry{} }
        , _ownState{}
        , _mapTextureState{}
        , _mapBufferState{}
        , _swapChainState{}
        , _type{ type }
        , _bCommandList{ SW_TRUE }
        , _bEntryDirty{ SW_FALSE }
        , _bListStates{ SW_FALSE }
    {
        _pCommandList = _entry._list.Get();
        _pState       = &_ownState;
        if ( _pDevice != nullptr )
            _pDevice->_liveCommandLists.add( this );
    }

    D3D12RHICommandContext::~D3D12RHICommandContext()
    {
        if ( _bCommandList == SW_FALSE || _pDevice == nullptr )
            return;
        _pDevice->_liveCommandLists.remove( this );
        _pDevice->freeOnlineBlocksDeferred( _ownState );
        _pDevice->releaseCommandListEntryDeferred( std::move( _entry ) );
    }

    void D3D12RHICommandContext::writeTimestamp( uint32 slotIndex )
    {
        ID3D12QueryHeap* pHeap                 = ( _bCommandList != SW_FALSE && _pDevice != nullptr ) ? _pDevice->getTimestampHeap() : nullptr;
        const bool       bCannotWriteTimestamp = pHeap == nullptr || slotIndex >= constant::render::kMaxGPUTimestampSlot || _entry._list == nullptr;
        if ( bCannotWriteTimestamp )
            return;
        _entry._list->EndQuery( pHeap, D3D12_QUERY_TYPE_TIMESTAMP, _pDevice->getTimestampBase() + slotIndex );
        if ( _type == D3D12_COMMAND_LIST_TYPE_COMPUTE )
            _pDevice->markComputeQueueTimestampWritten( slotIndex );
        else
            _pDevice->markTimestampWritten( slotIndex );
    }

    void D3D12RHICommandContext::detachFromDevice()
    {
        // 디바이스가 종료되는 중이다. 반납하지 않고 놓는다. 온라인 블록 풀과 리스트 풀은
        // 디바이스가 곧 통째로 비운다.
        _ownState     = D3D12RHIDevice::RecordingState{};
        _entry        = D3D12RHIDevice::CommandListEntry{};
        _pCommandList = nullptr;
        _pDevice      = nullptr;
    }

    void D3D12RHICommandContext::beginCommandList()
    {
        if ( _bCommandList == SW_FALSE )
            return;
        _ownState.resetForRecording();
        beginRecording();
        _mapTextureState.clear();
        _mapBufferState.clear();
        _swapChainState.reset();
        _bListStates = SW_FALSE;
        if ( _pDevice == nullptr )
            return;
        _bListStates = _pDevice->isParallelRecording() ? SW_TRUE : SW_FALSE;

        // 리스트 객체는 프레임을 넘어 재사용된다(FrameGraphExecutor::_frameCommand 가 대표적이다). 그런데 그
        // 재사용은 얼로케이터 재사용이기도 해서, 직전 프레임에 제출한 커맨드를 GPU 가 아직 읽는 중에
        // Reset 을 호출하는 계약 위반이 된다("command allocator is being reset before previous executions
        // have completed" → 커맨드 메모리 덮어쓰기 → DEVICE_HUNG).
        // 그래서 두 번째 기록부터는 쌍을 통째로 교체한다. 쓰던 쌍은 펜스 통과 후 반납하고(대기 없음),
        // 새 쌍은 이미 펜스를 통과한 것만 들어 있는 풀에서 빌린다. 풀은 in-flight 깊이만큼만 늘어난다.
        if ( _bEntryDirty != SW_FALSE )
        {
            _pDevice->releaseCommandListEntryDeferred( std::move( _entry ) );
            _entry        = _pDevice->acquireCommandListEntry( _type );
            _pCommandList = _entry._list.Get();
            _bEntryDirty  = SW_FALSE;
        }

        if ( _entry._list == nullptr || _entry._allocator == nullptr )
            return;

        // 여기까지 왔으면 이 쌍은 이 리스트 전용이고 GPU 펜스도 통과한 상태다. 바로 Reset 해도 된다.
        if ( D3DInfoQueueUtil::isHrSuccess( _entry._allocator->Reset(), "Reset" ) == false )
            return;
        if ( D3DInfoQueueUtil::isHrSuccess( _entry._list->Reset( _entry._allocator.Get(), nullptr ), "Reset" ) == false )
            return;

        _bEntryDirty          = SW_TRUE;
        _ownState._bRecording = SW_TRUE;
        // 힙, 루트 시그니처, bindless 테이블은 리스트마다 한 번 바인딩한다. 이후에는 루트 CBV, 슬롯 테이블, 루트 상수만 바꾼다. 컴퓨트 큐 리스트는 컴퓨트 루트만 받는다.
        if ( _type == D3D12_COMMAND_LIST_TYPE_COMPUTE )
            _pDevice->bindBindlessComputeRootState( _entry._list.Get() );
        else
            _pDevice->bindBindlessRootState( _entry._list.Get() );
    }

    void D3D12RHICommandContext::endCommandListNative()
    {
        if ( _bCommandList == SW_FALSE )
            return;
        // Close 실패는 기록 중 잘못된 명령이 있었다는 뜻이다. 그 리스트를 제출하면 장치가 제거되므로 이유와 함께 멈춘다.
        if ( _entry._list != nullptr )
            D3DInfoQueueUtil::requireHr( _entry._list->Close(), "ID3D12GraphicsCommandList::Close (command list)" );
        // 이 리스트가 확정한 슬롯 테이블(온라인 블록)은 제출 뒤 GPU 가 읽는다. 얼로케이터처럼 펜스 뒤에 돌려준다.
        if ( _pDevice != nullptr )
            _pDevice->freeOnlineBlocksDeferred( _ownState );
    }

    namespace
    {
        struct D3D12RHICommandContextInternal
        {
            /** @brief 엔진 load op 을 네이티브 패스의 시작 접근으로 옮깁니다. */
            static constexpr auto kArrBeginningAccess = EnumArray<RHIRenderPassLoadOp, D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE>::makeKeyed( {
                {   RHIRenderPassLoadOp::Clear,    D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR},
                {    RHIRenderPassLoadOp::Load, D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE},
                {RHIRenderPassLoadOp::DontCare,  D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD},
            } );

            static D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE toBeginningAccess( RHIRenderPassLoadOp loadOp ) { return kArrBeginningAccess[loadOp]; }

            /** @brief 엔진 store op 을 네이티브 패스의 끝 접근으로 옮깁니다. */
            static D3D12_RENDER_PASS_ENDING_ACCESS_TYPE toEndingAccess( RHIRenderPassStoreOp storeOp )
            {
                return storeOp == RHIRenderPassStoreOp::DontCare ? D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD : D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
            }

            static constexpr auto kArrD3D12BufferState = EnumArray<RHIBufferState, D3D12_RESOURCE_STATES>::makeKeyed( {
                {          RHIBufferState::Common,                               D3D12_RESOURCE_STATE_COMMON                                                  },
                {  RHIBufferState::ShaderResource,                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
                { RHIBufferState::UnorderedAccess,                                                                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
                {RHIBufferState::IndirectArgument,                                                                      D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT},
                { RHIBufferState::CopyDestination,                                                                              D3D12_RESOURCE_STATE_COPY_DEST},
                // 정점 버퍼는 셰이더도 읽는다(모프 · 스킨 컴퓨트가 풀을 SRV 로) — 읽기 상태는 합칠 수 있다. GPU 전용 정점 버퍼가 이 상태로 돌아온다.
                {RHIBufferState::VertexOrConstant,
                 D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
                {           RHIBufferState::Index,                                                                           D3D12_RESOURCE_STATE_INDEX_BUFFER},
                {      RHIBufferState::CopySource,                                                                            D3D12_RESOURCE_STATE_COPY_SOURCE},
            } );
        };
    } // namespace

    ID3D12GraphicsCommandList4* D3D12RHICommandContext::commandListForRecord()
    {
        if ( _pState != nullptr )
            _pState->_bRecordedAny = SW_TRUE;
        return _pCommandList;
    }

    void D3D12RHICommandContext::ensureRecording()
    {
        if ( _pDevice == nullptr || _pState->_bRecording != SW_FALSE )
            return;
        _pDevice->prepareRecordingSlot();
        ID3D12CommandAllocator* pAllocator = _pDevice->currentAllocator();
        if ( pAllocator == nullptr || _pCommandList == nullptr )
            return;
        // 얼로케이터 · 리스트 리셋이 실패하면(GPU 가 아직 쓰는 얼로케이터, 장치 분실) 닫힌 리스트에 기록하게 된다 — 이어 갈 수 없어 멈춘다.
        D3DInfoQueueUtil::requireHr( pAllocator->Reset(), "ID3D12CommandAllocator::Reset" );
        D3DInfoQueueUtil::requireHr( commandListForRecord()->Reset( pAllocator, nullptr ), "ID3D12GraphicsCommandList::Reset" );
        _pState->_bRecording     = SW_TRUE;
        _pState->_boundNativePSO = nullptr; // 새 리스트에는 아직 아무 PSO 도 안 걸렸다. 캐시를 무효로 한다.
        _pState->_geometry.invalidate();    // 정점 · 인덱스 버퍼도 Reset 으로 풀렸다
        for ( D3D12RHIDevice::RecordingState::SlotTableState& slotState : _pState->_arrSlotState )
        {
            slotState = D3D12RHIDevice::RecordingState::SlotTableState{}; // 새 리스트에는 슬롯 테이블도 없다. 첫 드로우가 다시 굳힌다.
        }
        beginRecording();
        // 힙 · 루트 시그니처 · 텍스처 배열 테이블은 리스트가 열릴 때 한 번 건다. 이후 bind*() 는 루트 CBV(상수버퍼)와 슬롯 테이블(t · u)만 바꾼다.
        _pDevice->bindBindlessRootState( _pCommandList );
    }

    D3D12_GPU_VIRTUAL_ADDRESS D3D12RHICommandContext::resolveBufferAddress( RHIDescriptorIndex index, bool bUAV, bool bConstantBuffer ) const
    {
        const RHIBindlessReadSlot* const pSlot = _pDevice->findBindlessReadSlot( index, bUAV );
        if ( pSlot == nullptr )
            return 0;
        D3D12_GPU_VIRTUAL_ADDRESS address = pSlot->getGPUAddress();
        if ( bConstantBuffer && address != 0 )
        {
            // 링 상수버퍼(createBuffer(Constant))는 프레임 슬롯마다 정렬 크기만큼 떨어진 자리에 쓴다(링이 아니면 크기가 0 이다).
            // updateConstantBuffer 가 이번 프레임 슬롯에 썼으므로 같은 슬롯 주소를 건다.
            const uint32 alignedSize = pSlot->getCBAlignedSize();
            address += static_cast<D3D12_GPU_VIRTUAL_ADDRESS>( _pDevice->_frameFenceRing.getRecordingSlot() ) * alignedSize;
        }
        return address;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE D3D12RHICommandContext::resolveOfflineView( RHIDescriptorIndex index, bool bUAV ) const
    {
        const RHIBindlessReadSlot* const pSlot = _pDevice->findBindlessReadSlot( index, bUAV );
        if ( pSlot == nullptr )
            return D3D12_CPU_DESCRIPTOR_HANDLE{};
        return D3D12_CPU_DESCRIPTOR_HANDLE{ static_cast<SIZE_T>( pSlot->getOfflineView() ) };
    }

    bool D3D12RHICommandContext::allocateOnlineDescriptors( uint32 count, uint32& outBase )
    {
        if ( _pState->_onlineCursor + count > _pState->_onlineEnd )
        {
            const uint32 block = _pDevice->allocateOnlineBlock();
            if ( block == UINT32_MAX )
                return false;
            _pState->_listOnlineBlock.push_back( block );
            _pState->_onlineCursor = D3D12RHIDevice::kBindlessDescriptorCapacity + block * D3D12RHIDevice::kOnlineBlockDescriptorCount;
            _pState->_onlineEnd    = _pState->_onlineCursor + D3D12RHIDevice::kOnlineBlockDescriptorCount;
        }
        outBase = _pState->_onlineCursor;
        _pState->_onlineCursor += count;
        return true;
    }

    bool D3D12RHICommandContext::writeSlotTable( const D3D12_CPU_DESCRIPTOR_HANDLE* pSlots, uint32 count, D3D12_CPU_DESCRIPTOR_HANDLE nullView,
                                                 D3D12_GPU_DESCRIPTOR_HANDLE& outTable )
    {
        const bool bInvalidSlotTableRequest = count == 0 || count > D3D12RHIDevice::kMaxSlotTableSize || nullView.ptr == 0;
        if ( bInvalidSlotTableRequest )
            return false;
        uint32 base{ 0 };
        if ( allocateOnlineDescriptors( count, base ) == false )
            return false;

        // 원본은 슬롯마다 흩어져 있고(오프라인 힙 여기저기) 목적지는 연속 구간 하나다. CopyDescriptors 의 N:1 형태다.
        D3D12_CPU_DESCRIPTOR_HANDLE arrSource[D3D12RHIDevice::kMaxSlotTableSize]{};
        UINT                        arrSourceSize[D3D12RHIDevice::kMaxSlotTableSize]{};
        for ( uint32 slot = 0; slot < count; ++slot )
        {
            arrSource[slot]     = ( pSlots[slot].ptr != 0 ) ? pSlots[slot] : nullView;
            arrSourceSize[slot] = 1;
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE destination     = _pDevice->shaderVisibleCPUAt( base );
        const UINT                        destinationSize = count;
        _pDevice->_device->CopyDescriptors( 1, &destination, &destinationSize, count, arrSource, arrSourceSize, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV );
        outTable = _pDevice->shaderVisibleGPUAt( base );
        return true;
    }

    bool D3D12RHICommandContext::flushBindings( RHIBindPoint point )
    {
        if ( _pDevice->_rootSignature == nullptr )
            return false;
        const bool                                      bCompute    = point == RHIBindPoint::Compute;
        RHIShaderSlots&                                 slots       = _bindings.getSlots( point );
        D3D12RHIDevice::RecordingState::SlotTableState& state       = _pState->_arrSlotState[static_cast<uint32>( point )];
        const RHIDrawDiagnostics&                       diagnostics = _pDevice->getDrawDiagnostics();

        // 상수버퍼는 디스크립터 테이블이 아니라 루트 CBV(GPU 주소)다. 힙에 쓸 일이 없고 슬롯 b# 이 곧 루트 파라미터다. 뗀 칸은 0 으로 채운 버퍼다(루트 CBV 는 null 을 읽을 수 없다).
        if ( slots.isDirty( RHIShaderSlotType::ConstantBuffer ) )
        {
            slots.flush( RHIShaderSlotType::ConstantBuffer, [&]( uint32 slot, RHIDescriptorIndex index )
            {
                D3D12_GPU_VIRTUAL_ADDRESS address = index != kInvalidDescriptorIndex ? resolveBufferAddress( index, false, true ) : 0;
                if ( address == 0 )
                {
                    if ( index != kInvalidDescriptorIndex )
                        diagnostics.reportDescriptorNotRegistered( "b", slot, index );
                    address = _pDevice->getNullConstantBufferAddress();
                }
                if ( bCompute )
                    commandListForRecord()->SetComputeRootConstantBufferView( D3D12RHIDevice::kCBVRootParam0 + slot, address );
                else
                    commandListForRecord()->SetGraphicsRootConstantBufferView( D3D12RHIDevice::kCBVRootParam0 + slot, address );
            } );
        }

        // t# · u# → 오프라인 뷰 표. 뷰가 실제로 달라질 때만 테이블을 더럽힌다 — 바인더는 드로우마다 같은 버퍼를 다시 걸므로(PSO 가 바뀌어도 인스턴스 버퍼 · 머티리얼 버퍼는
        // 대개 그대로다) 무조건 표시하면 드로우마다 디스크립터를 온라인 힙에 복사한다. 언리얼 FD3D12DescriptorCache 도 테이블 내용이 그대로면 이미 건 테이블을 그대로 쓴다.
        const auto resolveView = [&]( const utf8* pType, uint32 slot, RHIDescriptorIndex index, bool bUAV )
        {
            if ( index == kInvalidDescriptorIndex )
                return D3D12_CPU_DESCRIPTOR_HANDLE{};
            const D3D12_CPU_DESCRIPTOR_HANDLE view = resolveOfflineView( index, bUAV );
            if ( view.ptr == 0 )
                diagnostics.reportDescriptorNotRegistered( pType, slot, index );
            return view;
        };
        if ( slots.isDirty( RHIShaderSlotType::ShaderResource ) )
        {
            slots.flush( RHIShaderSlotType::ShaderResource, [&]( uint32 slot, RHIDescriptorIndex index )
            {
                // 텍스처 칸(t16..)은 에뮬 백엔드의 것이다 — 여기서는 셰이더가 힙을 번호로 읽는다.
                if ( slot >= shaderslot::kSRVSlotCount )
                    return;
                const D3D12_CPU_DESCRIPTOR_HANDLE view = resolveView( "t", slot, index, false );
                if ( state._arrSRV[slot].ptr == view.ptr )
                    return;
                state._arrSRV[slot] = view;
                state._bSRVDirty    = SW_TRUE;
            } );
        }
        if ( slots.isDirty( RHIShaderSlotType::UnorderedAccess ) )
        {
            slots.flush( RHIShaderSlotType::UnorderedAccess, [&]( uint32 slot, RHIDescriptorIndex index )
            {
                // RW 텍스처 칸(u4..u6)도 에뮬 백엔드의 것이다.
                if ( shaderslot::UAVSlotUtil::isBufferSlot( slot ) == false )
                    return;
                const D3D12_CPU_DESCRIPTOR_HANDLE view = resolveView( "u", slot, index, true );
                if ( state._arrUAV[slot].ptr == view.ptr )
                    return;
                state._arrUAV[slot] = view;
                state._bUAVDirty    = SW_TRUE;
            } );
        }

        if ( state._bSRVDirty != SW_FALSE )
        {
            D3D12_GPU_DESCRIPTOR_HANDLE table{};
            if ( writeSlotTable( state._arrSRV, shaderslot::kSRVSlotCount, _pDevice->offlineDescriptorAt( D3D12RHIDevice::kOfflineNullSRVIndex ), table ) == false )
                return false;
            if ( bCompute )
                commandListForRecord()->SetComputeRootDescriptorTable( D3D12RHIDevice::kSRVTableParam, table );
            else
                commandListForRecord()->SetGraphicsRootDescriptorTable( D3D12RHIDevice::kSRVTableParam, table );
            state._bSRVDirty = SW_FALSE;
        }
        // u 테이블 — 컴퓨트는 셰이더 소유 버퍼 · 메시지 링, 그래픽스는 셰이더 메시지 링(u7, bindGPUMessageRing)만 건다.
        if ( state._bUAVDirty != SW_FALSE )
        {
            D3D12_GPU_DESCRIPTOR_HANDLE table{};
            if ( writeSlotTable( state._arrUAV, shaderslot::kComputeUAVSlotCount, _pDevice->offlineDescriptorAt( D3D12RHIDevice::kOfflineNullUAVIndex ), table ) == false )
                return false;
            if ( bCompute )
                commandListForRecord()->SetComputeRootDescriptorTable( D3D12RHIDevice::kUAVTableParam, table );
            else
                commandListForRecord()->SetGraphicsRootDescriptorTable( D3D12RHIDevice::kUAVTableParam, table );
            state._bUAVDirty = SW_FALSE;
        }

        RHIRecordingBindings::RootConstants& constants = _bindings.getRootConstants( point );
        if ( constants.isDirty() )
        {
            const uint32 first = constants._dirtyBegin;
            const uint32 count = constants._dirtyEnd - constants._dirtyBegin;
            if ( bCompute )
                commandListForRecord()->SetComputeRoot32BitConstants( D3D12RHIDevice::kRootConstantsParam, count, constants._arrDword + first, first );
            else
                commandListForRecord()->SetGraphicsRoot32BitConstants( D3D12RHIDevice::kRootConstantsParam, count, constants._arrDword + first, first );
            constants.markFlushed();
        }
        return true;
    }

    bool D3D12RHICommandContext::prepareDraw( bool bIndexed )
    {
        const D3D12RHIDevice::D3D12PipelineStateRecord* pRecord = requirePipeline( _pDevice->_pipelineStates.find( _bindings._graphicsPSO ), RHIBindPoint::Graphics,
                                                                                   D3D12RHIDevice::D3D12PipelineStateRecord::hasPipeline );
        // 루트 시그니처는 리스트가 열릴 때 이미 걸렸다(bindBindlessRootState). 루트 인자는 PSO 를 바꿔도 남는다.
        if ( _pState->_boundNativePSO != _bindings._graphicsPSO )
        {
            commandListForRecord()->SetPipelineState( pRecord->_pso.Get() );
            commandListForRecord()->OMSetStencilRef( pRecord->_stencilRef );
            commandListForRecord()->IASetPrimitiveTopology( pRecord->_topology );
            _pState->_boundNativePSO = _bindings._graphicsPSO;
        }
        if ( flushBindings( RHIBindPoint::Graphics ) == false )
            return false;
        if ( bindMeshVertexBufferForDraw( pRecord->_vertexLayout ) == false )
            return false;
        return bIndexed == false || bindIndexBufferForDraw();
    }

    bool D3D12RHICommandContext::prepareDispatch()
    {
        const D3D12RHIDevice::D3D12PipelineStateRecord* pRecord = requirePipeline( _pDevice->_pipelineStates.find( _bindings._computePSO ), RHIBindPoint::Compute,
                                                                                   D3D12RHIDevice::D3D12PipelineStateRecord::hasPipeline );
        // 리스트의 PSO 는 하나다 — 컴퓨트를 걸면 다음 드로우가 그래픽스 PSO 를 다시 건다.
        if ( _pState->_boundNativePSO != _bindings._computePSO )
        {
            commandListForRecord()->SetPipelineState( pRecord->_pso.Get() );
            _pState->_boundNativePSO = _bindings._computePSO;
        }
        return flushBindings( RHIBindPoint::Compute );
    }

    bool D3D12RHICommandContext::bindMeshVertexBufferForDraw( const RHIVertexLayout& layout )
    {
        // PSO 가 읽는 슬롯에만 버퍼를 건다(정점 입력이 없는 셰이더는 레이아웃이 비어 아무 슬롯도 읽지 않는다). 건 뒤에 부서진 버퍼(세대가 달라 풀리지 않는다)면 드로우를 버린다.
        return _bindings._geometry.bindVertexBuffersForDraw( _pDevice->getDrawDiagnostics(), layout, [this]( uint32 slot, const RHIBufferBinding& binding )
        {
            ID3D12Resource* const pVb = _pDevice->resolveBuffer( binding._buffer );
            if ( pVb == nullptr )
                return false;
            // IA 바인딩은 리스트 Reset 까지 남는다(PSO 를 바꿔도 그대로) — 이 리스트에 이미 건 같은 버퍼는 다시 걸지 않는다.
            if ( _pState->_geometry.updateVertexSlot( slot, binding, pVb ) == false )
                return true;
            const UINT64             width = pVb->GetDesc().Width; // GetDesc 는 서술 구조체를 값으로 돌려준다 — 걸 때 한 번만
            D3D12_VERTEX_BUFFER_VIEW vbv{};
            vbv.BufferLocation = pVb->GetGPUVirtualAddress() + binding._offset;
            vbv.SizeInBytes    = static_cast<UINT>( width > binding._offset ? width - binding._offset : 0 );
            vbv.StrideInBytes  = binding._stride;
            commandListForRecord()->IASetVertexBuffers( slot, 1, &vbv );
            return true;
        } );
    }

    bool D3D12RHICommandContext::bindIndexBufferForDraw()
    {
        return _bindings._geometry.bindIndexBufferForDraw( _pDevice->getDrawDiagnostics(), [this]( const RHIBufferBinding& binding )
        {
            ID3D12Resource* const pIb = _pDevice->resolveBuffer( binding._buffer );
            if ( pIb == nullptr )
                return false;
            if ( _pState->_geometry.updateIndexBuffer( binding, pIb ) == false )
                return true;
            const UINT64            width = pIb->GetDesc().Width;
            D3D12_INDEX_BUFFER_VIEW ibv{};
            ibv.BufferLocation = pIb->GetGPUVirtualAddress() + binding._offset;
            ibv.SizeInBytes    = static_cast<UINT>( width > binding._offset ? width - binding._offset : 0 );
            ibv.Format         = binding.isIndex16Bit() ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
            commandListForRecord()->IASetIndexBuffer( &ibv );
            return true;
        } );
    }

    D3D12_RESOURCE_STATES D3D12RHICommandContext::toQueueState( D3D12_RESOURCE_STATES state ) const
    {
        if ( isComputeQueueList() == false || ( state & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ) == 0 )
            return state;
        return ( state & ~D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ) | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }

    uint32 D3D12RHICommandContext::appendTextureBarriers( RHITextureHandle texture, D3D12_RESOURCE_STATES requestedState, const RHISubresourceRange& range )
    {
        const D3D12_RESOURCE_STATES          newState    = toQueueState( requestedState );
        D3D12RHIDevice::TextureRecord* const pRecord     = _pDevice->findTextureRecord( texture );
        const bool                           bNoResource = pRecord == nullptr || pRecord->_resource == nullptr;
        if ( bNoResource )
            return 0;
        // 일부 밉 · 면만 옮기면 서브리소스마다 낸다.
        ID3D12Resource* const pResource = pRecord->_resource.Get();
        return selectTextureState( texture, *pRecord, range, newState ).transitionTo( range, newState, [this, pResource, newState]( uint32 subresource, D3D12_RESOURCE_STATES stateBefore )
        {
            // kWholeResource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES
            _listBarrierScratch.push_back( D3D12RHIResourcePreset::makeTransitionBarrier( pResource, stateBefore, newState, subresource ) );
        } );
    }

    void D3D12RHICommandContext::flushBarrierScratch()
    {
        if ( _listBarrierScratch.empty() )
            return;
        commandListForRecord()->ResourceBarrier( static_cast<UINT>( _listBarrierScratch.size() ), _listBarrierScratch.data() );
        _listBarrierScratch.clear();
    }

    RHITrackedSubresourceState<D3D12_RESOURCE_STATES>& D3D12RHICommandContext::selectTextureState( RHITextureHandle texture, D3D12RHIDevice::TextureRecord& record, const RHISubresourceRange& range, D3D12_RESOURCE_STATES desired )
    {
        if ( _bListStates == SW_FALSE )
            return record._state;
        const auto [itState, bFirst] = _mapTextureState.try_emplace( texture, record._state );
        if ( bFirst )
            itState->second.require( range, desired );
        return itState->second._exit;
    }

    RHITrackedState<D3D12_RESOURCE_STATES>& D3D12RHICommandContext::selectBufferState( RHIBufferHandle buffer, D3D12RHIDevice::BufferRecord& record, D3D12_RESOURCE_STATES desired )
    {
        if ( _bListStates == SW_FALSE )
            return record._state;
        const auto [itState, bFirst] = _mapBufferState.try_emplace( buffer, record._state );
        if ( bFirst )
            itState->second.require( desired );
        return itState->second._exit;
    }

    RHITrackedState<D3D12_RESOURCE_STATES>& D3D12RHICommandContext::selectSwapChainState( D3D12RHISwapChain& swapChain )
    {
        if ( _bListStates == SW_FALSE || &swapChain != &_pDevice->_swapChain )
            return swapChain.getTrackedState();
        if ( _swapChainState.has_value() == false )
            _swapChainState.emplace( swapChain.getTrackedState() );
        return _swapChainState->_exit;
    }

    void D3D12RHICommandContext::transitionSwapChain( D3D12RHISwapChain& swapChain, D3D12_RESOURCE_STATES stateAfter )
    {
        const bool                              bUntouched = _swapChainState.has_value() == false;
        RHITrackedState<D3D12_RESOURCE_STATES>& state      = selectSwapChainState( swapChain );
        if ( bUntouched && _swapChainState.has_value() )
            _swapChainState->require( stateAfter );
        swapChain.transitionTo( commandListForRecord(), state, stateAfter );
    }

    void D3D12RHICommandContext::publishListStates( D3D12RHICommandContext& frameStream )
    {
        if ( _bListStates == SW_FALSE )
            return;
        // 이어지는 ResourceBarrier 의 앞 상태는 앞 전이의 뒤 상태와 같아야 한다("The application must ensure that the before and after states of consecutive calls to ResourceBarrier agree").
        // 상태가 UAV 로 같으면 전이가 없는 대신 앞 리스트의 UAV 쓰기를 이 리스트가 기다리게 한다. 앞 리스트가 쓰지 않았으면 남는 배리어 하나다.
        // https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12
        const auto addEntryBarrier = [&frameStream]( ID3D12Resource* pResource, uint32 subresource, D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES entry )
        {
            if ( current != entry )
                frameStream._listBarrierScratch.push_back( D3D12RHIResourcePreset::makeTransitionBarrier( pResource, current, entry, subresource ) );
            else if ( entry == D3D12_RESOURCE_STATE_UNORDERED_ACCESS )
                frameStream._listBarrierScratch.push_back( D3D12RHIResourcePreset::makeUAVBarrier( pResource ) );
        };
        for ( const auto& [texture, listState] : _mapTextureState )
        {
            D3D12RHIDevice::TextureRecord* const pRecord = _pDevice->findTextureRecord( texture );
            if ( pRecord == nullptr )
                continue;
            ID3D12Resource* const pResource = pRecord->_resource.Get();
            pRecord->_state.publish( listState._entry, listState._exit, [&addEntryBarrier, pResource]( uint32 subresource, D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES entry )
            { addEntryBarrier( pResource, subresource, current, entry ); } );
        }
        for ( const auto& [buffer, listState] : _mapBufferState )
        {
            D3D12RHIDevice::BufferRecord* const pRecord = _pDevice->findBufferRecord( buffer );
            if ( pRecord == nullptr )
                continue;
            ID3D12Resource* const pResource = pRecord->_resource.Get();
            pRecord->_state.publish( listState._entry, listState._exit, [&addEntryBarrier, pResource]( D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES entry )
            { addEntryBarrier( pResource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, current, entry ); } );
        }
        if ( _swapChainState.has_value() )
        {
            ID3D12Resource* const pBackBuffer = _pDevice->_swapChain.getCurrentBackBuffer();
            _pDevice->_swapChain.getTrackedState().publish( _swapChainState->_entry, _swapChainState->_exit, [&addEntryBarrier, pBackBuffer]( D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES entry )
            {
                if ( pBackBuffer != nullptr )
                    addEntryBarrier( pBackBuffer, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, current, entry );
            } );
        }
        if ( frameStream._listBarrierScratch.empty() )
            return;
        SW_PROFILE_COUNT( "RT.Barrier.listEntry", frameStream._listBarrierScratch.size() );
        frameStream.endRenderPass(); // 네이티브 렌더 패스 안에서는 배리어를 낼 수 없다
        frameStream.flushBarrierScratch();
    }

    void D3D12RHICommandContext::transitionTexture( RHITextureHandle texture, D3D12_RESOURCE_STATES requestedState, const RHISubresourceRange& range )
    {
        (void)appendTextureBarriers( texture, requestedState, range );
        flushBarrierScratch();
    }

    bool D3D12RHICommandContext::tryGetTextureTransitionState( const RHITextureTransition& transition, D3D12_RESOURCE_STATES& outState ) const
    {
        const D3D12RHIDevice::TextureRecord* const pRecord = _pDevice->findTextureRecord( transition._texture );
        if ( pRecord == nullptr )
            return false;
        const bool bDepth = pRecord->_offscreen._bHasDSV != SW_FALSE;
        switch ( transition._state )
        {
            case RHITextureState::ShaderResource:
            {
                // 첨부가 없는 텍스처는 COMMON 에서 SRV 로 암묵 승격된다 — 옮길 것이 없다.
                if ( pRecord->_offscreen._bHasRTV == SW_FALSE && bDepth == false )
                    return false;
                // 모든 셰이더 단계의 읽기다(픽셀 단계만이면 컴퓨트 · 정점 셰이더의 SRV 읽기가 틀린 상태다). 컴퓨트 큐 리스트는 아래 상태 거르기가 PIXEL 을 뺀다.
                outState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                return true;
            }
            case RHITextureState::RenderTarget:
            {
                outState = bDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
                return true;
            }
            case RHITextureState::UnorderedAccess:
            {
                // COMMON 은 SRV 로만 암묵 승격된다. UAV 는 명시 전이가 필요하다(readback 이 레코드 상태로 되돌린다).
                outState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                return true;
            }
            case RHITextureState::Count: // 끝 표식이라 상태가 아니다
            {
                break;
            }
        }
        return false;
    }

    void D3D12RHICommandContext::transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count )
    {
        // 배열 하나로 낸다 — ResourceBarrier 는 배열을 원소마다 부른 것처럼 차례대로 처리하고, 묶어 내는 것이 문서의 권장이다
        // (https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-resourcebarrier "Transitions should be batched together").
        for ( uint32 index = 0; index < count; ++index )
        {
            const RHITextureTransition& transition = pTransition[index];
            if ( transition._texture == kRHIBackBufferTexture )
            {
                // 백버퍼. 뎁스로 쓰이는 일은 없다. 스왑체인은 제 상태를 들고 따로 낸다.
                if ( transition._state == RHITextureState::RenderTarget )
                    transitionSwapChain( _pDevice->_swapChain, D3D12_RESOURCE_STATE_RENDER_TARGET );
                continue;
            }
            D3D12_RESOURCE_STATES state{};
            if ( tryGetTextureTransitionState( transition, state ) )
                (void)appendTextureBarriers( transition._texture, state, transition._range );
        }
        flushBarrierScratch();
    }

    // 길이 유지(긴 함수 정리 기준): 같은 포맷 복사 · 리졸브의 상태 전이 순서가 곧 의미라 나누지 않는다.
    void D3D12RHICommandContext::blitTextureNative( const RHICheckedTextureBlit& blit )
    {
        const RHITextureHandle source           = blit.getSource();
        const RHITextureHandle destination      = blit.getDestination();
        const bool             bSourceBack      = source == kRHIBackBufferTexture;
        const bool             bDestinationBack = destination == kRHIBackBufferTexture;
        ID3D12Resource* const  pSourceResource  = bSourceBack ? _pDevice->_swapChain.getCurrentBackBuffer() : _pDevice->resolveTexture( source );
        ID3D12Resource* const  pDestination     = bDestinationBack ? _pDevice->_swapChain.getCurrentBackBuffer() : _pDevice->resolveTexture( destination );
        if ( pSourceResource == nullptr || pDestination == nullptr )
            return;

        // 스왑체인 백버퍼의 상태는 스왑체인 객체만 바꾼다. 오프스크린은 추적 상태가 서브리소스마다 옮긴다.
        const D3D12_RESOURCE_STATES backStateBefore  = bSourceBack ? selectSwapChainState( _pDevice->_swapChain ).load() : D3D12_RESOURCE_STATE_PRESENT;
        const D3D12_RESOURCE_STATES sourceState      = blit.isResolve() ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE;
        const D3D12_RESOURCE_STATES destinationState = blit.isResolve() ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST;
        if ( bSourceBack )
            transitionSwapChain( _pDevice->_swapChain, sourceState );
        else
            transitionTexture( source, sourceState );
        if ( bDestinationBack )
            transitionSwapChain( _pDevice->_swapChain, destinationState );
        else
            transitionTexture( destination, destinationState );

        if ( blit.isResolve() )
        {
            // https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-resolvesubresource
            commandListForRecord()->ResolveSubresource( pDestination, 0, pSourceResource, 0, DXGIFormatRow::toNative( blit.getFormat() ) );
        }
        else
        {
            // 밉 0 · 면 0 만 옮긴다(형식 · 크기는 공용 입구가 맞췄다). CopyResource 는 밉 수까지 같아야 하고 나머지 밉도 옮겨 다른 백엔드와 결과가 갈린다.
            // https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copytextureregion
            const D3D12_TEXTURE_COPY_LOCATION sourceLocation      = D3D12RHIResourcePreset::makeSubresourceLocation( pSourceResource, 0 );
            const D3D12_TEXTURE_COPY_LOCATION destinationLocation = D3D12RHIResourcePreset::makeSubresourceLocation( pDestination, 0 );
            commandListForRecord()->CopyTextureRegion( &destinationLocation, 0, 0, 0, &sourceLocation, nullptr );
        }

        // 계약: 원본은 셰이더 읽기(백버퍼는 앞 상태), 대상은 렌더 타깃(백버퍼는 PRESENT)으로 남는다(`IRHIPassCommandList::blitTexture`).
        if ( bSourceBack )
            transitionSwapChain( _pDevice->_swapChain, backStateBefore );
        else
            transitionTexture( source, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE );
        if ( bDestinationBack )
            transitionSwapChain( _pDevice->_swapChain, D3D12_RESOURCE_STATE_PRESENT );
        else
            transitionTexture( destination, D3D12_RESOURCE_STATE_RENDER_TARGET );
    }

    void D3D12RHICommandContext::drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )
    {
        if ( prepareDraw( false ) == false )
            return;
        commandListForRecord()->DrawInstanced( vertexCount, instanceCount, startVertex, startInstance );
    }

    void D3D12RHICommandContext::dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ )
    {
        if ( prepareDispatch() == false )
            return;
        commandListForRecord()->Dispatch( threadGroupCountX, threadGroupCountY, threadGroupCountZ );
    }

    void D3D12RHICommandContext::setViewportNative( const RHIViewport& viewport )
    {
        const D3D12_VIEWPORT d3dViewport = RHIDxRenderState::toViewport<D3D12_VIEWPORT>( viewport );
        commandListForRecord()->RSSetViewports( 1, &d3dViewport );
    }

    void D3D12RHICommandContext::setScissorRectNative( const RHIScissorRect& rect )
    {
        const D3D12_RECT scissor = RHIDxRenderState::toRect( rect );
        commandListForRecord()->RSSetScissorRects( 1, &scissor );
    }

    void D3D12RHICommandContext::drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed )
    {
        ID3D12CommandSignature* const pSignature = bIndexed ? _pDevice->_drawIndexedCommandSignature.Get() : _pDevice->_drawCommandSignature.Get();
        ID3D12Resource* const         pArgs      = _pDevice->resolveBuffer( args.getArgumentBuffer() );
        if ( pSignature == nullptr || pArgs == nullptr )
            return;
        // 개수 버퍼가 있으면 GPU 가 적어 둔 개수를 쓴다(커맨드 수는 상한). ExecuteIndirect 는 둘을 같이 받는다. 준 개수 버퍼가 부서졌으면 상한만큼 그리지 않고 버린다.
        const RHIBufferHandle     countBuffer    = args.getCountBuffer();
        ID3D12Resource* const     pCountResource = countBuffer != nullptr ? _pDevice->resolveBuffer( countBuffer ) : nullptr;
        const RHIIndirectDrawPath path           = RHIIndirectDrawPathInfo::select( countBuffer != nullptr, true, pCountResource != nullptr, true );
        if ( path == RHIIndirectDrawPath::Drop )
        {
            SW_LOG_ERROR_ONCE_ID( "D3D12.IndirectCountBufferDestroyed", "D3D12 간접 드로우: 개수 버퍼 %# 가 부서져 드로우를 버린다", countBuffer.getPacked() );
            return;
        }
        if ( prepareDraw( bIndexed ) == false )
            return;
        commandListForRecord()->ExecuteIndirect( pSignature, args.getCommandCount(), pArgs, args.getArgumentOffset(), pCountResource,
                                                 ( pCountResource != nullptr ) ? args.getCountOffset() : 0 );
    }

    void D3D12RHICommandContext::drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance )
    {
        if ( prepareDraw( true ) == false )
            return;
        commandListForRecord()->DrawIndexedInstanced( indexCount, instanceCount, startIndex, baseVertex, startInstance );
    }

    void D3D12RHICommandContext::dispatchIndirectNative( const RHICheckedIndirectArgs& args )
    {
        if ( _pDevice->_dispatchCommandSignature == nullptr )
            return;

        ID3D12Resource* pArgs = _pDevice->resolveBuffer( args.getArgumentBuffer() );
        if ( pArgs == nullptr || prepareDispatch() == false )
            return;
        commandListForRecord()->ExecuteIndirect( _pDevice->_dispatchCommandSignature.Get(), 1, pArgs, args.getArgumentOffset(), nullptr, 0 );
    }

    void D3D12RHICommandContext::writeBreadcrumb( uint32 markerID )
    {
        if ( isRecordable( "writeBreadcrumb" ) == false )
            return;
        const D3D12_GPU_VIRTUAL_ADDRESS address = _pDevice->getBreadcrumbAddress( isComputeQueueList() ); // 큐마다 제 버퍼 — 큐 사이 경합이 없다
        if ( address == 0 )
            return;
        // WriteBufferImmediate 는 ID3D12GraphicsCommandList2 의 것이고, 리스트는 그것을 잇는 List4 로 만들어 따로 QueryInterface 하지 않는다.
        // 시작 표지는 [0] 칸에 MARKER_IN(앞선 명령이 모두 시작한 뒤), 끝 표지(GPUBreadcrumbs::kEndMarkerBit)는 [1] 칸에 MARKER_OUT(앞선 명령이 모두 끝난 뒤)으로 쓴다.
        // 소실 뒤 [0] 은 GPU 가 시작한 마지막 패스, [1] 은 끝낸 마지막 패스다.
        // https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_writebufferimmediate_mode
        const bool                                 bEnd = GPUBreadcrumbs::isEndMarker( markerID );
        const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER param{ address + ( bEnd ? sizeof( uint32 ) : 0u ), markerID };
        const D3D12_WRITEBUFFERIMMEDIATE_MODE      mode = bEnd ? D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT : D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_IN;
        commandListForRecord()->WriteBufferImmediate( 1, &param, &mode );
    }

    void D3D12RHICommandContext::beginEventMarker( [[maybe_unused]] const utf8* pName )
    {
        if ( isRecordable( "beginEventMarker" ) == false )
            return;
    #if defined( SW_HAS_PIX )
        PIXBeginEvent( _pCommandList, 0, "%s", pName );
    #endif
    }

    void D3D12RHICommandContext::endEventMarker()
    {
        if ( isRecordable( "endEventMarker" ) == false )
            return;
    #if defined( SW_HAS_PIX )
        PIXEndEvent( _pCommandList );
    #endif
    }

    // 길이 유지(긴 함수 정리 기준): 상태 전이 · 시작 접근 채우기 · 패스 시작 · 뷰포트의 순서가 곧 의미라 나누지 않는다.
    RHIRenderPassBeginResult D3D12RHICommandContext::beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent )
    {
        // 네이티브 렌더 패스다(`ID3D12GraphicsCommandList4::BeginRenderPass` — Vulkan · 언리얼 D3D12RHI 와 같은 모양). 상태 전이는 패스를 열기 전에 끝내고, 지우기는
        // 시작 접근(CLEAR)으로 넘긴다 — 패스 안에서는 배리어 · 복사 · Clear 호출을 할 수 없다(디버그 레이어가 잡는다). 예전에는 OMSetRenderTargets + Clear*View 로
        // 흉내 내 패스 안의 배리어 · 업로드가 DX12 에서만 그냥 지나갔고, load op 의 Load · DontCare 는 뜻이 사라졌다.
        ensureRecording();
        if ( _pDevice == nullptr )
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 장치에서 뗀 컨텍스트(`detachFromDevice`)는 패스를 열지 않는다

        const bool bBindColor = beginInfo._bBindColor != SW_FALSE;
        const bool bHasDepth  = beginInfo._depthTarget != nullptr; // 둘 다 없는 패스는 공용 입구가 거절했다(`hasMissingTarget`)

        D3D12_RENDER_PASS_RENDER_TARGET_DESC arrColorDesc[kMaxColorAttachments]{};
        uint32                               rtCount{ 0 };
        _pState->_bActiveSwapchainRT = SW_FALSE;

        const bool         bBackBuffer = bBindColor && beginInfo._arrColorTarget[0] == kRHIBackBufferTexture;
        D3D12RHISwapChain& swapChain   = bBackBuffer ? _pDevice->useSwapChain( beginInfo._pSwapChain ) : _pDevice->_swapChain;
        outTargetExtent                = swapChain.getImageExtent();
        for ( uint32 attachmentIndex = 0; attachmentIndex < beginInfo.getBoundColorCount(); ++attachmentIndex )
        {
            const RHITextureHandle      colorHandle = beginInfo._arrColorTarget[attachmentIndex];
            D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
            DXGI_FORMAT                 format{ DXGI_FORMAT_UNKNOWN };
            if ( colorHandle == kRHIBackBufferTexture )
            {
                if ( attachmentIndex > 0 )
                    break;
                if ( swapChain.isBackBufferReady() == false )
                    return RHIRenderPassBeginResult::NoBackBuffer; // 그릴 백버퍼가 없다(최소화 · 스왑체인 재생성 중) — 이 패스의 드로우는 알리지 않고 버린다
                transitionSwapChain( swapChain, D3D12_RESOURCE_STATE_RENDER_TARGET );
                rtv                                     = swapChain.getCurrentRTV();
                format                                  = DXGIFormatRow::toNative( swapChain.getFormat() );
                _pState->_bActiveSwapchainRT            = SW_TRUE;
                _pState->_arrActiveColorTarget[rtCount] = kRHIBackBufferTexture;
            }
            else
            {
                const uint32                        slice = beginInfo._arrColorTargetSlice[attachmentIndex];
                const uint32                        mip   = beginInfo._arrColorTargetMip[attachmentIndex];
                D3D12RHIDevice::OffscreenTargetView view{};
                const bool                          bViewMissing = _pDevice->tryGetOffscreenTargetView( colorHandle, slice, mip, view ) == false || view._bHasRTV == SW_FALSE;
                if ( bViewMissing )
                {
                    if ( attachmentIndex > 0 )
                        break;
                    return RHIRenderPassBeginResult::Failed;
                }
                // 그리는 밉만 옮긴다(면은 전체 — 예전과 같다). 같은 텍스처의 다른 밉을 읽는 다운샘플 체인이 그 밉의 상태를 지킨다.
                transitionTexture( colorHandle, D3D12_RESOURCE_STATE_RENDER_TARGET, RHISubresourceRange{ static_cast<uint16>( mip ), 1u, 0u, RHISubresourceRange::kAll } );
                if ( view._bSliceInRange == SW_FALSE )
                {
                    if ( attachmentIndex > 0 )
                        break;
                    return RHIRenderPassBeginResult::Failed;
                }
                if ( attachmentIndex == 0 )
                    outTargetExtent = view._extent;
                rtv                                     = view._rtvHandle;
                format                                  = view._format;
                _pState->_arrActiveColorTarget[rtCount] = colorHandle;
            }

            D3D12_RENDER_PASS_RENDER_TARGET_DESC& colorDesc = arrColorDesc[rtCount++];
            colorDesc.cpuDescriptor                         = rtv;
            colorDesc.BeginningAccess.Type                  = D3D12RHICommandContextInternal::toBeginningAccess( beginInfo._arrLoadOp[attachmentIndex] );
            if ( colorDesc.BeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR )
            {
                colorDesc.BeginningAccess.Clear.ClearValue.Format = format;
                Memory::copy( colorDesc.BeginningAccess.Clear.ClearValue.Color, beginInfo._arrClearColor[attachmentIndex].data(), sizeof( float32 ) * 4u );
            }
            colorDesc.EndingAccess.Type = D3D12RHICommandContextInternal::toEndingAccess( beginInfo._arrStoreOp[attachmentIndex] );
        }

        D3D12_RENDER_PASS_DEPTH_STENCIL_DESC depthDesc{};
        bool                                 bDepthBound{ false };
        _pState->_activeDepthTarget = nullptr;
        if ( bHasDepth )
        {
            D3D12RHIDevice::OffscreenTargetView depthView{};
            const bool                          bDepthFound          = _pDevice->tryGetOffscreenTargetView( beginInfo._depthTarget, beginInfo._depthTargetSlice, beginInfo._depthTargetMip, depthView );
            const bool                          bDepthTargetWritable = bDepthFound && depthView._bHasDSV != SW_FALSE && depthView._bSliceInRange != SW_FALSE;
            if ( bDepthTargetWritable )
            {
                transitionTexture( beginInfo._depthTarget, D3D12_RESOURCE_STATE_DEPTH_WRITE, RHISubresourceRange{ beginInfo._depthTargetMip, 1u, 0u, RHISubresourceRange::kAll } );
                _pState->_activeDepthTarget = beginInfo._depthTarget;
                bDepthBound                 = true;
                if ( bBindColor == false )
                    outTargetExtent = depthView._extent;
                depthDesc.cpuDescriptor             = depthView._dsvHandle;
                depthDesc.DepthBeginningAccess.Type = D3D12RHICommandContextInternal::toBeginningAccess( beginInfo._depthLoadOp );
                depthDesc.DepthEndingAccess.Type    = D3D12RHICommandContextInternal::toEndingAccess( beginInfo._depthStoreOp );
                if ( depthDesc.DepthBeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR )
                {
                    depthDesc.DepthBeginningAccess.Clear.ClearValue.Format               = depthView._format;
                    depthDesc.DepthBeginningAccess.Clear.ClearValue.DepthStencil.Depth   = beginInfo._clearDepth;
                    depthDesc.DepthBeginningAccess.Clear.ClearValue.DepthStencil.Stencil = beginInfo._clearStencil;
                }
                // 스텐실이 있는 포맷이면 깊이와 같이 다룬다(예전 ClearDepthStencilView 가 둘 다 지웠다). 없는 포맷은 접근하지 않는다.
                const bool bStencil = depthView._format == DXGI_FORMAT_D24_UNORM_S8_UINT || depthView._format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                if ( bStencil )
                {
                    depthDesc.StencilBeginningAccess = depthDesc.DepthBeginningAccess;
                    depthDesc.StencilEndingAccess    = depthDesc.DepthEndingAccess;
                }
                else
                {
                    depthDesc.StencilBeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_NO_ACCESS;
                    depthDesc.StencilEndingAccess.Type    = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_NO_ACCESS;
                }
            }
        }
        if ( rtCount == 0 && bDepthBound == false )
            return RHIRenderPassBeginResult::Failed;

        commandListForRecord()->BeginRenderPass( rtCount, rtCount > 0 ? arrColorDesc : nullptr, bDepthBound ? &depthDesc : nullptr, D3D12_RENDER_PASS_FLAG_NONE );

        return RHIRenderPassBeginResult::Begun;
    }

    void D3D12RHICommandContext::endRenderPassNative()
    {
        commandListForRecord()->EndRenderPass();
        _pState->_activeDepthTarget  = nullptr;
        _pState->_bActiveSwapchainRT = SW_FALSE;
    }

    void D3D12RHICommandContext::beginTextureAliasNative( RHITextureHandle texture )
    {
        ID3D12Resource* pResource = _pDevice->resolveTexture( texture );
        if ( pResource == nullptr )
            return;
        // 겹쳐 놓은 텍스처의 전이는 앨리어싱 배리어 뒤여야 한다(그 앞에서는 이 리소스가 활성이 아니다) — 첫 전이를 리스트 앞(`publishListStates`)으로 미루지 않게 여기서 상태를 받는다.
        const D3D12RHIDevice::TextureRecord* const pRecord = _bListStates != SW_FALSE ? _pDevice->findTextureRecord( texture ) : nullptr;
        if ( pRecord != nullptr )
            (void)_mapTextureState.try_emplace( texture, pRecord->_state );
        // 앞 리소스를 특정하지 않는 앨리어싱 배리어 — 같은 힙 바이트를 쓴 어떤 placed 리소스의 일도 이 리소스의 쓰기 앞에 끝난다(D3D12 앨리어싱 규칙).
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type                     = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        barrier.Aliasing.pResourceBefore = nullptr;
        barrier.Aliasing.pResourceAfter  = pResource;
        commandListForRecord()->ResourceBarrier( 1, &barrier );
    }

    void D3D12RHICommandContext::uavBarrierNative( const RHICheckedUAVBarrier& checked )
    {
        recordUAVBarrier( _pDevice->resolveBuffer( checked.getBuffer() ) );
    }

    void D3D12RHICommandContext::uavBarrierTextureNative( RHITextureHandle texture )
    {
        recordUAVBarrier( _pDevice->resolveTexture( texture ) );
    }

    void D3D12RHICommandContext::recordUAVBarrier( ID3D12Resource* pResource )
    {
        if ( pResource == nullptr )
            return;
        const D3D12_RESOURCE_BARRIER barrier = D3D12RHIResourcePreset::makeUAVBarrier( pResource );
        commandListForRecord()->ResourceBarrier( 1, &barrier );
    }

    void D3D12RHICommandContext::fullBarrierNative()
    {
        // 레거시 배리어에는 전역 장벽이 없다. 리소스 없는 UAV 배리어("any UAV access could require the barrier")와 리소스 없는 앨리어싱 배리어("any tiled resource could
        // cause aliasing")를 함께 내 드라이버가 앞선 일을 끝내고 캐시를 비우게 한다.
        // https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12
        D3D12_RESOURCE_BARRIER arrBarrier[2]{};
        arrBarrier[0].Type                     = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        arrBarrier[0].UAV.pResource            = nullptr;
        arrBarrier[1].Type                     = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        arrBarrier[1].Aliasing.pResourceBefore = nullptr;
        arrBarrier[1].Aliasing.pResourceAfter  = nullptr;
        commandListForRecord()->ResourceBarrier( 2, arrBarrier );
    }

    void D3D12RHICommandContext::transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count )
    {
        // 모은 전이를 ResourceBarrier 한 번에 낸다 — 배리어마다 부르면 드라이버가 그때마다 캐시 플러시 · 대기를 따로 푼다.
        // https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12 (배리어는 묶어 내라)
        for ( uint32 index = 0; index < count; ++index )
        {
            const RHIBufferHandle               buffer      = pTransition[index]._buffer;
            D3D12RHIDevice::BufferRecord* const pRecord     = buffer != nullptr ? _pDevice->findBufferRecord( buffer ) : nullptr;
            const bool                          bNoResource = pRecord == nullptr || pRecord->_resource == nullptr;
            if ( bNoResource || pRecord->_bTrackedState == SW_FALSE )
                continue;
            ID3D12Resource* const       pResource  = pRecord->_resource.Get();
            const D3D12_RESOURCE_STATES stateAfter = toQueueState( D3D12RHICommandContextInternal::kArrD3D12BufferState[pTransition[index]._state] );
            D3D12_RESOURCE_STATES       stateBefore{};
            if ( selectBufferState( buffer, *pRecord, stateAfter ).transitionTo( stateAfter, stateBefore ) == false )
                continue;
            // 컴퓨트 큐 리스트는 따로 낸 ExecuteCommandLists 라 버퍼가 COMMON 으로 감쇠해 들어온다. 기록한 상태에 그래픽스 전용 비트가 있으면 COMMON 을 앞 상태로 쓴다
            // (COMMON 또는 승격 가능한 상태를 앞 상태로 쓰는 것이 문서의 허용 범위다 — 그래픽스 전용 비트는 COMPUTE 리스트의 배리어에 적을 수 없다).
            if ( isComputeQueueList() && toQueueState( stateBefore ) != stateBefore )
                stateBefore = D3D12_RESOURCE_STATE_COMMON;
            if ( stateBefore == stateAfter )
                continue;
            _listBarrierScratch.push_back( D3D12RHIResourcePreset::makeTransitionBarrier( pResource, stateBefore, stateAfter ) );
        }
        flushBarrierScratch();
    }

    uint64 D3D12RHICommandContext::findBufferBytes( RHIBufferHandle buffer ) const
    {
        ID3D12Resource* const pBuffer = _pDevice->resolveBuffer( buffer );
        return pBuffer != nullptr ? pBuffer->GetDesc().Width : 0;
    }

    void D3D12RHICommandContext::copyBufferRegionNative( const RHICheckedBufferCopy& copy )
    {
        ID3D12Resource* pSource = _pDevice->resolveBuffer( copy.getSource() );
        ID3D12Resource* pTarget = _pDevice->resolveBuffer( copy.getDestination() );
        if ( pSource == nullptr || pTarget == nullptr )
            return;
        // 원본은 COPY_SOURCE, 도착은 COPY_DEST 로 부르는 쪽이 옮겨 두었다(`transitionBuffers`). 읽기 힙 버퍼(되읽기 도착)는 만들 때부터 COPY_DEST 다(`createBuffer(Readback)`).
        commandListForRecord()->CopyBufferRegion( pTarget, copy.getDestinationOffset(), pSource, copy.getSourceOffset(), copy.getSizeBytes() );
    }

} // namespace sw
#endif
