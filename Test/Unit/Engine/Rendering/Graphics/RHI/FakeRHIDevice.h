/**
 * @file FakeRHIDevice.h
 * @brief GPU 없이 도는 가짜 RHI 디바이스 · 커맨드 리스트 — 디바이스를 받는 엔진 코드(종료 순서 · 미룬 핸들 · 네이티브 핸들 조회 · 렌더 그래프 병렬 기록 · 해제 큐)를 단위 테스트에서 본다.
 * @details 실제 인터페이스(`IRHIDevice` · `IRHICommandList`)의 순수 가상을 모두 구현한다 — 인터페이스가 바뀌면 이 헤더가 컴파일되지 않는 것이 의도다
 *          (언리얼 `FNullDynamicRHI` 처럼 기록 없이 받기만 하는 백엔드). 그리기는 하지 않고 기록 범위 · 제출 순서 · 종료 단계만 적는다.
 *          배포 구성은 `Test/` 를 짓지 않으므로 이 하네스도 여기 둔다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureUpload.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Unit/Engine/Rendering/Graphics/RHI/IRHIDeviceTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <algorithm>
#include <iterator>

namespace sw
{
    /** @brief 장치 안을 보는 테스트 창구입니다(반사 개발 칸 · 개발 메서드, friend 없음). */
    struct RHIDeviceTestAccess
    {
        /** @brief 장치의 버퍼 쓰임 기록입니다(테스트가 판정을 직접 본다). */
        static RHIUploadLog<RHIBufferHandle>& getBufferUploadLog( IRHIDevice& device ) { return test::ReflectedFieldRead::edit<RHIUploadLog<RHIBufferHandle>>( device.getContractValidator(), "_bufferUploads" ); }
        /** @brief 장치의 텍스처 쓰임 기록입니다. */
        static RHIUploadLog<RHITextureHandle>& getTextureUploadLog( IRHIDevice& device ) { return test::ReflectedFieldRead::edit<RHIUploadLog<RHITextureHandle>>( device.getContractValidator(), "_textureUploads" ); }
        /** @brief 백엔드 훅 `createBufferNative` 를 직접 부릅니다(보호 구역이다 — 공용 입구의 검사 없이 백엔드 몸통만 본다). */
        static RHIBufferHandle createBufferNative( IRHIDevice& device, const RHIBufferDesc& desc ) { return test::ReflectedMethod<RHIBufferHandle( const RHIBufferDesc& )>::call( device, "createBufferNative", desc ); }
        /** @brief 백엔드 훅 `createTextureNative` 를 직접 부릅니다. */
        static RHITextureHandle createTextureNative( IRHIDevice& device, const RHITextureDesc& desc ) { return test::ReflectedMethod<RHITextureHandle( const RHITextureDesc& )>::call( device, "createTextureNative", desc ); }
        /** @brief 아직 부르지 않은 프레임 완료 통지를 받은 순서로 꺼냅니다 — 테스트가 GPU 의 답을 하나씩 흉내 냅니다. */
        static vector<RHIFrameCompletionDelegate> takeFrameCompletions( IRHIDevice& device )
        {
            RHIReleaseQueue&                   releaseQueue = test::ReflectedFieldRead::edit<RHIReleaseQueue>( device, "_releaseQueue" );
            vector<RHIFrameCompletionDelegate> listCompletion;
            scoped_lock<spin_lock>             lock{ test::ReflectedFieldRead::edit<spin_lock>( releaseQueue, "_spinLock" ) };
            test::ReflectedFieldRead::edit<RetireList<RHIFrameCompletionDelegate>>( releaseQueue, "_listCompletionEntry" ).takeAll( listCompletion );
            return listCompletion;
        }
    };

    /** @brief 컴퓨트 레지스터 번호 걸기를 직접 부르는 테스트 창구입니다(개발 메서드 — 운영 코드는 `ComputeShaderBindings` 만 부른다). */
    struct RHICommandListTestAccess
    {
        static void bindComputeUAV( IRHIPassCommandList& commands, RHIUnorderedAccessIndex index, uint32 slot ) { test::ReflectedMethod<void( RHIUnorderedAccessIndex, uint32 )>::call( commands, "bindComputeUAV", index, slot ); }
        static void bindComputeConstantBuffer( IRHIPassCommandList& commands, RHIBufferSRVIndex constantBufferIndex, uint32 slot )
        {
            test::ReflectedMethod<void( RHIBufferSRVIndex, uint32 )>::call( commands, "bindComputeConstantBuffer", constantBufferIndex, slot );
        }
        static void bindComputeStructuredBuffer( IRHIPassCommandList& commands, RHIBufferSRVIndex index, uint32 slot ) { test::ReflectedMethod<void( RHIBufferSRVIndex, uint32 )>::call( commands, "bindComputeStructuredBuffer", index, slot ); }
    };

    /** @brief 테스트가 렌더러의 준비 단계 대신 업로드 구간을 여는 창구입니다(`RHIUploadPhaseKey` 를 낸다). */
    struct RHIUploadPhaseTestAccess : private PassKeyAccess<RHIUploadPhaseKey>
    {
        /** @brief @p device 의 업로드 구간을 엽니다. 돌려받은 값이 사는 동안 열려 있다(옮기지 못하므로 받는 자리에서 바로 만든다). */
        static RHIUploadPhase open( IRHIDevice& device ) { return RHIUploadPhase{ device, makeKey() }; }
    };
} // namespace sw

namespace sw::test
{
    /** @brief 렌더 그래프 콜백이 리스트에 적는 것 하나입니다 — 패스가 자원 하나를 쓴다(`_pass` 가 있다)이거나 자원 하나의 배리어(`_pass` 가 없다)다. */
    struct FakeCommandNote
    {
        hashed_string _pass{};
        hashed_string _resource{};
        uint32        _access{ 0 }; /**< `RenderGraphAccess` 값 — 이 헤더는 렌더 그래프를 모른다 */
    };

    /**
     * @brief 아무것도 그리지 않고 기록 범위(열기 · 닫기)만 세는 커맨드 리스트입니다. 어느 패스가 기록했는지는 패스 콜백이 `_passName` 에 적습니다.
     */
    class FakeRHICommandList final : public IRHICommandList
    {
    public:
        uint32                       _creationIndex;             /**< 디바이스가 몇 번째로 만든 리스트인지(0 부터) */
        uint32                       _beginCount{ 0 };           /**< `beginCommandList` 횟수 */
        uint32                       _endCount{ 0 };             /**< `endCommandList` 횟수 */
        uint8                        _bOpen : 1;                 /**< 열려 있는가(닫지 않고 제출하면 실제 백엔드는 실패한다) */
        hashed_string                _passName;                  /**< 이 리스트에 기록한 패스 — 테스트의 패스 콜백이 적는다 */
        vector<FakeCommandNote>      _listNote;                  /**< 이 기록 범위의 패스 · 배리어(기록 차례) — 콜백이 적고 다시 열면 비운다. 기록하는 스레드 하나만 쓴다 */
        uint32                       _transitionBatchCount{ 0 }; /**< `transitionBuffers` 호출 수 */
        uint32                       _transitionCount{ 0 };      /**< `transitionBuffers` 로 받은 전이 수의 합 */
        uint32                       _uavBarrierCount{ 0 };      /**< `uavBarrier` 호출 수 */
        uint32                       _fullBarrierCount{ 0 };     /**< `fullBarrier` 호출 수 */
        vector<RHITextureTransition> _listTextureTransition;     /**< `transitionTextures` 로 받은 텍스처 전이(받은 순서) */
        vector<RHITextureHandle>     _listTextureUAVBarrier;     /**< `uavBarrierTexture` 로 받은 텍스처(받은 순서) */
        vector<RHIBufferTransition>  _listBufferTransition;      /**< `transitionBuffer` 로 받은 단일 버퍼 전이(받은 순서) */
        /** @brief `copyBufferRegion` 한 번입니다. */
        struct BufferCopy
        {
            RHIBufferHandle _destination{ 0 };
            uint64          _destinationOffset{ 0 };
            RHIBufferHandle _source{ 0 };
            uint64          _sourceOffset{ 0 };
            uint64          _sizeBytes{ 0 };
        };
        vector<BufferCopy> _listBufferCopy; /**< 기록한 버퍼 구간 복사(받은 순서) */
        /** @brief `dispatchThreads` 한 번과 그때 걸려 있던 컴퓨트 루트 상수입니다. */
        struct ComputeDispatch
        {
            uint32         _threadCountX{ 0 };
            uint32         _threadCountY{ 0 };
            uint32         _threadCountZ{ 0 };
            vector<uint32> _listRootConstant{};
        };
        vector<ComputeDispatch> _listComputeDispatch;     /**< 기록한 스레드 수 디스패치(받은 순서) */
        vector<uint32>          _listComputeRootConstant; /**< 지금 걸린 컴퓨트 루트 상수 */
        /** @brief 디바이스가 몇 번째로 만든 리스트인지와 함께 만듭니다. */
        explicit FakeRHICommandList( uint32 creationIndex )
            : _creationIndex{ creationIndex }
            , _bOpen{ SW_FALSE }
        {
        }

        void beginCommandList() override
        {
            ++_beginCount;
            _bOpen = SW_TRUE;
            _listNote.clear();
        }
        void setViewport( const RHIViewport& ) override {}
        void setScissorRect( const RHIScissorRect& ) override {}
        void setPipelineState( RHIPipelineStateHandle ) override {}
        void beginRenderPass( const RHIRenderPassBeginInfo& ) override {}
        void endRenderPass() override {}
        void suspendRenderPass() override {}
        void setVertexBuffer( uint32, RHIBufferHandle, uint32, uint32 ) override {}
        void draw( uint32, uint32 ) override {}
        void drawInstanced( uint32, uint32, uint32, uint32 ) override {}
        void setIndexBuffer( RHIBufferHandle, uint32, uint32 ) override {}
        void drawIndexedInstanced( uint32, uint32, uint32, int32, uint32 ) override {}
        void setComputePipelineState( RHIPipelineStateHandle ) override {}
        void dispatchCompute( uint32, uint32, uint32 ) override {}
        void dispatchThreads( uint32 threadCountX, uint32 threadCountY, uint32 threadCountZ ) override
        {
            _dispatchedThreadCount += static_cast<uint64>( threadCountX ) * threadCountY * threadCountZ;
            _listComputeDispatch.push_back( ComputeDispatch{ threadCountX, threadCountY, threadCountZ, _listComputeRootConstant } );
        }
        void setComputeRootConstants( uint32 count, const void* pData, uint32 destinationOffset ) override
        {
            const uint32* const pConstants = static_cast<const uint32*>( pData );
            _listComputeRootConstant.resize( MathUtil::max( _listComputeRootConstant.size(), static_cast<size_t>( destinationOffset ) + count ) );
            std::copy( pConstants, pConstants + count, _listComputeRootConstant.begin() + destinationOffset );
        }
        void                setGraphicsRootConstants( uint32, const void*, uint32 ) override {}
        RHIShaderTextureRef bindTextureParameter( RHITextureParameter, RHITextureSRVIndex srv ) override { return RHIShaderTextureRef{ srv.getValue() }; }
        RHIShaderTextureRef bindComputeTextureParameter( RHITextureParameter, RHITextureSRVIndex srv ) override { return RHIShaderTextureRef{ srv.getValue() }; }
        RHIShaderTextureRef bindComputeRWTexture( ComputeRWTextureSlot, RHIUnorderedAccessIndex uav ) override { return RHIShaderTextureRef{ static_cast<uint32>( uav ) }; }
        void                bindConstantBuffer( RHIBufferSRVIndex, uint32 ) override {}
        void                updateConstantBuffer( RHIBufferHandle, const void*, uint32 ) override {}
        void                updateConstantBufferSlice( const RHIBufferSlice&, const void*, uint32 ) override {}
        void                bindStructuredBuffer( RHIBufferSRVIndex, uint32 ) override {}
        void                transitionTextureToShaderRead( RHITextureHandle ) override {}
        void                transitionTextureToRenderTarget( RHITextureHandle ) override {}
        void                transitionTextureToUnorderedAccess( RHITextureHandle ) override {}
        void                beginTextureAlias( RHITextureHandle ) override {}
        void                transitionTextures( const RHITextureTransition* pTransition, uint32 count ) override { _listTextureTransition.insert( _listTextureTransition.end(), pTransition, pTransition + count ); }
        void                blitTexture( RHITextureHandle, RHITextureHandle ) override {}
        void                drawIndirect( RHIBufferHandle, uint32, uint32, RHIBufferHandle, uint32 ) override {}
        void                dispatchIndirect( RHIBufferHandle, uint32 ) override {}
        void                transitionBuffer( RHIBufferHandle buffer, RHIBufferState state ) override { _listBufferTransition.push_back( RHIBufferTransition{ buffer, state } ); }
        void                transitionBuffers( const RHIBufferTransition*, uint32 count ) override
        {
            ++_transitionBatchCount;
            _transitionCount += count;
        }
        void copyBufferToReadback( RHIBufferHandle, RHIBufferHandle, uint32 ) override {}
        void copyBufferRegion( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes ) override { _listBufferCopy.push_back( BufferCopy{ destination, destinationOffset, source, sourceOffset, sizeBytes } ); }
        void uavBarrier( RHIBufferHandle ) override { ++_uavBarrierCount; }
        void uavBarrierTexture( RHITextureHandle texture ) override { _listTextureUAVBarrier.push_back( texture ); }
#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
        void fullBarrier() override { ++_fullBarrierCount; }
#endif
        void drawIndexedIndirect( RHIBufferHandle, uint32, uint32, RHIBufferHandle, uint32 ) override {}
        void beginEventMarker( const utf8* ) override {}
        void endEventMarker() override {}
        void writeBreadcrumb( uint32 ) override {}

    protected:
        void endCommandList() override
        {
            ++_endCount;
            _bOpen = SW_FALSE;
        }

    private: // 기반에서도 private 이다(`ComputeShaderBindings` 만 부른다)
        void bindComputeUAV( RHIUnorderedAccessIndex, uint32 ) override {}
        void bindComputeConstantBuffer( RHIBufferSRVIndex, uint32 ) override {}
        void bindComputeStructuredBuffer( RHIBufferSRVIndex, uint32 ) override {}
    };

    /** @brief 크기만 기억하는 창 스왑체인입니다. */
    class FakeSwapChain final : public IRHISwapChain
    {
    public:
        explicit FakeSwapChain( RHILogicalExtent extent ) { _rotation._logicalExtent = extent; }
    };

    /**
     * @brief 병렬 기록을 지원한다고 답하고, 만든 커맨드 리스트 · 제출 순서 · 종료 단계만 적는 디바이스입니다.
     * @details `_maxCreatable` 개를 만든 뒤로는 `createCommandList` 가 nullptr 를 준다 — 디바이스가 죽거나 메모리가 바닥난 것처럼.
     *          프레임 스트림과 컨텍스트 스레드 바인딩이 없다. 타임스탬프 슬롯은 테스트가 `_timestampSlotCount` 를 정할 때만 열린다(기본 0 — 계측 없음).
     */
    class FakeRHIDevice : public IRHIDevice
    {
    public:
        using IRHIDevice::_transferSerials;                                                                                            /**< 전송 완료를 흉내 내는 테스트가 워터마크를 올린다 */
        using IRHIDevice::_frameFenceRing;                                                                                             /**< 가짜 펜스 — 재사용 테스트가 시리얼을 내고 끝낸다 */
        uint32                            _maxCreatable{ 0xFFFFFFFFu };                                                                /**< 이만큼 만든 뒤로는 만들지 못한다 */
        uint32                            _createdCount{ 0 };                                                                          /**< 지금까지 만든 리스트 수 */
        vector<FakeRHICommandList*>       _listExecuted;                                                                               /**< 제출된 순서 그대로의 리스트(다시 열어 또 낸 리스트는 두 번 든다) */
        vector<FakeCommandNote>           _listSubmittedNote;                                                                          /**< 제출한 리스트의 `_listNote` 를 제출 순서로 이은 것 — GPU 가 보는 차례다 */
        vector<const utf8*>               _listShutdownStep;                                                                           /**< 불린 종료 단계 훅 이름(부른 순서) — 테스트 자원의 `releaseRHI` 도 여기 적는다 */
        void*                             _pNativeDevice{ nullptr };                                                                   /**< `getNativeDevice` 가 돌려줄 값 */
        mutable uint32                    _nativeHandleQueryCount{ 0 };                                                                /**< 백엔드 훅 `queryNativeHandlesInternal` 이 불린 횟수 */
        uint32                            _releaseCountInShutdown{ 0 };                                                                /**< 종료 4단계(`shutdownInternal`)가 넣을 해제 수 — 종료 단언 테스트가 정한다 */
        uint32                            _deviceFaultReportCount{ 0 };                                                                /**< `reportDeviceFaultInternal` 이 불린 횟수 — 손실 보고가 처음 한 번만 부르는지 본다 */
        vector<RHIDescriptorIndex>        _listLiveTextureIndex;                                                                       /**< `isBindlessIndexLive` 가 살아 있다고 답할 텍스처 번호 */
        vector<RHIDescriptorIndex>        _listLiveBufferIndex;                                                                        /**< `isBindlessIndexLive` 가 살아 있다고 답할 버퍼 번호 */
        vector<RHIFormat>                 _listUnsupportedFormat;                                                                      /**< `supportsTextureFormat` 이 거짓으로 답할 형식(나머지는 참) */
        uint8                             _bIdleConfirmed{ SW_TRUE };                                                                  /**< `waitIdleInternal` 이 유휴를 확인했다고 답할지 */
        uint8                             _bAsyncCompute{ SW_FALSE };                                                                  /**< 능력 `_bAsyncCompute` 로 답할 값 */
        uint8                             _bParallelRecording{ SW_TRUE };                                                              /**< 능력 `_bParallelCommandRecording` */
        uint8                             _bThreadSafeResourceCreation{ SW_FALSE };                                                    /**< 능력 `_bThreadSafeResourceCreation` 으로 답할 값 */
        uint8                             _bThreadSafeBufferCreation{ SW_FALSE };                                                      /**< 능력 `_bThreadSafeBufferCreation` 으로 답할 값 */
        uint8                             _bThreadSafeSwapChainCreation{ SW_FALSE };                                                   /**< 능력 `_bThreadSafeSwapChainCreation` 으로 답할 값 */
        uint8                             _bSwapChainCreatable{ SW_FALSE };                                                            /**< 창 스왑체인을 지어 주는지(기본은 창이 없어 실패한다) */
        thread::id                        _swapChainBuildThreadID{};                                                                   /**< 마지막으로 창 스왑체인을 지은 스레드 */
        vector<unique_ptr<IRHISwapChain>> _listOwnedSwapChain;                                                                         /**< 넘겨받아 아직 부수지 않은 창 스왑체인 */
        uint8                             _bDedicatedRenderThread{ SW_TRUE };                                                          /**< 능력 `_bDedicatedRenderThread` 로 답할 값 */
        uint8                             _bResizeSucceeds{ SW_TRUE };                                                                 /**< `resizeInternal` 이 버퍼를 새 크기로 바꿨다고 답할지 */
        RHIFormat                         _sdrBackBufferFormatForTest{ constant::render::kBackBufferFormat };                          /**< SDR 백버퍼 포맷(BGRA8 설정을 흉내 낸다) */
        RHIColorSpace                     _colorSpace{ RHIColorSpace::SRGBNonLinear };                                                 /**< 지금 색 공간 — `setBackBufferColorSpaceInternal` 이 바꾼다 */
        uint8                             _displayOutputSupport{ RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) }; /**< 능력 `_displayOutputSupport` 로 답할 값 */
        IRHICommandContext*               _pFrameStreamContext{ nullptr };                                                             /**< `getFrameStreamContext` 가 돌려줄 컨텍스트(없으면 nullptr) */
        using IRHIDevice::_timestampFrame;                                                                                             // 테스트가 `readTimestamps` 가 돌려줄 프레임을 넣는다(비우면 GPU 가 아직 끝내지 않은 것)
        uint32 _timestampSlotCount{ 0 };                                                                                               /**< 계측을 켰을 때 열리는 슬롯 수(0 이면 계측이 없는 디바이스) */
        /** @brief 큐 사건 하나입니다 — 'G'(그래픽스 리스트 제출) · 'F'(값 번째 비동기 제출 = 포크) · 'J'(그 값의 조인). */
        struct QueueEvent
        {
            utf8   _type;
            uint64 _value;
        };
        /** @brief 큐 사건의 순서입니다. 큐 계획의 실행 테스트가 본다. */
        vector<QueueEvent> _listQueueEvent;
        uint64             _asyncSubmitCount{ 0 }; /**< 지금까지 낸 비동기 제출 수(포크 번호) */
        // 자원 몸이 낼 값과 센 수(상수 버퍼만 CPU 메모리에 내용을 받고, 나머지 버퍼는 핸들만 낸다)
        mutex                          _bufferLock{};        /**< 비동기 읽기의 워커가 버퍼를 만들고 놓는다(실제 장치의 만들기처럼) */
        uint64                         _nextBuffer{ 1 };     /**< 다음에 낼 버퍼 핸들의 packed 값 */
        unordered_set<RHIBufferHandle> _uniqueLiveBuffer;    /**< 만들고 아직 놓지 않은 버퍼 — 놓기가 산 핸들이었는지 답한다(장치의 두 번 해제 단언) */
        vector<RHIBufferHandle>        _listDestroyedBuffer; /**< 백엔드 파괴(`destroyBufferNative`)에 닿은 버퍼(닿은 순서) */
        uint32                         _gpuVertexBufferCount{ 0 };
        uint32                         _bufferUpdateCount{ 0 };                          /**< 백엔드에 닿은 `updateBufferRegions` 수(한 조각 갱신 · 만들 때의 초기 내용도 이 길이다) */
        uint64                         _bufferUpdateBytes{ 0 };                          /**< 받아들인 `updateBufferRegions` 의 바이트 합(풀 업로드 양 테스트가 본다) */
        RHISubmitResult                _bufferUpdateResult{ RHISubmitResult::Accepted }; /**< 백엔드 갱신이 돌려줄 결과(`Busy` 다시 내기 테스트가 바꾼다) */
        uint32                         _constantSliceWriteCount{ 0 };                    /**< 백엔드에 닿은 `writeConstantBufferSlice` 수 */
        uint64                         _bufferAccessBytes{ ~uint32{ 0 } };               /**< `findBufferAccessBytesNative` 가 답할 모든 버퍼의 쓰기 칸(범위 검사 테스트가 줄인다) */
        uint32                         _structuredCreateCount{ 0 };                      /**< `createBuffer(Structured)` 호출 수 */
        uint32                         _lastStructuredElementCount{ 0 };                 /**< 마지막으로 만든 구조 버퍼의 원소 수 */
        uint32                         _lastReadbackBytes{ 0 };                          /**< 마지막으로 백엔드에 닿은 되읽기 버퍼 서술의 `_sizeBytes` */
        uint32                         _failStructuredElementCount{ 0 };                 /**< 이 원소 수의 구조 버퍼는 만들지 못한다(0 이면 모두 만든다) */
        uint32                         _failedStructuredCreateCount{ 0 };                /**< `_failStructuredElementCount` 로 거절한 만들기 수 */
        vector<uint8>                  _lastIndexContent;                                /**< 마지막으로 백엔드에 닿은 인덱스 버퍼의 첫 내용(크기 그대로) */
        uint32                         _readbackReadCount{ 0 };                          /**< `readReadbackBuffer` 호출 수 */
        uint8                          _bReadbackReadable  : 1;                          /**< `readReadbackBuffer` 가 돌려줄 값(내용은 건드리지 않는다) */
        uint8                          _bFailTextureUAV    : 1;                          /**< 텍스처 UAV 등록이 실패한다 */
        uint8                          _bFailBufferUAV     : 1;                          /**< 버퍼 UAV 등록이 실패한다 */
        uint8                          _bFailPipelineState : 1;                          /**< PSO 생성이 실패한다(셰이더는 컴파일됐는데 드라이버가 거절한 것처럼 — 0 핸들을 낸다) */
        RHIBufferSRVIndex              _bufferSRV{ kInvalidDescriptorIndex };            /**< `registerBindlessBufferSRV` 가 낼 번호(무효면 새 번호) */
        vector<RHIPipelineStateHandle> _listDestroyedPipelineState;                      /**< `destroyPipelineStateNative` 로 받은 PSO(받은 순서) */
        /** @brief 가짜 PSO 하나가 기억하는 서술입니다. 렌더러가 고른 PSO 의 대상 포맷을 테스트가 본다. */
        struct FakePipelineState
        {
            RHIPipelineStateHandle _handle{ 0 };
            uint8                  _bCompute{ SW_FALSE };
            uint32                 _renderTargetCount{ 0 };
            RHIFormat              _arrRTVFormat[kMaxColorAttachments]{};
            RHIFormat              _depthStencilFormat{ RHIFormat::Unknown };
        };
        vector<FakePipelineState> _listLivePipelineState;  /**< 만들고 아직 파괴하지 않은 PSO(만든 순서) */
        uint64                    _nextPipelineState{ 1 }; /**< 다음에 낼 PSO 핸들의 packed 값 */
        /** @brief 가짜 상수 버퍼(페이지 포함) 하나의 CPU 메모리입니다. 구간 쓰기가 여기에 닿아 테스트가 내용을 읽는다. */
        struct FakeConstantBuffer
        {
            RHIBufferHandle _handle{ 0 };
            vector<uint8>   _listByte;
        };
        vector<FakeConstantBuffer> _listLiveConstantBuffer; /**< 만들고 아직 놓지 않은 상수 버퍼(만든 순서) */

        uint64                   _nextTexture{ 1 };                                   /**< 다음에 낼 텍스처 핸들의 packed 값(placed 텍스처도 이 번호). 0 이면 텍스처를 만들지 못한다 */
        uint64                   _nextTransientHeap{ 1 };                             /**< 다음에 낼 트랜지언트 힙 핸들의 packed 값 */
        uint32                   _nextTextureView{ 1 };                               /**< 다음에 낼 텍스처 뷰 번호 */
        uint32                   _nextBufferView{ 1 };                                /**< 다음에 낼 버퍼 뷰 번호 */
        RHIBufferSRVIndex        _releasedIndex{ kInvalidDescriptorIndex };           /**< 해제할 때 산 번호가 아니었다고 답할 버퍼 번호 */
        RHITextureInfo           _textureInfo{ makeTextureInfo() };                   /**< 산 텍스처가 답할 등록 조건 */
        vector<RHITextureHandle> _listDepthTexture;                                   /**< 깊이 · 스텐실로 답할 텍스처(컬러 렌더 타깃 용도는 끈다) — 깊이 타깃 패스 테스트가 넣는다 */
        uint64                   _allocationBytes{ kRHIMemoryUnknownBytes };          /**< 만든 자원마다 답할 할당 바이트 */
        uint64                   _textureTransferSerial{ 0 };                         /**< 놓은 텍스처를 쓰는 마지막 전송의 시리얼 */
        uint32*                  _pReleasedCount{ nullptr };                          /**< 놓은 텍스처의 네이티브 해제가 불릴 때마다 오르는 수(없으면 세지 않는다) */
        vector<const utf8*>      _listReleaseStep;                                    /**< 텍스처 뷰 해제("srv" · "uav")와 텍스처 파괴("texture")의 차례 */
        uint32                   _textureUploadCount{ 0 };                            /**< 백엔드에 닿은 텍스처 쓰기 전송(전체 · 구간) 수 */
        uint32                   _textureReadbackCount{ 0 };                          /**< 백엔드에 닿은 텍스처 되읽기 수 */
        RHISubmitResult          _textureUploadResult{ RHISubmitResult::Rejected };   /**< 백엔드 텍스처 전송이 돌려줄 결과(받기 · `Busy` 테스트가 바꾼다) */
        RHISubmitResult          _textureReadbackResult{ RHISubmitResult::Rejected }; /**< 백엔드 텍스처 되읽기가 돌려줄 결과 */
        AsyncLoadState           _transferState{ AsyncLoadState::Failed };            /**< `pollTransfer` 가 답할 상태. `Ready` 면 되읽은 바이트도 가져갈 수 있다 */

        FakeRHIDevice()
            : IRHIDevice{ 1 } // 레지스트리를 거치지 않는 가짜의 세대
            , _bReadbackReadable{ SW_TRUE }
            , _bFailTextureUAV{ SW_FALSE }
            , _bFailBufferUAV{ SW_FALSE }
            , _bFailPipelineState{ SW_FALSE }
        {
            _gpuWaitTimeout = Duration::fromSeconds( 10 ); // 초기화하지 않고 쓰는 가짜도 전송을 기다린다
        }

        [[nodiscard]] bool initializeInternal( const RHIDeviceDesc& ) override { return true; }
        void               shutdownInternal() override
        {
            _listShutdownStep.push_back( "shutdownInternal" );
            for ( uint32 index = 0; index < _releaseCountInShutdown; ++index )
            {
                enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, []() {} ) );
            }
        }
        [[nodiscard]] bool  resizeInternal( RHILogicalExtent ) override { return _bResizeSucceeds != SW_FALSE; }
        IRHICommandContext* getFrameStreamContext() override { return _pFrameStreamContext; }
        RHIBackend          getBackendType() const override { return RHIBackend::DirectX12; }
        const utf8*         getBackendName() const override { return "Fake"; }
        uint32              getTimestampSlotCount() const override { return sw::IRHIDeviceTestAccess::isTimestampEnabled( *this ) ? _timestampSlotCount : 0u; }
        RHIFormat           getBackBufferFormat() const override { return RHISwapChainDesc::getFormatFor( _colorSpace, _sdrBackBufferFormatForTest ); }
        RHIColorSpace       getBackBufferColorSpace() const override { return _colorSpace; }
        [[nodiscard]] bool  setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& ) override
        {
            _colorSpace = colorSpace;
            return true;
        }

        RHICapabilities getCapabilities() const override
        {
            RHICapabilities caps{};
            caps._bCompute                     = SW_TRUE; // 그리지 않으므로 컴퓨트 PSO 도 받는다
            caps._deviceFeatures               = ~RHIDeviceFeatureMask{ 0 };
            caps._bThreadSafeResourceCreation  = _bThreadSafeResourceCreation;
            caps._bThreadSafeBufferCreation    = _bThreadSafeBufferCreation;
            caps._bThreadSafeSwapChainCreation = _bThreadSafeSwapChainCreation;
            caps._bParallelCommandRecording    = _bParallelRecording;
            caps._bDedicatedRenderThread       = _bDedicatedRenderThread;
            caps._bWireframeFill               = SW_TRUE; // 그리지 않으므로 모든 보기 모드를 받는다
            caps._bAsyncCompute                = _bAsyncCompute;
            caps._displayOutputSupport         = _displayOutputSupport;
            return caps;
        }

        bool supportsTextureFormat( RHIFormat format ) const override
        {
            return VectorUtil::contains( _listUnsupportedFormat, format ) == false;
        }

        unique_ptr<IRHICommandList> createCommandList() override
        {
            if ( _createdCount >= _maxCreatable )
                return nullptr;
            return make_unique<FakeRHICommandList>( _createdCount++ );
        }

        unique_ptr<IRHICommandList> createAsyncComputeCommandList() override { return createCommandList(); }

        void waitForAsyncCompute( RHIQueueSyncPoint point ) override { _listQueueEvent.push_back( QueueEvent{ 'J', point._value } ); }

        /** @brief GPU 가 지금까지 낸 프레임을 모두 끝낸 것으로 보고 해제 · 통지를 부릅니다. */
        void completeGPUFrames()
        {
            (void)_frameFenceRing.markSubmitted();
            _frameFenceRing.markAllCompleted();
            releaseCompletedFrames();
        }
        /** @brief 끝난 전송(`_transferSerials` 의 워터마크)을 기다리던 해제를 프레임 펜스로 넘깁니다. */
        void completeTransfers() { releaseCompletedTransfers(); }
        void reportDeviceFaultInternal() override { ++_deviceFaultReportCount; }
        /** @brief 손실 표시만 세운다(실제 백엔드의 `debugRemoveDevice` 와 같은 상태 — 전송 거절 · `isDeviceLost`). */
        bool debugRemoveDevice() override
        {
            (void)_transferSerials.markLost();
            return true;
        }

#if !defined( SW_SHIPPING )
        /** @brief `_listLiveTextureIndex` · `_listLiveBufferIndex` 에 든 번호만 살아 있다고 답합니다. */
        bool isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const override
        {
            const vector<RHIDescriptorIndex>& listLive = ( space == RHIViewableType::Texture ) ? _listLiveTextureIndex : _listLiveBufferIndex;
            return VectorUtil::contains( listLive, index );
        }
#endif

    protected:
        void executeCommandListInternal( IRHICommandList* pCmdList ) override
        {
            FakeRHICommandList* const pList = static_cast<FakeRHICommandList*>( pCmdList );
            _listExecuted.push_back( pList );
            _listSubmittedNote.insert( _listSubmittedNote.end(), pList->_listNote.begin(), pList->_listNote.end() );
            _listQueueEvent.push_back( QueueEvent{ 'G', 0 } );
        }

        RHIQueueSyncPoint submitAsyncComputeInternal( IRHICommandList* ) override
        {
            const uint64 value = ++_asyncSubmitCount;
            _listQueueEvent.push_back( QueueEvent{ 'F', value } );
            return RHIQueueSyncPoint{ value };
        }

        unique_ptr<IRHISwapChain> buildSwapChainInternal( const RHISwapChainDesc& desc ) override
        {
            _swapChainBuildThreadID = ThreadUtil::getCurrentThreadID();
            return _bSwapChainCreatable != SW_FALSE ? make_unique<FakeSwapChain>( desc._extent ) : nullptr;
        }
        IRHISwapChain* attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain ) override
        {
            _listOwnedSwapChain.push_back( std::move( pSwapChain ) );
            return _listOwnedSwapChain.back().get();
        }
        void resizeSwapChainInternal( IRHISwapChain&, RHILogicalExtent ) override {}
        void destroySwapChainInternal( IRHISwapChain& swapChain ) override
        {
            (void)VectorUtil::removeIf( _listOwnedSwapChain, [&swapChain]( const unique_ptr<IRHISwapChain>& pEntry )
            { return pEntry.get() == &swapChain; } );
        }
        bool prepareSwapChainImageInternal( IRHISwapChain& ) override { return false; }
        void beginFrameInternal() override {}
        void endFrameInternal( bool, bool ) override {}

        bool waitIdleInternal() override
        {
            _listShutdownStep.push_back( "waitIdleInternal" );
            return _bIdleConfirmed != SW_FALSE;
        }
        void detachCommandRecordingInternal() override { _listShutdownStep.push_back( "detachCommandRecordingInternal" ); }

        [[nodiscard]] bool queryNativeHandlesInternal( RHINativeHandles& outHandles ) const override
        {
            ++_nativeHandleQueryCount;
            return IRHIDevice::queryNativeHandlesInternal( outHandles );
        }

        /** @brief 드라이버가 없으니 모든 항목이 "모름" 입니다. */
        [[nodiscard]] bool queryGPUMemoryBudgetInternal( RHIMemoryBudget& ) override { return false; }

        // 기반처럼 보호 구역이다 — 테스트도 종류 확인이 든 `queryNativeHandles` · `tryGetNativeTexturePointer` 로 읽는다.
        void* getNativeDevice() const override { return _pNativeDevice; }
        void* getNativeContext() const override { return nullptr; }
        void* getNativeCommandQueue() const override { return nullptr; }
        void* getNativeTexturePointer( RHITextureHandle ) const override { return nullptr; }

        // 자원: 상수 버퍼 말고는 버퍼 핸들만 내고 내용은 버린다(만들기 · 구조 버퍼 갱신 수만 센다). 나머지 백엔드 몸은 쓰이지 않는다(호출되면 0 · false).
    public:
        using IRHIDevice::bindResourceFront; // `initialize` 를 부르지 않는 테스트가 셰이더 형식 · 능력을 묶는다

        /** @brief 등록 · 블릿 · 업로드할 수 있는 텍스처입니다(64x64 RGBA8 렌더 타깃, 밉 하나). */
        static RHITextureInfo makeTextureInfo()
        {
            RHITextureInfo info{};
            info._format               = RHIFormat::R8G8B8A8_UNORM;
            info._width                = 64;
            info._height               = 64;
            info._mipLevels            = 1;
            info._arraySize            = 1;
            info._bRenderTarget        = SW_TRUE;
            info._bShaderResource      = SW_TRUE;
            info._bUnorderedAccess     = SW_TRUE;
            info._bFirstUploadComplete = SW_TRUE;
            return info;
        }
        /** @brief 새 텍스처 뷰 번호를 냅니다(@p bUAV 이고 실패로 두었으면 무효). */
        RHIDescriptorIndex makeTextureView( bool bUAV ) { return bUAV && _bFailTextureUAV != SW_FALSE ? kInvalidDescriptorIndex : RHIDescriptorIndex{ _nextTextureView++ }; }

        /** @brief 새 버퍼 핸들을 내고 산 목록에 올립니다. 종류 @p type 도 적는다(생성 입구를 거치면 입구가 제 종류로 다시 적는다). */
        RHIBufferHandle makeBuffer( RHIBufferType type = RHIBufferType::Structured )
        {
            const RHIBufferHandle buffer{ _nextBuffer++ };
            _uniqueLiveBuffer.insert( buffer );
            recordBufferType( buffer, type );
            return buffer;
        }
        using IRHIDevice::recordBufferType; // 입구를 거치지 않고 지은 핸들(테스트의 고정 번호)에 종류를 적는다

        /** @brief 산 상수 버퍼 @p buffer 의 CPU 메모리입니다. 이 장치가 만든 상수 버퍼가 아니거나 놓았으면 nullptr 입니다. */
        const FakeConstantBuffer* findConstantBuffer( RHIBufferHandle buffer ) const
        {
            return VectorUtil::findIf( _listLiveConstantBuffer, [buffer]( const FakeConstantBuffer& constant )
            { return constant._handle == buffer; } );
        }
        /** @brief 산 PSO @p pso 의 서술입니다. 이 장치가 만들지 않았거나 파괴했으면 nullptr 입니다. */
        const FakePipelineState* findPipelineState( RHIPipelineStateHandle pso ) const
        {
            return VectorUtil::findIf( _listLivePipelineState, [pso]( const FakePipelineState& state )
            { return state._handle == pso; } );
        }

        // 기반에서 공개인 전송 훅
        AsyncLoadState pollTransfer( RHITransferTicket ) override { return _transferState; }
        bool           takeTextureReadback( RHITransferTicket, vector<uint8>& ) override { return _transferState == AsyncLoadState::Ready; }
        void           discardTextureReadback( RHITransferTicket ) override {}

    protected: // 나머지 백엔드 훅은 기반처럼 보호 구역이다 — 테스트가 직접 부를 때는 `RHIDeviceTestAccess` 를 쓴다.
        /** @brief 종류마다 핸들을 내고 센다. 상수 버퍼는 0 으로 채운 CPU 메모리를 든다(렌더러의 엔진 상수 링 · 컴퓨트 상수 버퍼가 선다). */
        RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) override
        {
            // 구조 버퍼의 첫 내용 올리기는 실패를 로그로 남기고 버퍼를 놓는다(`destroyBufferNative` 가 같은 잠금을 쥔다) — 잠금을 놓은 뒤에 부른다.
            if ( desc._type == RHIBufferType::Structured )
            {
                const RHIBufferHandle buffer = makeStructuredBuffer( desc );
                return buffer != nullptr ? uploadInitialContent( buffer, desc ) : nullptr;
            }
            const scoped_lock<mutex> lock{ _bufferLock };
            switch ( desc._type )
            {
                case RHIBufferType::Constant:
                case RHIBufferType::ConstantPage:
                {
                    FakeConstantBuffer& constant = _listLiveConstantBuffer.emplace_back();
                    constant._handle             = makeBuffer( RHIBufferType::Constant );
                    constant._listByte.assign( desc._sizeBytes, uint8{ 0 } );
                    return constant._handle;
                }
                case RHIBufferType::Structured:
                {
                    break; // 위에서 돌려줬다
                }
                case RHIBufferType::GPUVertex:
                {
                    ++_gpuVertexBufferCount;
                    return makeBuffer();
                }
                case RHIBufferType::Index:
                {
                    const uint8* const pBytes = static_cast<const uint8*>( desc._pInitialData );
                    _lastIndexContent.assign( pBytes, pBytes + desc._sizeBytes );
                    return makeBuffer();
                }
                case RHIBufferType::Vertex:
                case RHIBufferType::GPUIndex:
                {
                    return makeBuffer();
                }
                case RHIBufferType::Readback:
                {
                    _lastReadbackBytes = desc._sizeBytes;
                    return makeBuffer();
                }
            }
            return nullptr;
        }
        /** @brief 구조 버퍼 하나를 셉니다. 만들기를 실패시키기로 한 원소 수면 nullptr 입니다. */
        RHIBufferHandle makeStructuredBuffer( const RHIBufferDesc& desc )
        {
            const scoped_lock<mutex> lock{ _bufferLock };
            ++_structuredCreateCount;
            _lastStructuredElementCount = desc._elementCount;
            if ( _failStructuredElementCount != 0 && desc._elementCount == _failStructuredElementCount )
            {
                ++_failedStructuredCreateCount;
                return nullptr;
            }
            return makeBuffer();
        }
        /** @brief 상수 버퍼는 만든 크기, 나머지는 `_bufferAccessBytes` 입니다. */
        uint64 findBufferAccessBytesNative( RHIBufferHandle buffer ) const override
        {
            const FakeConstantBuffer* const pConstant = findConstantBuffer( buffer );
            return pConstant != nullptr ? pConstant->_listByte.size() : _bufferAccessBytes;
        }
        RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override
        {
            ++_bufferUpdateCount;
            if ( _bufferUpdateResult == RHISubmitResult::Accepted )
                _bufferUpdateBytes += regions.getTotalBytes();
            return _bufferUpdateResult;
        }

        bool              pollTextureTransferReadyNative() override { return true; }
        RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& ) override { return submitFakeTextureUpload(); }
        RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& ) override { return submitFakeTextureUpload(); }
        /** @brief 백엔드에 닿은 텍스처 쓰기 전송을 세고 `_textureUploadResult` 를 돌려줍니다(받으면 센 수가 시리얼이다). */
        RHITransferSubmit submitFakeTextureUpload()
        {
            ++_textureUploadCount;
            if ( _textureUploadResult == RHISubmitResult::Accepted )
                return RHITransferSubmit::makeAccepted( _textureUploadCount, 1 );
            return RHITransferSubmit::fromUnaccepted( _textureUploadResult );
        }
        RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& ) override
        {
            ++_textureReadbackCount;
            if ( _textureReadbackResult == RHISubmitResult::Accepted )
                return RHITransferSubmit::makeAccepted( _textureReadbackCount, 1 );
            return RHITransferSubmit::fromUnaccepted( _textureReadbackResult );
        }

        RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& ) override
        {
            if ( _bFailPipelineState != SW_FALSE )
                return RHIPipelineStateHandle{};
            FakePipelineState& state = _listLivePipelineState.emplace_back();
            state._handle            = RHIPipelineStateHandle{ _nextPipelineState++ };
            state._renderTargetCount = desc._renderTargetCount;
            std::copy( std::begin( desc._arrRTVFormat ), std::end( desc._arrRTVFormat ), std::begin( state._arrRTVFormat ) );
            state._depthStencilFormat = desc._depthStencilFormat;
            return state._handle;
        }
        RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage&, string_view ) override
        {
            if ( _bFailPipelineState != SW_FALSE )
                return RHIPipelineStateHandle{};
            FakePipelineState& state = _listLivePipelineState.emplace_back();
            state._handle            = RHIPipelineStateHandle{ _nextPipelineState++ };
            state._bCompute          = SW_TRUE;
            return state._handle;
        }
        /** @brief 구간 쓰기를 세고 CPU 메모리에 옮깁니다(범위는 입구가 봤다). */
        void writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override
        {
            ++_constantSliceWriteCount;
            FakeConstantBuffer* const pConstant = VectorUtil::findIf( _listLiveConstantBuffer, [&write]( const FakeConstantBuffer& constant )
            { return constant._handle == write.getBuffer(); } );
            if ( pConstant == nullptr )
                return; // 테스트가 손으로 지은 핸들(종류만 적은 고정 번호)이다
            const uint8* const pSource = static_cast<const uint8*>( write.getData() );
            std::copy( pSource, pSource + write.getSize(), pConstant->_listByte.begin() + write.getOffset() );
        }
        [[nodiscard]] bool readReadbackBufferNative( RHIBufferHandle, uint32, void* ) override
        {
            ++_readbackReadCount;
            return _bReadbackReadable != SW_FALSE;
        }
        RHITextureHandle createTextureNative( const RHITextureDesc& ) override { return RHITextureHandle{ _nextTexture != 0 ? _nextTexture++ : 0 }; }
        /** @brief 메모리 없는 힙 번호를 냅니다. 그 위에 놓는 텍스처(`RHITextureDesc::_placement`)도 `createTextureNative` 가 보통 텍스처와 같은 번호로 답한다. */
        RHITransientHeapHandle createTransientHeapNative( uint64 ) override { return RHITransientHeapHandle{ _nextTransientHeap++ }; }
        RHITextureSRVIndex     registerBindlessTextureNative( RHITextureHandle ) override { return RHITextureSRVIndex{ makeTextureView( false ) }; }
        bool                   rebindBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        RHITextureSRVIndex     reserveBindlessTextureIndexNative() override { return kInvalidDescriptorIndex; }
        bool                   activateReservedBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        uint64                 findAllocationBytesNative( RHIBufferHandle ) const override { return _allocationBytes; }
        uint64                 findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& ) const override { return _allocationBytes; }
        bool                   describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override
        {
            outInfo = _textureInfo;
            if ( VectorUtil::contains( _listDepthTexture, texture ) )
            {
                outInfo._format        = constant::render::kDepthStencilFormat;
                outInfo._bRenderTarget = SW_FALSE;
                outInfo._bDepthStencil = SW_TRUE;
            }
            return texture != nullptr;
        }
        bool unregisterBindlessTextureNative( RHITextureSRVIndex ) override
        {
            _listReleaseStep.push_back( "srv" );
            return true;
        }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle ) override { return _bufferSRV != kInvalidDescriptorIndex ? _bufferSRV : RHIBufferSRVIndex{ _nextBufferView++ }; }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& ) override { return RHIBufferSRVIndex{ _nextBufferView++ }; }
        bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override { return index != _releasedIndex; }
        RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle ) override
        {
            return _bFailBufferUAV != SW_FALSE ? RHIUnorderedAccessIndex{ kInvalidDescriptorIndex } : RHIUnorderedAccessIndex{ _nextBufferView++ };
        }
        RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle ) override { return RHIUnorderedAccessIndex{ makeTextureView( true ) }; }
        bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex ) override
        {
            _listReleaseStep.push_back( "uav" );
            return true;
        }
        [[nodiscard]] bool destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& ) override
        {
            const scoped_lock<mutex> lock{ _bufferLock };
            _listDestroyedBuffer.push_back( buffer );
            VectorUtil::removeIf( _listLiveConstantBuffer, [buffer]( const FakeConstantBuffer& constant )
            { return constant._handle == buffer; } );
            return _uniqueLiveBuffer.erase( buffer ) != 0;
        }
        [[nodiscard]] bool destroyTextureNative( RHITextureHandle, RHIReleasedResource& outReleased ) override
        {
            _listReleaseStep.push_back( "texture" );
            outReleased._transferSerial = _textureTransferSerial;
            outReleased._release        = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [pReleasedCount = _pReleasedCount]()
            {
                if ( pReleasedCount != nullptr )
                    ++( *pReleasedCount );
            } );
            return true;
        }
        [[nodiscard]] bool destroyTransientHeapNative( RHITransientHeapHandle ) override { return true; }
        [[nodiscard]] bool destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& ) override
        {
            _listDestroyedPipelineState.push_back( pso );
            // 손으로 지은 핸들(테스트의 고정 번호)도 받는다 — 산 목록에 있으면 뺀다.
            VectorUtil::removeIf( _listLivePipelineState, [pso]( const FakePipelineState& state )
            { return state._handle == pso; } );
            return true;
        }
    };

    /**
     * @brief 기반 `IRHICommandContext` 의 렌더 패스 규칙을 그대로 쓰고 네이티브 동작은 세기만 하는 커맨드 컨텍스트입니다(패스 규칙 · 진단 테스트).
     * @details 진단은 넘겨받은 디바이스의 `getDrawDiagnostics` 로 나간다 — 실제 백엔드와 같은 길이다.
     */
    class FakeRHICommandContext final : public IRHICommandContext
    {
    public:
        uint32                   _beginNativeCount{ 0 };                          /**< `beginRenderPassNative` 횟수 */
        uint32                   _endNativeCount{ 0 };                            /**< `endRenderPassNative` 횟수 — 기반이 열린 패스가 있을 때만 부른다 */
        uint32                   _drawNativeCount{ 0 };                           /**< 나간 드로우 수(패스가 없어 버린 드로우는 세지 않는다) */
        uint32                   _blitNativeCount{ 0 };                           /**< 백엔드에 닿은 블릿 수 */
        uint32                   _copyRegionCount{ 0 };                           /**< 백엔드에 닿은 버퍼 구간 복사 수 */
        uint32                   _readbackCopyBytes{ 0 };                         /**< 백엔드에 닿은 되읽기 복사 바이트의 합 */
        uint32                   _constantWriteCount{ 0 };                        /**< 백엔드에 닿은 상수 버퍼 쓰기 수 */
        uint32                   _dispatchNativeCount{ 0 };                       /**< 백엔드에 닿은 디스패치 수(간접 포함) */
        uint32                   _uavBarrierNativeCount{ 0 };                     /**< 백엔드에 닿은 버퍼 UAV 배리어 수 */
        uint64                   _bufferBytes{ 256 };                             /**< `findBufferBytes` 가 답할 모든 버퍼의 크기 */
        mutable uint32           _findBufferBytesCount{ 0 };                      /**< `findBufferBytes` 호출 수 */
        RHIPhysicalExtent        _targetExtent{ 64, 32 };                         /**< 패스 타깃의 크기 */
        RHIRenderPassBeginResult _beginResult{ RHIRenderPassBeginResult::Begun }; /**< `beginRenderPassNative` 가 답할 결과(타깃을 못 건 백엔드 흉내) */
        RHIViewport              _viewport{ 0.0f, 0.0f };                         /**< 백엔드에 닿은 마지막 뷰포트(닿기 전에는 크기 0) */
        RHIScissorRect           _scissor{};                                      /**< 백엔드에 닿은 마지막 가위 */
        vector<RHITextureHandle> _listTransitionTexture;                          /**< 백엔드에 닿은 텍스처 전이의 핸들(차례대로) */
        uint32                   _insideSuspendedPassMask{ 0 };                   /**< 열어 둔 패스 안에 기록할 수 있는 일(`1u << RHIOutOfPassCommand`). 0 이면 DX12 · Vulkan 처럼 모두 끊는다 */
        uint32                   _markerNativeCount{ 0 };                         /**< 공용 입구를 지나 백엔드에 닿은 표지 · 브레드크럼 수 */
        uint8                    _bNativeStream : 1;                              /**< `hasNativeStream` 이 답할 값(SW_FALSE 면 빌리지 못한 리스트 흉내) */

        /** @brief 진단을 낼 디바이스와 함께 만듭니다. */
        explicit FakeRHICommandContext( FakeRHIDevice& device )
            : _bNativeStream{ SW_TRUE }
            , _pDevice{ &device }
        {
        }

        using IRHICommandContext::resetBindings; /**< 스트림 시작 — 백엔드가 부르는 자리를 테스트가 흉내 낸다 */
        /** @brief 공용 기반이 든 바인딩입니다(백엔드가 드로우 직전에 읽는 것). */
        RHIRecordingBindings& getBindings() { return _bindings; }

        void beginEventMarker( const utf8* ) override
        {
            if ( isRecordable( "beginEventMarker" ) )
                ++_markerNativeCount;
        }
        void endEventMarker() override
        {
            if ( isRecordable( "endEventMarker" ) )
                ++_markerNativeCount;
        }
        void writeBreadcrumb( uint32 ) override
        {
            if ( isRecordable( "writeBreadcrumb" ) )
                ++_markerNativeCount;
        }

    protected:
        IRHIDevice&              getContextDevice() const override { return *_pDevice; }
        bool                     hasNativeStream() const override { return _bNativeStream != SW_FALSE; }
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo&, RHIPhysicalExtent& outTargetExtent ) override
        {
            ++_beginNativeCount;
            outTargetExtent = _targetExtent;
            return _beginResult;
        }
        void setViewportNative( const RHIViewport& viewport ) override { _viewport = viewport; }
        void setScissorRectNative( const RHIScissorRect& rect ) override { _scissor = rect; }
        void endRenderPassNative() override { ++_endNativeCount; }
        void drawInstancedNative( uint32, uint32, uint32, uint32 ) override { ++_drawNativeCount; }
        void drawIndexedInstancedNative( uint32, uint32, uint32, int32, uint32 ) override { ++_drawNativeCount; }
        void drawIndirectNative( const RHICheckedIndirectArgs&, bool ) override { ++_drawNativeCount; }
        void dispatchComputeNative( uint32, uint32, uint32 ) override { ++_dispatchNativeCount; }
        void dispatchIndirectNative( const RHICheckedIndirectArgs& ) override { ++_dispatchNativeCount; }
        void transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override
        {
            for ( uint32 index = 0; index < count; ++index )
            {
                _listTransitionTexture.push_back( pTransition[index]._texture );
            }
        }
        void   blitTextureNative( const RHICheckedTextureBlit& ) override { ++_blitNativeCount; }
        void   transitionBuffersNative( const RHIBufferTransition*, uint32 ) override {}
        void   copyBufferToReadbackNative( const RHICheckedBufferReadback& copy ) override { _readbackCopyBytes += copy.getCopyBytes(); }
        uint64 findBufferBytes( RHIBufferHandle ) const override
        {
            ++_findBufferBytesCount;
            return _bufferBytes;
        }
        void copyBufferRegionNative( const RHICheckedBufferCopy& ) override { ++_copyRegionCount; }
        void uavBarrierNative( const RHICheckedUAVBarrier& ) override { ++_uavBarrierNativeCount; }
        void uavBarrierTextureNative( RHITextureHandle texture ) override { _listTransitionTexture.push_back( texture ); }
        void fullBarrierNative() override {}
        void updateConstantBufferNative( const RHICheckedBufferWrite& ) override { ++_constantWriteCount; }
        bool canRecordInsideSuspendedRenderPass( RHIOutOfPassCommand command ) const override { return ( _insideSuspendedPassMask & ( 1u << static_cast<uint32>( command ) ) ) != 0; }

    private:
        FakeRHIDevice* _pDevice; ///< 진단을 든 디바이스
    };
} // namespace sw::test
