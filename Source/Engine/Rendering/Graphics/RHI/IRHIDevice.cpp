#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/atomic.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Diagnostics/BusyTimeAccumulator.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Diagnostics/ShutdownPhaseLog.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Window/IRenderSurface.h"
#include "Engine/Rendering/Graphics/Core/RetireList.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/IRHIUsageSink.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIDiagnosticSwitches.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/ConstantBufferPagePool.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureUpload.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 미룬 해제 줄의 칸 종류입니다. 부르는 쪽은 핸들 형식으로 `IRHIDevice::releaseHandle` 오버로드를 고르고, 줄은 packed 값과 이 종류를 든다. */
    ENUM()
    enum class RHIHandleType : uint8
    {
        BindlessResource = 0, ///< `registerBindlessBufferSRV` 가 돌려준 인덱스이며 `unregisterBindlessResource` 로 해제한다.
        BindlessTexture,      ///< `registerBindlessTexture` 가 돌려준 인덱스이며 `unregisterBindlessTexture` 로 해제한다.
        BindlessUAV,          ///< `registerBindlessBufferUAV` · `registerBindlessTextureUAV` 가 돌려준 인덱스이며 `unregisterBindlessUAV` 로 해제한다.
        Buffer,               ///< `RHIBufferHandle`
        Texture,              ///< `RHITextureHandle`
        PipelineState,        ///< `RHIPipelineStateHandle`
        TransientHeap,        ///< `RHITransientHeapHandle`
    };

    /**
     * @brief 핸들 하나를 그 종류의 백엔드 파괴 함수로 내립니다.
     * @details 백엔드가 "산 핸들이 아니었다" 고 하면 같은 핸들을 두 번 놓았거나(또는 다른 장치의 핸들) — 검사 구성에서 단언한다. 핸들 표의 세대가 있어 두 번째 해제가
     *          다른 자원을 놓지는 않지만, 그 자리는 소유가 둘로 갈린 결함이다(언리얼 `FRHIResource` 의 참조 수 0 아래 해제 검사와 같은 자리).
     */
    void IRHIDevice::releaseNow( RHIHandleType type, uint64 packed )
    {
        requireRegistryMutableNow( "releaseHandle" );
        bool bLive = true;
        switch ( type )
        {
            case RHIHandleType::BindlessResource:
            {
                unregisterBindlessResource( RHIBufferSRVIndex{ packed } );
                return;
            }
            case RHIHandleType::BindlessTexture:
            {
                unregisterBindlessTexture( RHITextureSRVIndex{ packed } );
                return;
            }
            case RHIHandleType::BindlessUAV:
            {
                unregisterBindlessUAV( RHIUnorderedAccessIndex{ packed } );
                return;
            }
            case RHIHandleType::Buffer:
            {
                _pContractValidator->removeBuffer( RHIBufferHandle{ packed } );
                RHIReleasedResource released;
                bLive = destroyBufferNative( RHIBufferHandle{ packed }, released );
                _bufferTypeTable.remove( RHIBufferHandle{ packed } );
                _bufferUploadQueue.removeBuffer( RHIBufferHandle{ packed } );
                if ( bLive )
                    retireResource( std::move( released ), RHIMemoryKey::makeBuffer( RHIBufferHandle{ packed } ) );
                break;
            }
            case RHIHandleType::Texture:
            {
                _pContractValidator->removeTexture( RHITextureHandle{ packed } );
                RHIReleasedResource released;
                bLive = destroyTextureNative( RHITextureHandle{ packed }, released );
                _uploadedTextureSet.remove( RHITextureHandle{ packed } );
                if ( bLive )
                    retireResource( std::move( released ), RHIMemoryKey::makeTexture( RHITextureHandle{ packed } ) );
                break;
            }
            case RHIHandleType::PipelineState:
            {
                RHIReleasedResource released;
                bLive = destroyPipelineStateNative( RHIPipelineStateHandle{ packed }, released );
                if ( bLive )
                    enqueueGPURelease( std::move( released._release ) );
                _pipelineShaderTable.remove( RHIPipelineStateHandle{ packed } );
                break;
            }
            case RHIHandleType::TransientHeap:
            {
                bLive = destroyTransientHeapNative( RHITransientHeapHandle{ packed } );
                break;
            }
        }
        SW_ASSERT( bLive && "RHI handle released twice (or it belongs to another device)" );
    }

    /**
     * @brief 렌더 스레드가 프레임을 끝낼 때까지 미룬 핸들 반환과, 넘긴 · 끝낸 프레임 수입니다(`IRHIDevice::releaseHandle`).
     * @details 미루는 기준은 "지금 든 프레임" 이 아니라 "이 해제 전에 만든 패킷" 이다. 게임 스레드가 짓고 아직 넘기지 않은 패킷도 옛 인덱스를 값으로 들고 있다
     *          (GPUScene 배치의 머티리얼 텍스처 SRV). 그래서 다음에 넘길 프레임(넘긴 수 + 1)이 끝난 뒤에 내린다 — 렌더 스레드가 쉬고 있어도 그렇다.
     *          핸들을 실제로 내리는 일은 장치가 한다.
     */
    class IRHIDevice::DeferredHandleQueue final
    {
    public:
        struct Entry
        {
            uint64        _handle{ 0 }; ///< packed 값(종류는 `_type`) — 줄 안에서만 형식을 지운다
            RHIHandleType _type{ RHIHandleType::BindlessResource };
        };

        /** @brief 넘긴 프레임이 그 핸들을 읽을 수 있으면 줄에 넣고 true 입니다. false 면 지금 내려도 된다. 렌더 스레드 자신은 부르지 않는다. */
        [[nodiscard]] bool tryDefer( const Entry& entry, bool bRenderThreadRunning )
        {
            const uint64 queuedFrameCount = _queuedFrameCount.load( std::memory_order_acquire );
            const bool   bFrameInFlight   = queuedFrameCount != _retiredFrameCount.load( std::memory_order_acquire );
            const bool   bFrameMayRead    = bRenderThreadRunning || bFrameInFlight;
            if ( bFrameMayRead == false )
                return false;
            scoped_lock<mutex> lock{ _mutex };
            _listHandle.push( entry, queuedFrameCount + 1 );
            return true;
        }
        /** @brief 넘긴 프레임 가운데 렌더 스레드가 아직 끝내지 않은 것이 있는지입니다. */
        [[nodiscard]] bool hasFrameInFlight() const { return _queuedFrameCount.load( std::memory_order_acquire ) != _retiredFrameCount.load( std::memory_order_acquire ); }
        /** @brief 렌더 스레드에 프레임 하나를 넘겼습니다. */
        void recordFrameQueued() { _queuedFrameCount.fetch_add( 1, std::memory_order_acq_rel ); }
        /** @brief 렌더 스레드가 프레임 하나를 끝냈습니다. 끝낸 수를 돌려준다. */
        uint64 recordFrameRetired()
        {
            // 끝낸 수는 넘긴 수를 넘지 않는다 — 렌더 스레드를 다시 세운 뒤(셈을 맞췄다) 앞 프레임의 통보가 늦게 오는 일.
            const uint64 queuedFrameCount = _queuedFrameCount.load( std::memory_order_acquire );
            uint64       current          = _retiredFrameCount.load( std::memory_order_acquire );
            while ( current < queuedFrameCount && _retiredFrameCount.compare_exchange_weak( current, current + 1, std::memory_order_acq_rel ) == false )
            {
            }
            return _retiredFrameCount.load( std::memory_order_acquire );
        }
        /** @brief 넘긴 프레임을 모두 끝낸 것으로 셈을 맞춥니다(렌더 스레드가 서거나 풀리는 자리 — 든 프레임이 없다). */
        void recordAllFramesRetired() { _retiredFrameCount.store( _queuedFrameCount.load( std::memory_order_acquire ), std::memory_order_release ); }
        /** @brief 기다리던 프레임이 @p retiredFrameCount 이하인 것만 꺼냅니다. 아직 끝나지 않은 프레임(또는 짓는 중인 패킷)이 읽을 수 있는 것은 남긴다. */
        void takeRetired( uint64 retiredFrameCount, vector<Entry>& outListEntry )
        {
            scoped_lock<mutex> lock{ _mutex };
            _listHandle.takeReady( retiredFrameCount, outListEntry );
        }

    private:
        mutex                         _mutex;
        RetireList<Entry> _listHandle SW_GUARDED_BY( _mutex ); ///< 키 = 렌더 스레드에 넘긴 프레임 번호(1부터) — 이 프레임이 끝나야 내린다
        atomic<uint64>                _queuedFrameCount{ 0 };  ///< 렌더 스레드에 넘긴 프레임 수(누적)
        atomic<uint64>                _retiredFrameCount{ 0 }; ///< 렌더 스레드가 끝낸 프레임 수(누적, 넘긴 수를 넘지 않는다)
    };

    /** @brief 예약했고 렌더 스레드가 아직 살리지 않은 텍스처 번호와 그 번호가 처음 가리킬 텍스처입니다(`IRHIDevice::reserveBindlessTexture`). 살리는 일은 장치가 한다. */
    class IRHIDevice::BindlessReservationQueue final
    {
    public:
        struct Entry
        {
            RHITextureSRVIndex _index{ kInvalidDescriptorIndex };
            RHITextureHandle   _placeholder{ 0 };
        };

        void push( const Entry& entry )
        {
            scoped_lock<mutex> lock{ _mutex };
            _listEntry.push_back( entry );
        }
        /** @brief 쌓인 예약을 모두 꺼냅니다. 없으면 nullptr 입니다. 받은 목록은 다음에 꺼낼 때까지 산다(렌더 스레드만). */
        [[nodiscard]] const vector<Entry>* takeAll()
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _listEntry.empty() )
                return nullptr;
            _listTaken.clear();
            _listTaken.swap( _listEntry );
            return &_listTaken;
        }

    private:
        mutex                    _mutex;
        vector<Entry> _listEntry SW_GUARDED_BY( _mutex );
        vector<Entry>            _listTaken; ///< 꺼내 살리는 동안의 목록. 용량을 남겨 줄과 맞바꾼다
    };

    RHITextureSRVIndex IRHIDevice::reserveBindlessTexture( RHITextureHandle placeholder )
    {
        if ( placeholder == nullptr )
            return kInvalidDescriptorIndex;
        const RHITextureSRVIndex index = reserveBindlessTextureIndex();
        if ( index == kInvalidDescriptorIndex )
            return kInvalidDescriptorIndex;
        _pBindlessReservationQueue->push( BindlessReservationQueue::Entry{ index, placeholder } );
        return index;
    }

    void IRHIDevice::activateReservedBindlessTextures()
    {
        const vector<BindlessReservationQueue::Entry>* const pListEntry = _pBindlessReservationQueue->takeAll();
        if ( pListEntry == nullptr )
            return;
        for ( const BindlessReservationQueue::Entry& entry : *pListEntry )
        {
            if ( activateReservedBindlessTexture( entry._index, entry._placeholder ) )
                continue;
            // 자리 텍스처(로드 중 · 누락 체커)는 기동이 올려 둔다 — 못 살리면 결함이다. 번호는 산 칸이 아니라 해제가 놓지 못하므로 그 번호를 쥔 쪽은 빈 번호를 그린다.
            SW_LOG_ERROR_ID( "RHI.ReservedBindlessActivateFailed", "%#: the reserved bindless index %# could not point at texture %#", getBackendName(), entry._index.getValue(), entry._placeholder.getPacked() );
        }
    }

    RHICapabilities IRHIDevice::getCapabilities() const
    {
        return RHIAvailability::getStaticCapabilities( getBackendType() ); // 정적 테이블 — 런타임에 갈리는 능력은 백엔드가 override 한다
    }

    namespace
    {
        struct IRHIDeviceInternal
        {
            /** @brief 비동기 컴퓨트 큐가 없는 백엔드에 그 큐를 부른 호출 쪽 결함을 한 번 알립니다. 세 입구(목록 만들기 · 제출 · 기다리기)가 같은 결함이라 알림도 한 번이다. */
            static void reportAsyncComputeUnsupported( const utf8* pBackendName )
            {
                SW_LOG_ERROR_ONCE_ID( "RHI.AsyncComputeUnsupported", "%# has no async compute queue (_bAsyncCompute is false) - the caller must check the capability", pBackendName );
            }

            static bool isValidBytes( uint64 sizeBytes, const utf8* pCaller )
            {
                if ( sizeBytes != 0 )
                    return true;
                SW_LOG_ERROR_ID( "RHI.BufferSizeZero", "%#: a resource of zero bytes cannot be created", pCaller );
                return false;
            }
            /**
             * @brief 원소 크기 × 개수가 0 이 아니고 32비트에 담기는지 봅니다. 백엔드는 이 검사를 지난 서술만 받는다.
             * @details uint32 로 곱하면 넘쳐서 조용히 작은 버퍼가 생기고 셰이더는 원래 개수만큼 쓴다. DX11 · GL · Vulkan 은 API 가 32비트 크기를 받는다.
             */
            static bool isValidElements( uint32 elementSize, uint32 elementCount, const utf8* pCaller )
            {
                const uint64 totalBytes = static_cast<uint64>( elementSize ) * static_cast<uint64>( elementCount );
                if ( totalBytes > uint64{ std::numeric_limits<uint32>::max() } )
                {
                    SW_LOG_ERROR_ID( "RHI.BufferSizeOverflow", "%#: the structured buffer does not fit in a 32-bit size (%# x %# = %# bytes)", pCaller, elementSize, elementCount, totalBytes );
                    return false;
                }
                return isValidBytes( totalBytes, pCaller );
            }
            static bool isValidContent( const void* pData, uint32 sizeBytes, const utf8* pCaller )
            {
                if ( pData != nullptr )
                    return isValidBytes( sizeBytes, pCaller );
                SW_LOG_ERROR_ID( "RHI.BufferContentMissing", "%#: this buffer is created with its content, but none was given (%# bytes)", pCaller, sizeBytes );
                return false;
            }
            /**
             * @brief 정점 · 인덱스 · GPU 정점 버퍼의 크기를 복사 정렬(`kRHIBufferCopyAlignment`)의 배수로 올립니다. 올린 크기가 32비트를 넘으면 오류를 남기고 0 입니다.
             * @details 이 버퍼들은 복사의 도착이다(DX12 첫 내용 복사, 구간 갱신, `copyBufferRegion`). 16비트 인덱스 수가 홀수면 크기가 2 의 배수에 그쳐 버퍼 전체 복사가
             *          정렬 검사(`RHICheckedBufferRegions::check`)에 걸린다. 언리얼 D3D12 RHI 도 버퍼 할당 크기를 정렬 단위로 올린다.
             */
            static uint32 alignBufferBytes( uint32 sizeBytes, const utf8* pCaller )
            {
                const uint64 alignedBytes = MathUtil::align( static_cast<uint64>( sizeBytes ), uint64{ kRHIBufferCopyAlignment } );
                if ( alignedBytes <= uint64{ std::numeric_limits<uint32>::max() } )
                    return static_cast<uint32>( alignedBytes );
                SW_LOG_ERROR_ID( "RHI.BufferSizeOverflow", "%#: %# bytes rounded up to %#-byte copies do not fit in a 32-bit size", pCaller, sizeBytes, kRHIBufferCopyAlignment );
                return 0;
            }
            /**
             * @brief 첫 내용을 담아 만드는 버퍼를 정렬한 크기로 만듭니다. 크기가 이미 정렬이면 받은 내용을 그대로 넘기고, 아니면 끝을 0 으로 채운 사본을 넘긴다(원본 뒤를 읽지 않는다).
             * @param createNative `( const void* pData, uint32 sizeBytes ) -> RHIBufferHandle` 백엔드 생성
             */
            template <typename CreateNative>
            static RHIBufferHandle createWithAlignedContent( const void* pData, uint32 sizeBytes, const utf8* pCaller, CreateNative&& createNative )
            {
                const uint32 alignedBytes = alignBufferBytes( sizeBytes, pCaller );
                if ( alignedBytes == 0 )
                    return RHIBufferHandle{ 0 };
                if ( alignedBytes == sizeBytes )
                    return createNative( pData, sizeBytes );
                vector<uint8> padded( alignedBytes, uint8{ 0 } );
                Memory::copy( padded.data(), pData, sizeBytes );
                return createNative( static_cast<const void*>( padded.data() ), alignedBytes );
            }
            /** @brief @p desc 의 내용 · 크기만 정렬한 값으로 바꾼 사본입니다(백엔드 생성에 넘긴다). */
            static RHIBufferDesc withContent( const RHIBufferDesc& desc, const void* pContent, uint32 contentBytes )
            {
                RHIBufferDesc content = desc;
                content._pInitialData = pContent;
                content._sizeBytes    = contentBytes;
                return content;
            }
            /** @brief 검사한 자원의 등록이 무효 번호면 알리고, 번호를 그대로 돌려줍니다. */
            template <typename IndexType>
            static IndexType validateIndex( IndexType index, const utf8* pCaller, uint64 handle )
            {
                if ( index == kInvalidDescriptorIndex )
                    SW_LOG_ERROR_ID( "RHI.BindlessRegisterFailed", "%#: no index for resource %# (unknown handle, full table, or the backend could not create the view)", pCaller, handle );
                return index;
            }
            static void reportIndexNotOwned( bool bReleased, const utf8* pCaller, uint32 index )
            {
                if ( bReleased == false )
                    SW_LOG_ERROR_ID( "RHI.BindlessIndexNotOwned", "%#: index %# is not a live index of this table - released twice, or an index of another kind", pCaller, index );
            }
            /** @brief 컴퓨트 스테이지의 groupshared 바이트가 장치 한도 안이면 true 입니다. 넘으면 PSO 를 만들지 않는다(드라이버마다 링크 실패 · 장치 소실로 갈리는 일을 한 곳에서 거절한다). */
            static bool validateGroupShared( const RHICompiledShaderStage& stage, const RHICapabilities& capabilities, const utf8* pCaller, string_view shaderPath )
            {
                if ( stage._groupSharedBytes <= capabilities._limits._maxComputeSharedMemoryBytes )
                    return true;
                SW_LOG_ERROR_ID( "RHI.ComputeGroupSharedOverLimit", "%#: compute shader '%#' uses %# bytes of groupshared memory - the device allows %#", pCaller, shaderPath, stage._groupSharedBytes,
                                 capabilities._limits._maxComputeSharedMemoryBytes );
                return false;
            }
            /**
             * @brief 버퍼 @p sizeBytes 가 장치 한도 @p maxBytes 안이면 true 입니다. 넘으면 만들지 않는다(Vulkan 은 범위 밖 디스크립터가 정의되지 않은 동작, D3D12 는 장치 제거, WebGPU 는 검증 오류다).
             * @param pLimitName 로그에 싣는 한도 이름(`RHIDeviceLimits` 의 칸)
             */
            static bool isWithinLimit( uint64 sizeBytes, uint32 maxBytes, const utf8* pLimitName, const utf8* pCaller )
            {
                if ( sizeBytes <= maxBytes )
                    return true;
                SW_LOG_ERROR_ID( "RHI.BufferOverDeviceLimit", "%#: %# bytes is over the device limit %# = %# bytes - not created", pCaller, sizeBytes, pLimitName, maxBytes );
                return false;
            }
            /**
             * @brief 상수 버퍼 @p sizeBytes 를 256 B 로 올려 프레임 칸 수만큼 잇댄 링이 32 비트에 담기면 true 입니다.
             * @details 백엔드는 이 링 하나를 만들고 칸 오프셋을 32 비트로 센다. 장치 한도(`maxUniformBufferRange`)가 4 GB 인 장치(AMD)와 한도를 보지 않는 페이지는
             *          32 비트 곱이 감겨 작은 버퍼가 성공으로 만들어지고 칸 쓰기가 범위 밖으로 나간다.
             */
            static bool isValidConstantRing( uint32 sizeBytes, const utf8* pCaller )
            {
                const uint64 ringBytes = MathUtil::align( static_cast<uint64>( sizeBytes ), uint64{ constant::render::kConstantBufferAlignment } ) * constant::render::kMaxFrameCountInFlight;
                if ( ringBytes <= uint64{ std::numeric_limits<uint32>::max() } )
                    return isValidBytes( sizeBytes, pCaller );
                SW_LOG_ERROR_ID( "RHI.BufferSizeOverflow", "%#: %# bytes x %# frames in flight do not fit in a 32-bit size", pCaller, sizeBytes, constant::render::kMaxFrameCountInFlight );
                return false;
            }
        };
    } // namespace

    // 비동기 컴퓨트 큐가 없는 백엔드(능력 `_bAsyncCompute` 가 거짓)의 길이다. 부르는 쪽이 능력을 먼저 물으므로 여기 오면 호출 쪽 결함이다 — 그래픽스 큐로 대신 내지 않는다.
    unique_ptr<IRHICommandList> IRHIDevice::createAsyncComputeCommandList()
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
        return nullptr;
    }

    RHIQueueSyncPoint IRHIDevice::submitAsyncComputeInternal( [[maybe_unused]] IRHICommandList* pCmdList )
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
        return RHIQueueSyncPoint{};
    }

    void IRHIDevice::waitForAsyncCompute( [[maybe_unused]] RHIQueueSyncPoint point )
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
    }

    void IRHIDevice::requireRegistryMutableNow( const utf8* pWhat ) const
    {
        if ( _bParallelRecording.load( std::memory_order_relaxed ) == false )
            return;
        // 로그만 남기면 프레임마다 쏟아지는 다른 줄에 묻힌다. 이건 "언젠가 GPU 가 쓰레기 디스크립터를 읽는다" 는 뜻이라 그 자리에서 멈춘다.
        FatalFormat::reportFatalError( "%# tries to change the resource table during parallel pass recording. Creation/registration/release must finish in the graph setup phase "
                                       "(a resize during recording leaves the descriptor references held by draws dangling and the GPU dies with a PageFault) - "
                                       "release it through IRHIDevice::releaseHandle (see setParallelRecording)",
                                       pWhat );
    }

    void IRHIDevice::beginFrame()
    {
        assumeRenderThreadRole(); // 프레임 진행 상태는 렌더 스레드의 것이다 — 다른 스레드의 그리기는 `RenderThread::executeAndWait` 로 넘긴다
        ++_frameNumber;
        _bFrameOpen.store( true, std::memory_order_release );
        _uploadBudget.beginFrame();
        activateReservedBindlessTextures(); // 예약한 번호를 그려지기 전에 살린다
        reportResourceCounts();
        beginFrameInternal();
        refillSpareCommandLists(); // 끝난 프레임의 리스트가 풀로 돌아온 뒤에 센다
        _pContractValidator->beginFrame( isFrameStarted() );
        // 렌더 스레드 밖에서 낸 버퍼 갱신을 이 프레임의 어떤 기록(텍스처 전송 · 준비 · 그래프 · 포크)보다 먼저 기록한다. 비우는 곳은 여기 하나다.
        flushQueuedBufferUploads();
    }

    void IRHIDevice::endFrame( bool bVsync, bool bPresent )
    {
        assumeRenderThreadRole();
        if ( IRHICommandContext* const pFrameStream = getFrameStreamContext() )
            pFrameStream->endRenderPass();
        endFrameInternal( bVsync, bPresent );
        _pContractValidator->endFrame();
        _bFrameOpen.store( false, std::memory_order_release );
    }

    IRHIDevice::BufferUploadRoute IRHIDevice::routeBufferUpload( RHIBufferHandle buffer, const utf8* pWhat )
    {
        if ( _renderThreadLink.isCurrentThreadOutside() )
            return BufferUploadRoute::Queue;
        if ( ThreadUtil::getCurrentThreadID() == _passRecordingThreadID.load( std::memory_order_relaxed ) )
        {
            SW_LOG_ERROR_ID( "RHI.UploadDuringPassRecording", "%# of buffer %# on the thread that records the render graph - the copy would run before the pass lists already recorded, "
                                                              "against the states they transitioned. Nothing was written. Upload before the graph (a prepare step)",
                             pWhat, buffer.getPacked() );
            return BufferUploadRoute::Reject;
        }
        _pContractValidator->recordBufferUpload( buffer, pWhat );
        // 프레임 스트림은 렌더 스레드의 것이다. 렌더 스레드가 없는 실행에서는 부른 스레드가 스트림을 기록하는 스레드인지 모르므로 만지지 않는다(백엔드가 닫는다).
        IRHICommandContext* const pFrameStream = _renderThreadLink.isRunning() ? getFrameStreamContext() : nullptr;
        if ( pFrameStream != nullptr && pFrameStream->isRenderPassOpen() )
        {
            _drawDiagnostics.reportBufferUpdateInsideRenderPass( pWhat );
            pFrameStream->endRenderPass();
        }
        // 이어 그리려고 열어 둔 패스는 여기서 닫지 않는다. 복사를 프레임 스트림에 넣는 백엔드만 `endRenderPassForCopy` 로 닫고, DX11 · GL 의 즉시 갱신은 묶음을 잇는다.
        return BufferUploadRoute::Record;
    }

    bool IRHIDevice::acceptTextureUpload( RHITextureHandle texture, bool bRewrite, const utf8* pWhat )
    {
        if ( bRewrite )
        {
            if ( _renderThreadLink.isCurrentThreadOutside() )
            {
                SW_LOG_ERROR_ID( "RHI.TextureRewriteOffRenderThread", "%# of texture %# from a thread other than the render thread - the texture already has content a frame can read, and the transfer has no order "
                                                                      "against that frame. Nothing was written. Queue the update for the render thread (TextureCache::requestRegionUpdate)",
                                 pWhat, texture.getPacked() );
                return false;
            }
            if ( ThreadUtil::getCurrentThreadID() == _passRecordingThreadID.load( std::memory_order_relaxed ) )
            {
                SW_LOG_ERROR_ID( "RHI.UploadDuringPassRecording", "%# of texture %# on the thread that records the render graph - the transfer would run before the pass lists already recorded. "
                                                                  "Nothing was written. Upload before the graph (a prepare step)",
                                 pWhat, texture.getPacked() );
                return false;
            }
        }
        _pContractValidator->recordTextureUpload( texture, pWhat );
        return true;
    }

    bool IRHIDevice::acceptTextureReadback( RHITextureHandle texture, const utf8* pWhat )
    {
        if ( _pContractValidator->hasRecordedTextureUse( texture ) == false )
            return true;
        SW_LOG_ERROR_ID( "RHI.TextureReadbackAfterFrameUse", "%# of texture %# after this frame recorded a transition or a render pass of it - the copy would run before those commands and read the previous "
                                                             "content. Nothing was read. Read back after endFrame",
                         pWhat, texture.getPacked() );
        return false;
    }

    void IRHIDevice::requireFrameSegment( bool bOpened, const utf8* pBackend )
    {
        if ( bOpened == false )
            FatalFormat::reportFatalError( "%#: could not open the next frame segment (out of memory or device lost) - a frame is never dropped halfway", pBackend );
    }

    void IRHIDevice::retireResource( RHIReleasedResource released, const RHIMemoryKey& key )
    {
        const bool bTransferPending = released._transferSerial != 0 && _transferSerials.isComplete( released._transferSerial ) == false;
        if ( bTransferPending == false )
        {
            _releaseQueue.enqueueResource( std::move( released._release ), key, _frameFenceRing.getRecordingSerial() );
            return;
        }
        // 전송과 프레임이 같은 큐라 다음 프레임 펜스도 앞서 낸 전송을 덮지만, 해제가 그 큐 공유에 기대지 않게 전송 완료를 직접 본다.
        // 해제(델리게이트 64 B)와 키는 델리게이트 인라인 버퍼를 넘어 공유 칸 하나에 둔다(전송이 끝나지 않은 채 놓는 드문 길). 한 번만 불리므로 든 해제를 옮겨 넘긴다.
        struct PendingTransferRelease
        {
            RHIResourceReleaseDelegate _release;
            RHIMemoryKey               _key;
        };
        const shared_ptr<PendingTransferRelease> pPending = make_shared<PendingTransferRelease>( PendingTransferRelease{ std::move( released._release ), key } );
        _transferReleaseQueue.enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [this, pPending]()
        { _releaseQueue.enqueueResource( std::move( pPending->_release ), pPending->_key, _frameFenceRing.getRecordingSerial() ); } ),
                                                 released._transferSerial );
    }

    void IRHIDevice::waitForGPUIdle()
    {
        releaseAfterGPUWait( waitIdleInternal() );
    }

    void IRHIDevice::waitForGPUIdleAtShutdown()
    {
        const bool bIdle = waitIdleInternal();
        logShutdownPhase( "gpuIdle" );
        releaseAfterGPUWait( bIdle );
        logShutdownPhase( "releases" );
    }

    void IRHIDevice::logShutdownPhase( const utf8* pPhaseName ) const
    {
        if ( _bShutDown == SW_TRUE )
            return;
        StringBuilder<constant::buffer::kMax64> owner;
        owner.append( "RHI " ).append( getBackendName() );
        ShutdownPhaseLog::write( owner.c_str(), pPhaseName );
    }

    void IRHIDevice::releaseAfterGPUWait( bool bIdle )
    {
        // 전송을 기다리던 해제가 먼저 프레임 해제 큐로 넘어가야 아래에서 함께 놓인다(전송 큐에는 통지가 없다).
        if ( bIdle )
        {
            _transferReleaseQueue.releaseAllCompleted();
            _releaseQueue.releaseAllCompleted();
        }
        else
        {
            abandonReleases();
        }
    }

    void IRHIDevice::abandonReleases()
    {
        _transferReleaseQueue.abandonAll();
        _releaseQueue.abandonAll();
    }

    void IRHIDevice::waitIdle( RHIWaitIdleReason reason )
    {
        SW_LOG_TRACE_ID( "RHI.WaitIdle", "waitIdle (%#)", EnumNameCache::getEnumName( reason ) );
        // 렌더 스레드가 떠 있으면 그 스레드만 이 장치로 기록 · 제출한다. 다른 스레드가 장치 대기(펜스 Signal · 해제 큐 비우기)를 끼워 넣으려면
        // 렌더 스레드가 받은 일을 먼저 모두 끝내야 한다. 렌더 스레드 자신이 부르면 기다릴 것이 없다.
        flushRenderThread();
        // 렌더 스레드가 프레임 사이에서 부르면(창 스왑체인 바꾸기 · 색 공간 바꾸기) 뒤에 받은 패킷이 링에 남아 있다. 그 패킷이 읽을 핸들 · 상수 버퍼 구간은 풀지 않는다 — 그 프레임의 끝이 푼다.
        const bool bPacketsRemain = _renderThreadLink.isRunning() && _renderThreadLink.isCurrentThread() && _pDeferredHandleQueue->hasFrameInFlight();
        // 렌더 스레드가 받은 일을 다 끝냈다 — 그 사이 미룬 핸들을 지금 내린다(GPU 대기 전에 넣어야 같은 대기가 해제 큐까지 비운다).
        if ( bPacketsRemain == false )
            flushDeferredHandleReleases();
        _gpuIdleWaitCount.add();
        if ( reason == RHIWaitIdleReason::Shutdown )
        {
            logShutdownPhase( "renderThread" );
            waitForGPUIdleAtShutdown();
        }
        else
        {
            waitForGPUIdle();
        }
        // 렌더 스레드가 쉬고 GPU 가 비었다 — 레코드 포인터를 쥔 기록이 없으니 놓은 칸을 모두 돌려받는다. 프레임을 열지 않는 도구(굽기 · 쿠킹)는 이 길로만 칸이 돌아온다.
        // 열린 프레임 안의 대기는 풀지 않는다. 그 프레임이 기록했지만 아직 내지 않은 드로우가 놓은 상수 버퍼 구간을 읽으므로, 그 프레임의 완료를 기다린다.
        if ( bPacketsRemain == false && _bFrameOpen.load( std::memory_order_acquire ) == false )
            _frameFenceRing.markIdleWait();
    }

    void IRHIDevice::flushRenderThread()
    {
        _renderThreadLink.flush();
    }

    void IRHIDevice::releaseSurface()
    {
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 스왑체인 생성 · 크기 변경 · 파괴와 같다 — 렌더 스레드가 쉬는 동안 이 스레드가 역할을 빌려 표면을 놓는다
        releaseSurfaceInternal();
    }

    void IRHIDevice::savePipelineCache()
    {
        flushRenderThread(); // 프레임 시작의 주기 저장과 겹치지 않게 비운다
        ScopedThreadRoleBorrow borrow{ _renderThread };
        savePipelineCacheInternal();
    }

    bool IRHIDevice::restoreSurface()
    {
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        return restoreSurfaceInternal();
    }

    bool IRHIDevice::isDeviceLost() const
    {
        return _transferSerials.isLost();
    }

    void IRHIDevice::reportDeviceLost( const utf8* pCause )
    {
        RHITransferSerials& serials = _transferSerials; // 쓰기 접근자 — 표시 저장소는 백엔드가 든 멤버 하나다
        if ( serials.markLost() == false )
            return; // 이미 표시했다 — 보고는 처음 한 번
        SW_LOG_ERROR_ID( "RHI.DeviceLost", "%# device lost (%#) - later transfer submits are rejected and GPU waits stop", getBackendName(), pCause != nullptr ? pCause : "unknown" );
        uint32       arrBreadcrumb[GPUBreadcrumbs::kMaxReported]{};
        const uint32 breadcrumbCount = readLastBreadcrumbs( arrBreadcrumb, GPUBreadcrumbs::kMaxReported );
        GPUBreadcrumbs::reportDeviceLost( getBackendName(), arrBreadcrumb, breadcrumbCount );
        reportDeviceFaultInternal();
    }

    bool IRHIDevice::simulateDeviceLost( bool bHasDevice )
    {
        if ( bHasDevice == false )
            return false;
        SW_LOG_WARNING_ID( "RHI.SimulatedDeviceLost", "%# 장치를 요청대로 잃은 상태로 표시한다(rhi.removeDevice). 이 백엔드는 장치를 지울 수 없어 첫 손실 결과를 본 뒤와 같은 상태이고, 이후 전송 제출은 거절된다",
                           getBackendName() );
        reportDeviceLost( "rhi.removeDevice" ); // 이미 잃은 장치여도 같은 상태다
        return true;
    }

    void IRHIDevice::reportGPUWaitFailure( const utf8* pWhat, RHIWaitResult result )
    {
        const utf8* const pWaitName = pWhat != nullptr ? pWhat : "GPU wait";
        if ( result == RHIWaitResult::TimedOut )
        {
            // 마지막 조각에서도 백엔드가 장치 소실을 답하지 않았다. 드라이버가 멈춘 것으로 보고 잃은 장치와 같은 길로 보낸다(기다림을 이어 가면 렌더 스레드가 영원히 선다).
            SW_LOG_ERROR_ID( "RHI.GPUWaitTimedOut", "%#: '%#' did not complete within %# ms and the device still reports present - treating the GPU as hung", getBackendName(), pWaitName,
                             _gpuWaitTimeout.toMilliseconds() );
        }
        reportDeviceLost( pWaitName );
    }

    void IRHIDevice::reportCommandListDropped( const utf8* pReason ) const
    {
        SW_LOG_ERROR_ONCE_ID( "RHI.CommandListDropped", "%#: a closed command list was dropped without submitting (%#)", getBackendName(), pReason );
    }

    bool IRHIDevice::queryNativeHandles( RHIBackend expectedBackend, RHINativeHandles& inoutHandles ) const
    {
        // 핸들의 뜻은 백엔드마다 다르다 — 호출처가 캐스트할 백엔드가 아니면 한 칸도 쓰지 않는다.
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native handle query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return false;
        }

        // 판 번호와 크기는 부르는 모듈이 컴파일될 때의 값이다. Engine 의 값과 다르면 두 쪽이 다른 구조체를 보고 있으므로 한 칸도 쓰지 않는다.
        const bool bSameLayout = ( inoutHandles._version == kRHINativeHandlesVersion ) && ( inoutHandles._byteSize == sizeof( RHINativeHandles ) );
        if ( bSameLayout == false )
        {
            SW_LOG_ERROR_ID( "RHI.NativeHandlesLayoutMismatch", "Native handle query rejected: the caller was built with RHINativeHandles v%# (%# bytes), the engine with v%# (%# bytes) - rebuild that module",
                             inoutHandles._version, inoutHandles._byteSize, kRHINativeHandlesVersion, static_cast<uint32>( sizeof( RHINativeHandles ) ) );
            return false;
        }

        RHINativeHandles handles{};
        handles._backend = getBackendType();
        if ( queryNativeHandlesInternal( handles ) == false )
            return false;
        inoutHandles = handles;
        return true;
    }

    void* IRHIDevice::tryGetNativeTexturePointer( RHIBackend expectedBackend, RHITextureHandle texture ) const
    {
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native texture query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return nullptr;
        }
        return getNativeTexturePointer( texture );
    }

    bool IRHIDevice::queryNativeHandlesInternal( RHINativeHandles& outHandles ) const
    {
        outHandles._pDevice        = getNativeDevice();
        outHandles._pGraphicsQueue = getNativeCommandQueue();
        return outHandles._pDevice != nullptr;
    }

    bool IRHIDevice::withNativeContext( RHIBackend expectedBackend, const RHINativeContextVisitor& visitor ) const
    {
        SW_ASSERT( visitor.isBound() );
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native context query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return false;
        }
        withNativeContextInternal( visitor );
        return true;
    }

    void IRHIDevice::withNativeContextInternal( const RHINativeContextVisitor& visitor ) const
    {
        visitor( getNativeContext() );
    }

    void IRHIDevice::refreshGPUMemoryBudget()
    {
        RHIMemoryBudget budget{};
        if ( queryGPUMemoryBudgetInternal( budget ) == false )
            budget = RHIMemoryBudget{};
        _memoryTracker->setDriverBudget( budget );
    }

    optional<vector<RHIMemoryHeapStats>> IRHIDevice::queryGPUMemoryHeaps() const
    {
        return nullopt;
    }

    void IRHIDevice::setRenderThreadFlush( RenderThreadFlushFunction pfnFlush, void* pContext, thread::id renderThreadID )
    {
        if ( pfnFlush != nullptr )
            _renderThreadLink.attach( pfnFlush, pContext, renderThreadID );
        else
            _renderThreadLink.detach();
        // 렌더 스레드 역할의 소유자도 여기서 정한다(Debug 가 역할 진입에서 스레드를 확인한다). 풀면 빈 id 라 확인하지 않는다(종료 · 인라인 실행).
        const thread::id roleOwner = pfnFlush != nullptr ? renderThreadID : thread::id{};
        _renderThread.attachToThread( roleOwner );
        onRenderThreadRoleChanged( roleOwner );
        // 렌더 스레드가 서거나 풀리는 자리다 — 든 프레임이 없으니 미룬 것을 내리고 셈을 맞춘다.
        _pDeferredHandleQueue->recordAllFramesRetired();
        flushDeferredHandleReleases();
    }

    void IRHIDevice::releaseHandle( RHIBufferHandle buffer )
    {
        releaseHandleInternal( RHIHandleType::Buffer, buffer.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHITextureHandle texture )
    {
        releaseHandleInternal( RHIHandleType::Texture, texture.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHIPipelineStateHandle pso )
    {
        releaseHandleInternal( RHIHandleType::PipelineState, pso.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHITransientHeapHandle heap )
    {
        releaseHandleInternal( RHIHandleType::TransientHeap, heap.getPacked() );
    }

    void IRHIDevice::releaseBindlessIndex( RHITextureSRVIndex index )
    {
        releaseHandleInternal( RHIHandleType::BindlessTexture, index );
    }

    void IRHIDevice::releaseBindlessIndex( RHIBufferSRVIndex index )
    {
        releaseHandleInternal( RHIHandleType::BindlessResource, index );
    }

    void IRHIDevice::releaseBindlessIndex( RHIUnorderedAccessIndex index )
    {
        releaseHandleInternal( RHIHandleType::BindlessUAV, index );
    }

    void IRHIDevice::releaseHandleInternal( RHIHandleType type, uint64 packed )
    {
        const bool bBindless = type == RHIHandleType::BindlessResource || type == RHIHandleType::BindlessTexture || type == RHIHandleType::BindlessUAV;
        if ( packed == 0 && bBindless == false )
            return;
        const ScopedRHIDeviceMemoryTag memoryScope{};                                        // 미룬 해제 줄 · 해제 큐 · 백엔드의 빈 번호 목록은 놓는 쪽(에셋 언로드)의 것이 아니다
        const bool                     bRenderThreadRunning = _renderThreadLink.isRunning(); // 스레드 id 보다 먼저 읽는다(`RenderThreadLink`)
        if ( _renderThreadLink.isCurrentThread() == false && _pDeferredHandleQueue->tryDefer( DeferredHandleQueue::Entry{ packed, type }, bRenderThreadRunning ) )
            return;
        if ( type == RHIHandleType::BindlessTexture )
            activateReservedBindlessTextures(); // 예약만 하고 아직 살리지 않은 번호일 수 있다 — 살려야 해제가 그 칸을 놓는다
        releaseNow( type, packed );
    }

    void IRHIDevice::flushDeferredHandleReleases()
    {
        releaseRetiredHandles( std::numeric_limits<uint64>::max() );
    }

    void IRHIDevice::notifyRenderFrameQueued()
    {
        _pDeferredHandleQueue->recordFrameQueued();
    }

    void IRHIDevice::notifyRenderFrameRetired()
    {
        releaseRetiredHandles( _pDeferredHandleQueue->recordFrameRetired() );
    }

    void IRHIDevice::releaseRetiredHandles( uint64 retiredFrameCount )
    {
        vector<DeferredHandleQueue::Entry> listDue;
        _pDeferredHandleQueue->takeRetired( retiredFrameCount, listDue );
        if ( listDue.empty() == false )
            activateReservedBindlessTextures(); // 예약한 번호를 먼저 살린다 — 해제할 번호가 아직 살지 않았으면 놓지 못한다
        for ( const DeferredHandleQueue::Entry& entry : listDue )
        {
            releaseNow( entry._type, entry._handle );
        }
    }

    IRHIDevice::~IRHIDevice()
    {
        // shutdown 을 거치지 않고 사라지는 디바이스(초기화 실패 경로 등)를 위한 안전망이다. 이 시점에는 백엔드 자원이
        // 이미 없으므로 돌려줄 수 없다. 든 쪽이 핸들만 잊게 한다. 정상 경로는 아래 shutdown() 이다.
        RHIRenderResource::clearAllForDevice( this );
    }

    IRHIDevice::IRHIDevice( uint32 deviceGeneration )
        : _frameFenceRing{}
        , _transferSerials{ deviceGeneration }
        , _pSurface{ nullptr }
        , _gpuMessageUAV{}
        , _renderThreadLink{}
        , _backBufferExtent{}
        , _bVSync{ SW_FALSE }
        , _bImmediateSubmit{ SW_FALSE }
        , _bSoftwareAdapter{ SW_FALSE }
        , _bShutDown{ SW_FALSE }
        , _bGPUBreadcrumbs{ SW_FALSE }
        , _bResourceFrontBound{ SW_FALSE }
        , _passRecordingThreadID{ thread::id{} }
        , _bParallelRecording{ false }
        , _initResult{ RHIInitResult::NotStarted }
        , _memoryTracker{ make_unique<RHIMemoryTracker>() }
        , _releaseQueue{ *_memoryTracker }
        , _transferReleaseQueue{}
        , _pConstantBufferPagePool{ make_unique<ConstantBufferPagePool>( _frameFenceRing ) }
        , _pContractValidator{ make_unique<RHIContractValidator>() }
        , _initPhaseTimings{}
        , _drawDiagnostics{ *this }
        , _pDeferredHandleQueue{ make_unique<DeferredHandleQueue>() }
        , _pBindlessReservationQueue{ make_unique<BindlessReservationQueue>() }
        , _spareListTaskGroup{}
    {
    }

    bool IRHIDevice::initialize()
    {
        // 백엔드가 이유를 좁히지 않고 물러나면 결함일 수 있는 실패다. 환경 탓이면 백엔드가 initializeInternal 안에서 고쳐 적는다.
        _initResult = RHIInitResult::Failed;
        _bShutDown  = SW_FALSE;
        if ( _pSurface == nullptr )
            return false;

        // 정책 값은 EngineConfig 의 `_rhi` 하나다 — 장치를 만들 때 한 번 읽는 기동 값이라 실행 중에 바꾸는 개발 변수로 두지 않는다.
        const RHISettings& rhiConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._rhi;
        // 대기가 한 번도 없던 프로세스에서도 감시가 0 을 읽게 잠금 대기 구간 이름을 먼저 둔다(같은 이름이면 같은 슬롯이다. 배포는 재지 않아 이름만 남는다).
        engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerScope( kBindlessLockWaitScope );

        // 요청 포맷은 모든 열거자를 나열한 switch 로 고른다. 범위 밖 값은 기본 포맷으로 대신하지 않고 멈춘다.
        RHIFormat requestedFormat = RHIFormat::Unknown;
        switch ( rhiConfig._backBufferFormat )
        {
            case RHIBackBufferFormat::RGBA8:
            {
                requestedFormat = constant::render::kBackBufferFormat;
                break;
            }
            case RHIBackBufferFormat::BGRA8:
            {
                requestedFormat = RHIFormat::B8G8R8A8_UNORM;
                break;
            }
        }
        if ( requestedFormat == RHIFormat::Unknown )
        {
            SW_LOG_ERROR_ID( "RHI.BackBufferFormatUnknown", "EngineConfig _rhi._backBufferFormat has no back buffer format for the value %# (RGBA8 or BGRA8)",
                             static_cast<uint32>( rhiConfig._backBufferFormat ) );
            return false;
        }

        if ( rhiConfig._gpuWaitTimeout <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "RHI.GPUWaitTimeoutMissing", "EngineConfig _rhi._gpuWaitTimeout must be > 0 - the device does not start" );
            return false;
        }
        _gpuWaitTimeout = rhiConfig._gpuWaitTimeout;

        RHIDeviceDesc     deviceDesc{};
        RHISwapChainDesc& swapChainDesc = deviceDesc._swapChain;
        swapChainDesc._pWindowHandle    = _pSurface->getSurfaceHandle();
        swapChainDesc._pWindowDisplay   = _pSurface->findSurfaceDisplay();
        swapChainDesc._surfaceType      = _pSurface->getSurfaceType();
        swapChainDesc._extent           = _pSurface->getSurfaceExtent();
        _backBufferExtent               = swapChainDesc._extent;
        swapChainDesc._sdrFormat        = requestedFormat;
        swapChainDesc._bVSync           = _bVSync;
        // 0 은 그대로 넘긴다 — 쓰는 백엔드가 오류로 거절한다(기본값으로 바꿔 주지 않는다).
        deviceDesc._stagingRingBytes           = static_cast<uint64>( rhiConfig._stagingRingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._readbackRingBytes          = static_cast<uint64>( rhiConfig._readbackRingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._directUploadMaxBytes       = static_cast<uint64>( rhiConfig._directUploadMaxKilobytes ) * constant::memory::kBytesPerKilobyte;
        deviceDesc._stagingDedicatedMaxBytes   = static_cast<uint64>( rhiConfig._stagingSingleMaxMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._uploadStagingBytes         = static_cast<uint64>( rhiConfig._uploadStagingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._uploadStagingIdleFrames    = rhiConfig._uploadStagingIdleFrames;
        deviceDesc._pipelineCacheSaveInterval  = rhiConfig._pipelineCacheSaveInterval;
        deviceDesc._bGPUBasedValidation        = rhiConfig._bGPUBasedValidation;
        deviceDesc._bSynchronizationValidation = rhiConfig._bSynchronizationValidation;
        {
            // 검증 층 · DRED · GPU 브레드크럼은 장치를 만들기 전에만 걸 수 있어 여기서 한 번 정한다(설정 기본값, 시작 인자가 이긴다 — `RHIDiagnosticSwitches::resolve`).
            const CommandLine*                    pCommandLine = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? &engine::EngineScopeUtil::getSubsystem<CommandLine>() : nullptr;
            const expected<RHIDiagnosticSwitches> switches     = RHIDiagnosticSwitches::resolve( rhiConfig, pCommandLine, kCurrentRHIDiagnosticBuild );
            if ( switches.has_value() == false )
            {
                SW_LOG_ERROR_ID( "RHI.DiagnosticSwitchNotSet", "%# - add it to Config/Engine/EngineConfig.json", switches.error() );
                return false;
            }
            deviceDesc._bValidationLayer = switches->_bValidationLayer;
            deviceDesc._bDRED            = switches->_bDRED;
            _bGPUBreadcrumbs             = switches->_bGPUBreadcrumbs ? SW_TRUE : SW_FALSE;
            // 패스 표 쪽(`GPUBreadcrumbs::beginPass`)도 같은 기동 값을 본다. 서비스 범위가 없는 실행은 표가 없어 표지를 남기지 않는다.
            if ( GPUBreadcrumbLogSubsystem* const pLog = engine::EngineScopeUtil::findSubsystem<GPUBreadcrumbLogSubsystem>() )
                pLog->setEnabledAtDeviceCreation( switches->_bGPUBreadcrumbs );
            SW_LOG_INFO_ID( "RHI.DiagnosticSwitches",
                            "Graphics API validation layer: %#, DRED: %#, GPU breadcrumbs: %# (EngineConfig _rhi._validationLayer · _dred · _gpuBreadcrumbs, -rhi-validation · -rhi-dred · -rhi-breadcrumbs)",
                            deviceDesc._bValidationLayer ? "on" : "off", deviceDesc._bDRED ? "on" : "off", _bGPUBreadcrumbs ? "on" : "off" );
        }
        {
            string softwareEnv;
            bool   bSoftwareEnv = false;
            // 환경 변수도 명령줄과 같은 켬/끔 토큰만 받는다. 알 수 없는 값은(빈 값 포함) 끔으로 읽지 않고 멈춘다.
            if ( Process::tryReadEnvironment( "SW_RHI_SOFTWARE_ADAPTER", softwareEnv ) && StringUtil::tryParseBool( softwareEnv.c_str(), bSoftwareEnv ) == false )
            {
                SW_LOG_ERROR_ID( "RHI.SWRHISOFTWAREADAPTER", "SW_RHI_SOFTWARE_ADAPTER=\"%#\" is not a boolean (use 1, 0, true, false, yes, no, on or off)", softwareEnv.c_str() );
                return false;
            }
            deviceDesc._bSoftwareAdapter    = rhiConfig._bSoftwareAdapter || bSoftwareEnv;
            deviceDesc._bPreferMinimumPower = rhiConfig._bPreferMinimumPower;
        }
        _bSoftwareAdapter = SW_FALSE;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            const CommandLine& commandLine = engine::EngineScopeUtil::getSubsystem<CommandLine>();
            bool               bCLIVSync{ false };
            if ( commandLine.tryGetArgument( CommandLineArgument::VSYNC, bCLIVSync ) )
                swapChainDesc._bVSync = bCLIVSync;
            // 시나리오 재생은 시간을 프레임마다 고정해 흘리므로 모니터 주사율에 묶을 까닭이 없다 — 지켜보는 실행도 기계가 내는 만큼 빨리 돈다(언리얼 `-benchmark` · 유니티 배치 실행과 같다).
            // `-vsync` 를 적으면 그 값이 이긴다. 녹화(`-scenario-record`)는 사람이 실시간으로 하므로 그대로다.
            else if ( commandLine.isArgumentProvided( DevOnlyArguments::kScenario ) )
                swapChainDesc._bVSync = false;
        }
        // 채택값을 디바이스에 되돌려 적는다. 프레젠트 경로(`RenderThread`)가 이것을 읽는다.
        _bVSync = swapChainDesc._bVSync;

        if ( rhiConfig._uploadMegabytesPerFrame == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.UploadBudgetMissing", "EngineConfig _rhi._uploadMegabytesPerFrame must be > 0 - the device does not start" );
            return false;
        }
        _uploadBudget.start( static_cast<uint64>( rhiConfig._uploadMegabytesPerFrame ) * constant::memory::kBytesPerMegabyte );

        _initPhaseTimings.begin();
        if ( initializeInternal( deviceDesc ) == false )
            return false;
        // 자원 공통 입구(버퍼 갱신 순서 · PSO)는 셰이더 형식 · 능력을 기동 때 한 번 받는다 — 백엔드 초기화가 끝나 런타임 능력(네이티브 bindless · 선택 스테이지)이 정해진 뒤다.
        bindResourceFront( getBackendType(), getCapabilities() );
        _initResult          = RHIInitResult::Succeeded;
        _sdrBackBufferFormat = getBackBufferFormat(); // 주 스왑체인은 SDR 로 선다 — UI 포맷의 첫 값
        // 기동 요약(`App.StartupPhasesHostScopeMs`)의 RHI 몫을 단계로 나눈 줄이다. 로그 중앙값을 시나리오 전체에서 모아 비교한다.
        SW_LOG_INFO_ID( "RHI.InitPhasesMs", "RHI %# init phases: %#", getBackendName(), _initPhaseTimings.describe().c_str() );
        if ( deviceDesc._bSoftwareAdapter )
        {
            // 요청대로 섰으면 알림이다(소프트웨어 렌더러 CI 묶음 `swrender` 가 일부러 켠다 — 호스트 스위트는 Warning 을 실패로 센다). 요청을 무시한 것만 경고다.
            if ( _bSoftwareAdapter )
                SW_LOG_INFO_ID( "RHI.RHIRunningSoftwareAdapter", "RHI %# is running on a software adapter (EngineConfig _rhi._bSoftwareAdapter) - timings are not representative", getBackendName() );
            else
                SW_LOG_WARNING_ID( "RHI.RHIIgnoredSoftwareAdapter", "RHI %# ignored the software adapter request (EngineConfig _rhi._bSoftwareAdapter) - it runs on the hardware adapter", getBackendName() );
        }
        // 요청과 채택이 다를 수 있다(Vulkan 서피스 협상). 백버퍼 PSO 는 채택값으로 만들어진다. 어느 쪽인지 로그로 남긴다.
        SW_LOG_INFO_ID( "RHI.BackBufferFormatRequested", "Back buffer format: requested %# -> adopted %# (getBackBufferFormat)",
                        static_cast<uint32>( swapChainDesc.getFormat() ), static_cast<uint32>( getBackBufferFormat() ) );
        return true;
    }

    void IRHIDevice::setVSync( bool bVSync )
    {
        if ( _bVSync == bVSync )
            return;
        _bVSync = bVSync;
        if ( _initResult == RHIInitResult::Succeeded ) // 기동 전에는 스왑체인이 없다 — `initialize` 가 이 값으로 만든다
            applyVSyncInternal();
    }

    IRHISwapChain* IRHIDevice::createSwapChain( const RHISwapChainDesc& desc )
    {
        const ScopedRHIDeviceMemoryTag memoryScope{};   // 창 스왑체인은 백엔드가 든다 — 창을 연 쪽(에디터)의 태그로 세지 않는다
        flushRenderThread();                            // 만들기는 GPU 가 쓰는 자원을 놓지 않는다. 목록을 읽는 렌더 스레드만 비운다
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 렌더 스레드가 쉬는 동안 프레임 진행 상태(스왑체인 목록)를 이 스레드가 빌려 만진다(resize 와 같다)
        return attachSwapChain( buildAndReportSwapChain( makeWindowSwapChainDesc( desc ) ) );
    }

    unique_ptr<IRHISwapChain> IRHIDevice::buildSwapChain( const RHISwapChainDesc& desc )
    {
        SW_ASSERT( getCapabilities()._bThreadSafeSwapChainCreation != SW_FALSE );
        const ScopedRHIDeviceMemoryTag memoryScope{}; // `createSwapChain` 과 같다
        return buildAndReportSwapChain( desc );
    }

    unique_ptr<IRHISwapChain> IRHIDevice::buildAndReportSwapChain( const RHISwapChainDesc& desc )
    {
        unique_ptr<IRHISwapChain> pSwapChain = buildSwapChainInternal( desc );
        if ( pSwapChain == nullptr )
            SW_LOG_ERROR_ID( "RHI.SwapChainCreateFailed", "%# could not create a swap chain for window %# (%#x%#)", getBackendName(), desc._pWindowHandle, desc._extent._width, desc._extent._height );
        return pSwapChain;
    }

    IRHISwapChain* IRHIDevice::attachSwapChain( unique_ptr<IRHISwapChain> pSwapChain )
    {
        const ScopedRHIDeviceMemoryTag memoryScope{};
        return pSwapChain != nullptr ? attachSwapChainInternal( std::move( pSwapChain ) ) : nullptr;
    }

    RHISwapChainDesc IRHIDevice::makeWindowSwapChainDesc( const RHISwapChainDesc& desc ) const
    {
        // 다른 창(에디터 도구 창)은 주 창이 HDR 이어도 SDR 이다 — 그 창의 UI PSO 는 SDR 포맷 하나다.
        RHISwapChainDesc windowDesc = desc;
        windowDesc._sdrFormat       = getUITargetFormat();
        windowDesc._colorSpace      = RHIColorSpace::SRGBNonLinear;
        windowDesc._bVSync          = isVSyncEnabled();
        return windowDesc;
    }

    void IRHIDevice::resizeSwapChain( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        const bool bUnchanged = extent.isEmpty() || extent == swapChain.getLogicalExtent();
        if ( bUnchanged )
            return;
        const ScopedRHIDeviceMemoryTag memoryScope{}; // 다시 만든 이미지 뷰 목록도 백엔드의 것이다(`createSwapChain`)
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        resizeSwapChainInternal( swapChain, extent );
    }

    void IRHIDevice::destroySwapChain( IRHISwapChain* pSwapChain )
    {
        if ( pSwapChain == nullptr )
            return;
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        destroySwapChainInternal( *pSwapChain );
    }

    bool IRHIDevice::setBackBufferColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata )
    {
        // 같은 색 공간이면 스왑체인을 다시 만들지 않는다 — HDR10 은 마스터링 값(최대 휘도 · 종이 흰색)만 다시 알린다(GPU 를 비울 까닭이 없다).
        if ( colorSpace == getBackBufferColorSpace() )
        {
            if ( colorSpace != RHIColorSpace::HDR10ST2084 )
                return true;
            ScopedThreadRoleBorrow metadataBorrow{ _renderThread };
            if ( setDisplayMetadataInternal( metadata ) )
                return true;
            SW_LOG_ERROR_ID( "RHI.DisplayMetadataFailed", "%# could not report the HDR10 mastering values - the previous values stay", getBackendName() );
            return false;
        }
        if ( ( getCapabilities()._displayOutputSupport & RHICapabilities::makeColorSpaceBit( colorSpace ) ) == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.ColorSpaceUnsupported", "%# cannot present color space %# on this monitor - resolve the display output against the capabilities first",
                             getBackendName(), EnumNameCache::getEnumName( colorSpace ) );
            return false;
        }
        waitIdle( RHIWaitIdleReason::DisplayOutput );
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 렌더 스레드가 쉬는 동안 백버퍼 · 프레임 진행 상태를 이 스레드가 빌려 만진다(resize 와 같다)
        // SDR 을 떠나기 전에 UI 포맷(지금 채택한 SDR 백버퍼 포맷)을 적는다 — HDR 인 동안 UI PSO · UI RT 가 이 값으로 그린다.
        if ( getBackBufferColorSpace() == RHIColorSpace::SRGBNonLinear )
            _sdrBackBufferFormat = getBackBufferFormat();
        if ( setBackBufferColorSpaceInternal( colorSpace, metadata ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.ColorSpaceChangeFailed", "%# could not switch the back buffer to %# - it stays %#", getBackendName(), EnumNameCache::getEnumName( colorSpace ),
                             EnumNameCache::getEnumName( getBackBufferColorSpace() ) );
            return false;
        }
        SW_LOG_INFO_ID( "RHI.BackBufferColorSpace", "Back buffer color space: %# (format %#)", EnumNameCache::getEnumName( getBackBufferColorSpace() ), EnumNameCache::getEnumName( getBackBufferFormat() ) );
        return true;
    }

    bool IRHIDevice::setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& /*metadata*/ )
    {
        return colorSpace == RHIColorSpace::SRGBNonLinear;
    }

    void IRHIDevice::resize( RHILogicalExtent extent )
    {
        // 백엔드가 이 크기를 읽어 이미지 크기를 구하므로 먼저 적고, 못 바꿨으면 옛 크기로 되돌려 렌더러가 버퍼와 다른 크기로 그리지 않게 한다.
        const RHILogicalExtent previous = _backBufferExtent;
        _backBufferExtent               = extent;
        if ( resizeInternal( extent ) == false )
            _backBufferExtent = previous;
    }

    void IRHIDevice::setForcedSurfaceTransform( RHISurfaceTransform transform )
    {
        if ( transform == _forcedSurfaceTransformRequest )
            return;
        _forcedSurfaceTransformRequest = transform;
        // HDR 출력도 받는다. 그때 화면에 쓰는 마지막 그리기는 `FrameDisplayEncode` 의 인코딩이고, 그것이 같은 회전 판정(`getTargetTransform`)으로 돌린다.
        // 받지 않는 백엔드는 알림만 남긴다 — 같은 시나리오가 다섯 백엔드에서 돌고, 돌리지 않은 그림도 같은 사진이어야 한다.
        const bool bAccepted = supportsForcedSurfaceTransform();
        if ( bAccepted == false && transform != RHISurfaceTransform::Identity )
        {
            SW_LOG_INFO_ID( "RHI.ForcedSurfaceTransformUnsupported", "%# does not take the forced screen rotation %# (DX11 / DX12 / OpenGL only) - it stays unrotated",
                            getBackendName(), EnumNameCache::getEnumName( transform ) );
            transform = RHISurfaceTransform::Identity;
        }
        if ( transform == _forcedSurfaceTransform )
            return;
        const RHISurfaceTransform previous = _forcedSurfaceTransform;
        _forcedSurfaceTransform            = transform;
        // 이미지 크기는 백엔드가 `getSurfaceRotation().getPhysicalExtent()` 로 다시 구한다. 못 돌렸으면 회전을 되돌려 버퍼와 짝을 맞춘다.
        if ( resizeInternal( _backBufferExtent ) == false )
            _forcedSurfaceTransform = previous;
        SW_LOG_INFO_ID( "RHI.ForcedSurfaceTransform", "Forced screen rotation: %# (swap chain image %#x%#)", EnumNameCache::getEnumName( _forcedSurfaceTransform ), getSurfaceRotation().getPhysicalExtent()._width,
                        getSurfaceRotation().getPhysicalExtent()._height );
    }

    void IRHIDevice::reportResourceCounts() const
    {
        // 할당 수 지표(감사 R-4 측정 — 머티리얼 인스턴스 5000 씬의 전후 비교). 카운터는 프레임 합이라 프레임에 한 번 내면 그 프레임의 값이다.
        const RHIMemoryTypeStats buffers = _memoryTracker->getStats( RHIMemoryType::Buffer );
        SW_PROFILE_COUNT( "RT.RHI.liveBuffers", buffers._liveCount + buffers._unknownSizeCount ); // DX12 는 버퍼마다 커밋 자원 하나다
        SW_PROFILE_COUNT( "RT.RHI.constantBufferPages", _pConstantBufferPagePool->getOpenPageCount() );
        const auto collectOccupancy = [this]
        {
            RHIBindlessSpaceOccupancy occupancy{};
            collectBindlessOccupancy( occupancy );
            return occupancy;
        };
        SW_DEV_CALL( _rhiUsage, onFrameBindlessOccupancy( collectOccupancy() ) ); // 등록표를 잠그고 세므로 받는 구현이 있을 때만 모은다
    }

    void IRHIDevice::refillSpareCommandLists()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false || isDeviceLost() )
            return;
        TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
        if ( taskManager.isTaskGroupComplete( _spareListTaskGroup ) == false )
            return; // 앞서 맡긴 몫을 아직 만든다 — 끝난 뒤의 프레임이 다시 센다
        const uint32 threadCount  = 1u + taskManager.getWorkerCount();
        const uint32 missingCount = countMissingSpareCommandListsInternal( threadCount * constant::render::kMaxFrameCountInFlight );
        if ( missingCount == 0 )
            return;
        (void)taskManager.launchBackground( _spareListTaskGroup, "RHISpareCommandLists", SW_DELEGATE_LAMBDA( TaskDelegate, [this, missingCount]()
        {
            const ScopedRHIDeviceMemoryTag memoryScope{};
            createSpareCommandListsInternal( missingCount );
        } ) );
    }

    void IRHIDevice::shutdown()
    {
        // 여유 리스트를 만드는 워커는 장치와 풀을 쓴다 — 어느 단계보다 먼저 끝낸다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _spareListTaskGroup, "IRHIDevice::shutdown" );
        // 순서가 계약이다(헤더 참고). 백엔드는 이 순서를 다시 적지 않고 단계 훅만 채운다.
        // 끝난 종료 뒤(백엔드 소멸자가 다시 부른다)에 쌓인 해제는 이번 2 단계가 불러 주지만, 네이티브 자원은 이미 4 단계에서 사라졌다.
        if ( _bShutDown )
        {
            SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# GPU releases were queued after %# shut down - they run against destroyed native objects",
                           getPendingReleaseCount(), getBackendName() );
        }
        // 1 은 자원을 내리기 전에 알린다 — 언리얼 FRenderResource::ReleaseRHI 자리. 든 쪽이 해제 큐에 넘긴 자원은 2 가 GPU 를 기다린 뒤 비운다.
        RHIRenderResource::releaseAllForDevice( this );
        _pConstantBufferPagePool->releaseAllPages( *this ); // 구간을 든 쪽이 모두 놓은 뒤 — 남은 페이지는 없어야 하지만 새지 않게 돌려준다
        flushDeferredHandleReleases();
        logShutdownPhase( "resourceOwners" );
        waitForGPUIdleAtShutdown();
        SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# kept %# GPU releases after waiting for the GPU", getBackendName(), getPendingReleaseCount() );
        detachCommandRecordingInternal();
        logShutdownPhase( "commandRecording" );
        shutdownInternal();
        logShutdownPhase( "nativeDevice" );
        // 3 · 4 단계가 넣은 해제는 부를 단계가 남지 않았다 — 네이티브 디바이스가 사라진 뒤 해제 큐의 소멸자에서 불린다.
        SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# queued %# GPU releases while shutting down - release them before the native device goes",
                       getBackendName(), getPendingReleaseCount() );
        _bShutDown = SW_TRUE;
    }

    RHICompiledGraphicsStages::RHICompiledGraphicsStages() noexcept
        : _vertex{}
        , _pixel{}
        , _geometry{}
        , _hull{}
        , _domain{}
        , _desc{}
        , _renderTargetCount{ 1 }
        , _consumedAttributeMask{ 0 }
        , _vertexSlotMask{ 0 }
    {
    }

    bool IRHIDevice::isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller )
    {
        const bool bOtherType = EnumUtil::hasAnyFlag( desc._usage, RHIBufferUsage::Vertex | RHIBufferUsage::Index | RHIBufferUsage::Constant );
        if ( bOtherType )
        {
            SW_LOG_ERROR_ID( "RHI.BufferDescOtherType", "%#: vertex, index and constant buffers have their own buffer types (RHIBufferDesc::_type, usage %#)", pCaller, static_cast<uint32>( desc._usage ) );
            return false;
        }
        // 간접 인자 버퍼는 모든 백엔드에서 원시 버퍼 하나의 꼴이다. D3D11 은 DRAWINDIRECT_ARGS 버퍼에 BUFFER_STRUCTURED 를 줄 수 없고 ALLOW_RAW_VIEWS 는 준다
        // (learn.microsoft.com "Raw Views of Buffers"). 구조 꼴을 받으면 백엔드마다 셰이더 선언이 갈린다.
        const bool bIndirectArgs = EnumUtil::hasFlag( desc._usage, RHIBufferUsage::IndirectArgs );
        const bool bRaw          = EnumUtil::hasFlag( desc._usage, RHIBufferUsage::Raw );
        if ( bIndirectArgs && bRaw == false )
        {
            SW_LOG_ERROR_ID( "RHI.BufferDescIndirectNotRaw", "%#: an indirect argument buffer must be a raw buffer (usage %#)", pCaller, static_cast<uint32>( desc._usage ) );
            return false;
        }
        // 원시 버퍼는 어느 용도든 같은 생성 길이다(D3D11 은 ALLOW_RAW_VIEWS 와 BUFFER_STRUCTURED 를 함께 주지 못한다). RAW 뷰는 32 비트 단어로 짚어 크기가 4 의 배수여야 한다.
        const bool bNotRawShape = EnumUtil::hasFlag( desc._usage, RHIBufferUsage::Structured ) || desc._sizeBytes % 4u != 0;
        if ( bRaw && bNotRawShape )
        {
            SW_LOG_ERROR_ID( "RHI.BufferDescRawShape", "%#: a raw buffer cannot also be structured and needs a size in whole 32-bit words (usage %#, %# bytes)", pCaller,
                             static_cast<uint32>( desc._usage ), desc._sizeBytes );
            return false;
        }
        const bool bSized = desc._elementSize != 0 && desc._elementCount != 0 && static_cast<uint64>( desc._elementSize ) * desc._elementCount == desc._sizeBytes;
        if ( bSized == false )
        {
            SW_LOG_ERROR_ID( "RHI.BufferDescSize", "%#: the buffer desc needs element size and count and size bytes = size x count (%# x %# != %#)", pCaller, desc._elementSize, desc._elementCount,
                             desc._sizeBytes );
            return false;
        }
        return true;
    }

    RHIBufferHandle IRHIDevice::uploadInitialContent( RHIBufferHandle buffer, const RHIBufferDesc& desc )
    {
        recordBufferType( buffer, RHIBufferType::Structured );
        if ( buffer == nullptr || desc._pInitialData == nullptr )
            return buffer;
        return releaseIfUploadFailed( buffer, updateBuffer( buffer, desc._pInitialData, desc._sizeBytes ) == RHISubmitResult::Accepted, desc._sizeBytes, "createBuffer" );
    }

    RHIBufferHandle IRHIDevice::releaseIfUploadFailed( RHIBufferHandle buffer, bool bUploaded, uint32 sizeBytes, const utf8* pCaller )
    {
        if ( bUploaded )
            return buffer;
        SW_LOG_ERROR_ID( "RHI.BufferInitialContentFailed", "%#: could not upload the initial %# bytes of buffer %#; the buffer is released and creation fails", pCaller, sizeBytes,
                         buffer.getPacked() );
        releaseHandle( buffer );
        return RHIBufferHandle{ 0 };
    }

    RHIBufferHandle IRHIDevice::trackCreated( RHIBufferHandle buffer, RHIBufferType type )
    {
        recordBufferType( buffer, type );
        if ( buffer != nullptr && _bResourceFrontBound != SW_FALSE )
            getMemoryTracker().recordAllocation( RHIMemoryKey::makeBuffer( buffer ), RHIMemoryType::Buffer, findAllocationBytesNative( buffer ) );
        return buffer;
    }

    uint64 IRHIDevice::findAllocationBytesNative( RHIBufferHandle buffer ) const
    {
        return findBufferAccessBytesNative( buffer ); // 모르는 핸들의 0 은 `kRHIMemoryUnknownBytes` 와 같다
    }

    uint64 IRHIDevice::findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& desc ) const
    {
        return RHIMemoryTracker::computeTextureLogicalBytes( desc );
    }

    RHITextureHandle IRHIDevice::trackCreated( RHITextureHandle texture, const RHITextureDesc& desc )
    {
        if ( texture != nullptr && _bResourceFrontBound != SW_FALSE )
            getMemoryTracker().recordTexture( texture, desc, findAllocationBytesNative( texture, desc ) );
        return texture;
    }

    const RHIDeviceLimits& IRHIDevice::getDeviceLimits() const
    {
        static constexpr RHIDeviceLimits kFloor{};
        return _bResourceFrontBound != SW_FALSE ? _startupCapabilities._limits : kFloor;
    }

    RHIBufferHandle IRHIDevice::createBuffer( const RHIResourceCreateKey&, const RHIBufferDesc& desc )
    {
        // 입구는 하나이고 종류마다 검사가 갈린다(언리얼 `RHICreateBuffer( FRHIBufferCreateDesc )` 자리). 백엔드 생성도 가상 하나(`createBufferNative`)다.
        using Internal         = IRHIDeviceInternal;
        const uint32 sizeBytes = desc._sizeBytes;
        switch ( desc._type )
        {
            case RHIBufferType::Constant:
            {
                // 페이지(`ConstantPage`)는 구간만 묶으니 한도는 구간 등록이 본다. 이 버퍼는 통째로 묶는다.
                const bool bValid = Internal::isValidConstantRing( sizeBytes, "createBuffer(Constant)" ) &&
                                    Internal::isWithinLimit( sizeBytes, getDeviceLimits()._maxConstantBufferBytes, "_maxConstantBufferBytes", "createBuffer(Constant)" );
                return bValid ? trackCreated( createBufferNative( desc ), RHIBufferType::Constant ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferType::ConstantPage:
            {
                return Internal::isValidConstantRing( sizeBytes, "createBuffer(ConstantPage)" ) ? trackCreated( createBufferNative( desc ), RHIBufferType::Constant ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferType::Structured:
            {
                const bool bValid = isValidBufferDesc( desc, "createBuffer" ) &&
                                    Internal::isWithinLimit( sizeBytes, getDeviceLimits()._maxStorageBufferBytes, "_maxStorageBufferBytes", "createBuffer" );
                return bValid ? recordContent( trackCreated( createBufferNative( desc ), RHIBufferType::Structured ), desc._pInitialData ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferType::Vertex:
            case RHIBufferType::Index:
            {
                const utf8* const pCaller = desc._type == RHIBufferType::Vertex ? "createBuffer(Vertex)" : "createBuffer(Index)";
                if ( Internal::isValidContent( desc._pInitialData, sizeBytes, pCaller ) == false )
                    return RHIBufferHandle{ 0 };
                const RHIBufferHandle buffer = Internal::createWithAlignedContent( desc._pInitialData, sizeBytes, pCaller, [this, &desc]( const void* pContent, uint32 contentBytes )
                { return createBufferNative( Internal::withContent( desc, pContent, contentBytes ) ); } );
                return recordContent( trackCreated( buffer, desc._type ), desc._pInitialData );
            }
            case RHIBufferType::GPUVertex:
            case RHIBufferType::GPUIndex:
            {
                const utf8* const pCaller = desc._type == RHIBufferType::GPUVertex ? "createBuffer(GPUVertex)" : "createBuffer(GPUIndex)";
                if ( Internal::isValidBytes( sizeBytes, pCaller ) == false )
                    return RHIBufferHandle{ 0 };
                const uint32 alignedBytes = Internal::alignBufferBytes( sizeBytes, pCaller );
                return alignedBytes != 0 ? trackCreated( createBufferNative( Internal::withContent( desc, nullptr, alignedBytes ) ), desc._type ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferType::Readback:
            {
                if ( Internal::isValidElements( desc._elementSize, desc._elementCount, "createBuffer(Readback)" ) == false )
                    return RHIBufferHandle{ 0 };
                // 백엔드는 원소 곱을 다시 하지 않고 검사한 `_sizeBytes` 만 읽는다(백엔드마다 uint32 · uint64 로 갈려 곱하면 넘침 검사가 한 곳에 모이지 않는다).
                const uint32 readbackBytes = desc._elementSize * desc._elementCount;
                return trackCreated( createBufferNative( Internal::withContent( desc, nullptr, readbackBytes ) ), RHIBufferType::Readback );
            }
        }
        SW_LOG_ERROR_ID( "RHI.BufferDescUnknownType", "createBuffer: unknown buffer type %#", static_cast<uint32>( desc._type ) );
        return RHIBufferHandle{ 0 };
    }

    bool IRHIDevice::validateBufferType( RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pCaller ) const
    {
        constexpr uint32 kUnknownType = 0xFF;
        RHIBufferType    type         = RHIBufferType::Constant;
        const bool       bKnown       = _bufferTypeTable.tryGet( buffer, type );
        if ( bKnown && allowed.contains( type ) )
            return true;
        SW_LOG_ERROR_ID( "RHI.BufferTypeRejected", "%#: buffer %# (type %#, %# = unknown or released) is not a type this call takes; skipped", pCaller, buffer.getPacked(),
                         bKnown ? static_cast<uint32>( type ) : kUnknownType, kUnknownType );
        return false;
    }

    bool IRHIDevice::BufferTypeTable::tryGet( RHIBufferHandle buffer, RHIBufferType& outType ) const
    {
        const SlotHandle            slot   = buffer.getSlot();
        const atomic<uint64>* const pEntry = _listEntry.find( slot.index() );
        if ( pEntry == nullptr )
            return false;
        const uint64 entry = pEntry->load( std::memory_order_acquire );
        if ( isEntryOf( entry, slot.generation() ) == false )
            return false;
        outType = static_cast<RHIBufferType>( ( entry & kTypeMask ) - 1u );
        return true;
    }

    uint32 IRHIDevice::findConstantPageBytes( RHIBufferHandle buffer ) const
    {
        RHIBufferType type = RHIBufferType::Structured;
        if ( _bufferTypeTable.tryGet( buffer, type ) == false || type != RHIBufferType::Constant )
            return 0;
        return static_cast<uint32>( findBufferAccessBytesNative( buffer ) ); // 상수 버퍼는 32 비트 크기로 만든다(createBuffer(Constant))
    }

    void IRHIDevice::recordBufferType( RHIBufferHandle buffer, RHIBufferType type )
    {
        _bufferTypeTable.record( buffer, type );
    }

    void IRHIDevice::BufferTypeTable::record( RHIBufferHandle buffer, RHIBufferType type )
    {
        if ( buffer == nullptr )
            return;
        const SlotHandle slot   = buffer.getSlot();
        atomic<uint64>*  pEntry = _listEntry.getOrCreate( slot.index() );
        if ( pEntry == nullptr )
        {
            // 백엔드 핸들 표와 같은 칸 수(`PagedArray` 기본)라 표가 낸 핸들은 늘 들어간다. 못 담으면 그 버퍼는 종류를 모르는 핸들로 거절된다.
            SW_LOG_ERROR_ID( "RHI.BufferTypeTableFull", "recordBufferType: slot %# of buffer %# is outside the type table - the buffer is rejected by every type check", slot.index(), buffer.getPacked() );
            return;
        }
        pEntry->store( makeEntry( slot.generation(), type ), std::memory_order_release );
    }

    void IRHIDevice::BufferTypeTable::remove( RHIBufferHandle buffer )
    {
        const SlotHandle slot   = buffer.getSlot();
        atomic<uint64>*  pEntry = _listEntry.find( slot.index() );
        if ( pEntry == nullptr )
            return;
        // 같은 핸들을 두 번 놓아도 그사이 칸을 다시 쓴 새 핸들의 칸은 지우지 않는다(세대가 맞을 때만 비운다).
        uint64 expected = pEntry->load( std::memory_order_acquire );
        if ( isEntryOf( expected, slot.generation() ) )
            (void)pEntry->compare_exchange_strong( expected, uint64{ 0 }, std::memory_order_acq_rel, std::memory_order_acquire );
    }

    bool IRHIDevice::readReadbackBuffer( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination )
    {
        if ( pDestination == nullptr || sizeBytes == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.ReadbackDestinationMissing", "readReadbackBuffer: buffer %# needs a destination and a size (%# bytes)", readback.getPacked(), sizeBytes );
            return false;
        }
        // 종류 · 크기는 백엔드마다 따로 보지 않고 여기서 본다.
        if ( validateBufferType( readback, { RHIBufferType::Readback }, "readReadbackBuffer" ) == false )
            return false;
        const uint64 bufferBytes = findBufferAccessBytesNative( readback );
        if ( sizeBytes > bufferBytes )
        {
            SW_LOG_ERROR_ID( "RHI.ReadbackPastEnd", "readReadbackBuffer: %# bytes is past the end of the %#-byte buffer %# (0 bytes: released handle)", sizeBytes, bufferBytes, readback.getPacked() );
            return false;
        }
        return readReadbackBufferNative( readback, sizeBytes, pDestination );
    }

    bool IRHIDevice::validateTextureDesc( const RHITextureDesc& desc, const utf8* pCaller ) const
    {
        if ( desc.isShapeValid() == false )
        {
            SW_LOG_ERROR_ID( "RHI.TextureShapeInvalid", "%#: dimension %# with %# slices, %# mips and %# samples (%#x%#) is not a valid texture shape", pCaller, static_cast<uint32>( desc._dimension ), desc._arraySize,
                             desc._mipLevels, static_cast<uint32>( desc._sampleCount ), desc._width, desc._height );
            return false;
        }
        const RHIDeviceLimits& limits     = getDeviceLimits();
        const bool             bOverLimit = desc._width > limits._maxTextureDimension2D || desc._height > limits._maxTextureDimension2D || desc._arraySize > limits._maxTextureArrayLayers;
        if ( bOverLimit )
        {
            SW_LOG_ERROR_ID( "RHI.TextureOverDeviceLimit", "%#: %#x%# with %# slices is over the device limit (%# per side, %# slices) - the texture is not created", pCaller, desc._width, desc._height,
                             desc._arraySize, limits._maxTextureDimension2D, limits._maxTextureArrayLayers );
            return false;
        }
        // 이 장치가 샘플링하지 못하는 압축 형식(데스크톱의 ASTC · ETC2)은 드라이버에 넘기지 않는다 — 넘기면 D3D12 는 실패, Vulkan 드라이버는 0 나누기로 죽었다.
        const bool bUnsupported = RHIFormatInfo::isBlockCompressed( desc._format ) && _bResourceFrontBound != SW_FALSE && supportsTextureFormat( desc._format ) == false;
        if ( bUnsupported )
        {
            SW_LOG_ERROR_ID( "RHI.TextureFormatUnsupported", "%#: this device cannot sample format %# (%#x%#) - the texture is not created", pCaller, static_cast<uint32>( desc._format ), desc._width, desc._height );
            return false;
        }
        // 메모리 없는 텍스처는 첨부로만 쓰고(읽기 · RW 없음) 지연 할당 메모리가 있는 장치에서만 만든다 — 다른 장치는 그 칸을 보지 않아 조용히 보통 텍스처가 되거나 할당이 실패한다.
        const bool bAttachment        = desc._bIsRenderTarget != SW_FALSE || desc._bIsDepthStencil != SW_FALSE;
        const bool bMemorylessInvalid = desc._bIsMemoryless != SW_FALSE &&
                                        ( bAttachment == false || desc._bIsShaderResource != SW_FALSE || desc._bIsUnorderedAccess != SW_FALSE ||
                                          ( _bResourceFrontBound != SW_FALSE && getCapabilities()._bLazilyAllocatedMemory == SW_FALSE ) );
        if ( bMemorylessInvalid )
        {
            SW_LOG_ERROR_ID( "RHI.MemorylessTextureInvalid", "%#: a memoryless texture (%#x%#) must be an attachment only (no shader read, no UAV) on a device with lazily allocated memory", pCaller,
                             desc._width, desc._height );
            return false;
        }
        // 겹쳐 놓기를 모르는 백엔드는 배치 칸을 보지 않는다. 그대로 넘기면 조용히 자기 메모리를 잡아 메모리 계획과 어긋난다.
        const bool bPlacementUnsupported = desc._placement._heap != nullptr && _bResourceFrontBound != SW_FALSE && getCapabilities()._bPlacedTextures == SW_FALSE;
        if ( bPlacementUnsupported )
        {
            SW_LOG_ERROR_ID( "RHI.TexturePlacementUnsupported", "%#: this device cannot place a texture (%#x%#) in transient heap %#", pCaller, desc._width, desc._height, desc._placement._heap.getPacked() );
            return false;
        }
        return true;
    }

    RHITextureHandle IRHIDevice::createTexture( const RHIResourceCreateKey&, const RHITextureDesc& desc )
    {
        return validateTextureDesc( desc, "createTexture" ) ? trackCreated( createTextureNative( desc ), desc ) : RHITextureHandle{ 0 };
    }

    RHITextureAllocationInfo IRHIDevice::getTextureAllocationInfo( const RHITextureDesc& desc ) const
    {
        return validateTextureDesc( desc, "getTextureAllocationInfo" ) ? getTextureAllocationInfoNative( desc ) : RHITextureAllocationInfo{};
    }

    RHITransientHeapHandle IRHIDevice::createTransientHeap( const RHIResourceCreateKey&, uint64 sizeBytes )
    {
        return IRHIDeviceInternal::isValidBytes( sizeBytes, "createTransientHeap" ) ? createTransientHeapNative( sizeBytes ) : RHITransientHeapHandle{ 0 };
    }

    void IRHIDevice::setTextureDebugName( RHITextureHandle texture, const utf8* pName )
    {
        if ( texture == nullptr || pName == nullptr )
            return;
        const ScopedRHIDeviceMemoryTag memoryScope{}; // 추적기가 드는 이름 글은 텍스처마다 남는다
        if ( _bResourceFrontBound != SW_FALSE )
            getMemoryTracker().setLabel( RHIMemoryKey::makeTexture( texture ), pName );
        setTextureDebugNameNative( texture, pName );
    }

    ScopedRHIDeviceMemoryTag IRHIDevice::requireRegistryMutable( const utf8* pCaller ) const
    {
        if ( _bResourceFrontBound != SW_FALSE )
            requireRegistryMutableNow( pCaller );
        return ScopedRHIDeviceMemoryTag{};
    }

    RHIFormat IRHIDevice::getTextureFormat( RHITextureHandle texture ) const
    {
        RHITextureInfo info{};
        return describeTexture( texture, info ) ? info._format : RHIFormat::Unknown;
    }

    bool IRHIDevice::validateBindlessTexture( RHITextureHandle texture, const utf8* pCaller ) const
    {
        RHITextureInfo info{};
        if ( describeTexture( texture, info ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessTextureUnknown", "%#: %# is not a live texture", pCaller, texture.getPacked() );
            return false;
        }
        // 셰이더의 텍스처 표 · 슬롯은 Texture2D 로 선언돼 있다 — 배열 · 큐브 뷰를 넣으면 셰이더가 읽지 못한다(RHITextureDimension).
        if ( info._dimension != RHITextureDimension::Texture2D )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessTextureNotTexture2D", "%#: texture %# is a %# texture - only Texture2D can be read through the texture table", pCaller, texture.getPacked(),
                             static_cast<uint32>( info._dimension ) );
            return false;
        }
        if ( info._bShaderResource == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessTextureNotShaderResource", "%#: texture %# was created without _bIsShaderResource", pCaller, texture.getPacked() );
            return false;
        }
        if ( info._bFirstUploadComplete == SW_FALSE )
        {
            // 부른 자리를 함께 남긴다 — 텍스처를 넘긴 쪽(패널 · 캐시)이 곧 완료를 기다리지 않은 쪽이다.
            CallStack stack{};
            CallStackCapture::capture( stack, 2 );
            SW_LOG_ERROR_ID( "RHI.RegisterBeforeTransferDone", "%#: texture %# has an unfinished first upload: register only after pollTransfer returns Complete\n%#", pCaller, texture.getPacked(),
                             CallStackCapture::symbolize( stack ).c_str() );
            return false;
        }
        return true;
    }

    RHITextureSRVIndex IRHIDevice::registerBindlessTexture( RHITextureHandle texture )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "registerBindlessTexture" );
        if ( validateBindlessTexture( texture, "registerBindlessTexture" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceInternal::validateIndex( registerBindlessTextureNative( texture ), "registerBindlessTexture", texture.getPacked() );
    }

    bool IRHIDevice::rebindBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "rebindBindlessTexture" );
        return validateBindlessTexture( texture, "rebindBindlessTexture" ) && rebindBindlessTextureNative( index, texture );
    }

    RHITextureSRVIndex IRHIDevice::reserveBindlessTextureIndex()
    {
        return IRHIDeviceInternal::validateIndex( reserveBindlessTextureIndexNative(), "reserveBindlessTextureIndex", 0 );
    }

    bool IRHIDevice::activateReservedBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "activateReservedBindlessTexture" );
        return validateBindlessTexture( texture, "activateReservedBindlessTexture" ) && activateReservedBindlessTextureNative( index, texture );
    }

    bool IRHIDevice::isTextureReadyToSample( RHITextureHandle texture ) const
    {
        RHITextureInfo info{};
        return describeTexture( texture, info ) && info._bFirstUploadComplete != SW_FALSE;
    }

    void IRHIDevice::unregisterBindlessTexture( RHITextureSRVIndex index )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "unregisterBindlessTexture" );
        IRHIDeviceInternal::reportIndexNotOwned( unregisterBindlessTextureNative( index ), "unregisterBindlessTexture", index.getValue() );
    }

    RHIBufferSRVIndex IRHIDevice::registerBindlessBufferSRV( RHIBufferHandle buffer )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "registerBindlessBufferSRV" );
        // 읽기 자리는 구조 버퍼(t)와 상수 버퍼(b)가 같은 표를 쓴다. 정점 버퍼를 SRV 로 거는 곳은 없다(RHIStructuredBuffer · RHIConstantBuffer 만 부른다).
        if ( validateBufferType( buffer, { RHIBufferType::Structured, RHIBufferType::Constant }, "registerBindlessBufferSRV" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceInternal::validateIndex( registerBindlessBufferSRVNative( buffer ), "registerBindlessBufferSRV", buffer.getPacked() );
    }

    RHIBufferSRVIndex IRHIDevice::registerBindlessBufferSRV( const RHIBufferSlice& slice )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "registerBindlessBufferSRV(slice)" );
        // 구간은 256 B 배수에서 시작하고 페이지(프레임 칸 하나) 안이다: DX12 CBV 주소 · Vulkan minUniformBufferOffsetAlignment 상한 · DX11 16 상수 · GL · WebGPU 균일 버퍼 오프셋이 모두 256 을 받는다.
        // 상수 버퍼가 아니면 페이지 바이트가 0 이라 여기서 함께 거절한다.
        const uint32 pageBytes = findConstantPageBytes( slice._buffer );
        const bool   bInside   = static_cast<uint64>( slice._offset ) + slice._size <= pageBytes;
        const bool   bValid    = pageBytes != 0 && bInside && slice._size != 0 && slice._offset % constant::render::kConstantBufferAlignment == 0;
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "RHI.BadConstantBufferSlice", "registerBindlessBufferSRV: slice (offset %#, size %#) is not a %#-aligned slice of a constant buffer page (%# bytes)", slice._offset, slice._size,
                             constant::render::kConstantBufferAlignment, pageBytes );
            return kInvalidDescriptorIndex;
        }
        if ( IRHIDeviceInternal::isWithinLimit( slice._size, getDeviceLimits()._maxConstantBufferBytes, "_maxConstantBufferBytes", "registerBindlessBufferSRV(slice)" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceInternal::validateIndex( registerBindlessBufferSRVNative( slice ), "registerBindlessBufferSRV(slice)", slice._buffer.getPacked() );
    }

    void IRHIDevice::unregisterBindlessResource( RHIBufferSRVIndex index )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "unregisterBindlessResource" );
        IRHIDeviceInternal::reportIndexNotOwned( unregisterBindlessResourceNative( index ), "unregisterBindlessResource", index.getValue() );
    }

    RHIUnorderedAccessIndex IRHIDevice::registerBindlessBufferUAV( RHIBufferHandle buffer )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "registerBindlessBufferUAV" );
        // 쓰기 자리에 거는 곳은 RHIStructuredBuffer 하나다. Vulkan 정점 버퍼에는 STORAGE 용도가 없다.
        if ( validateBufferType( buffer, { RHIBufferType::Structured }, "registerBindlessBufferUAV" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceInternal::validateIndex( registerBindlessBufferUAVNative( buffer ), "registerBindlessBufferUAV", buffer.getPacked() );
    }

    RHIUnorderedAccessIndex IRHIDevice::registerBindlessTextureUAV( RHITextureHandle texture )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "registerBindlessTextureUAV" );
        RHITextureInfo                 info{};
        if ( describeTexture( texture, info ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessTextureUnknown", "%#: %# is not a live texture", "registerBindlessTextureUAV", texture.getPacked() );
            return kInvalidDescriptorIndex;
        }
        if ( info._bUnorderedAccess == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessTextureNotUnorderedAccess", "registerBindlessTextureUAV: texture %# was created without _bIsUnorderedAccess", texture.getPacked() );
            return kInvalidDescriptorIndex;
        }
        return IRHIDeviceInternal::validateIndex( registerBindlessTextureUAVNative( texture ), "registerBindlessTextureUAV", texture.getPacked() );
    }

    void IRHIDevice::unregisterBindlessUAV( RHIUnorderedAccessIndex index )
    {
        const ScopedRHIDeviceMemoryTag memoryScope = requireRegistryMutable( "unregisterBindlessUAV" );
        IRHIDeviceInternal::reportIndexNotOwned( unregisterBindlessUAVNative( index ), "unregisterBindlessUAV", index.getValue() );
    }

    void IRHIDevice::bindResourceFront( RHIBackend shaderTargetFormat, const RHICapabilities& startupCapabilities )
    {
        _shaderTargetFormat  = shaderTargetFormat;
        _startupCapabilities = startupCapabilities;
        _bResourceFrontBound = SW_TRUE;
    }

    RHIBufferHandle IRHIDevice::recordContent( RHIBufferHandle buffer, const void* pContent )
    {
        if ( _bResourceFrontBound != SW_FALSE && pContent != nullptr )
            getContractValidator().recordBufferContent( buffer );
        return buffer;
    }

    void IRHIDevice::writeConstantBufferSlice( const RHIResourceCreateKey&, const RHIBufferSlice& slice, const void* pData, uint32 size )
    {
        // 쓰기 칸은 구간이다. 구간이 페이지 밖이면 쓰기 칸이 없다(등록 검사 `registerBindlessBufferSRV(slice)` 와 같은 조건).
        if ( validateBufferType( slice._buffer, { RHIBufferType::Constant }, "writeConstantBufferSlice" ) == false )
            return;
        // 위 검사가 상수 버퍼임을 확인했으니 크기만 묻는다(`findConstantPageBytes` 는 종류를 다시 찾는다).
        const uint64 pageBytes = findBufferAccessBytesNative( slice._buffer );
        const uint64 sliceEnd  = static_cast<uint64>( slice._offset ) + slice._size;
        if ( pageBytes != 0 && sliceEnd > pageBytes )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteOutside", "writeConstantBufferSlice: slice (offset %#, size %#) is outside the %#-byte page; skipped", slice._offset, slice._size, pageBytes );
            return;
        }
        const RHICheckedBufferWrite write = RHICheckedBufferWrite::check( slice._buffer, pageBytes != 0 ? sliceEnd : 0, slice._offset, pData, size, "writeConstantBufferSlice" );
        if ( write.isEmpty() == false )
            writeConstantBufferSliceNative( write );
    }

    RHISubmitResult IRHIDevice::updateBufferRegions( RHIBufferHandle buffer, const void* pBaseSource, uint64 sourceBytes, const RHIBufferCopyRegion* pRegions, uint32 regionCount )
    {
        const IRHIDevice::BufferUploadRoute route = acceptBufferUpload( buffer, "updateBufferRegions" );
        if ( route == IRHIDevice::BufferUploadRoute::Reject )
            return RHISubmitResult::Rejected;
        const uint64                  bufferBytes = findBufferAccessBytesNative( buffer );
        const RHICheckedBufferRegions regions     = RHICheckedBufferRegions::check( buffer, bufferBytes, pBaseSource, sourceBytes, pRegions, regionCount, "updateBufferRegions" );
        // 조각이 없으면 할 일이 없다. 조각이 있는데 비었으면 검사가 거절했다(로그는 검사가 남겼다).
        if ( regions.isEmpty() )
            return regionCount == 0 ? RHISubmitResult::Accepted : RHISubmitResult::Rejected;
        if ( route == IRHIDevice::BufferUploadRoute::Record )
            return submitBufferRegions( regions );
        _bufferUploadQueue.push( regions );
        return RHISubmitResult::Accepted;
    }

    RHISubmitResult IRHIDevice::fillBufferRegions( RHIBufferHandle buffer, const RHIBufferCopyRegion* pRegions, uint32 regionCount, const RHIBufferFillDelegate& fill )
    {
        const IRHIDevice::BufferUploadRoute route = acceptBufferUpload( buffer, "fillBufferRegions" );
        if ( route == IRHIDevice::BufferUploadRoute::Reject )
            return RHISubmitResult::Rejected;
        const RHICheckedBufferFill write = RHICheckedBufferFill::check( buffer, findBufferAccessBytesNative( buffer ), pRegions, regionCount, fill, "fillBufferRegions" );
        if ( write.isEmpty() )
            return regionCount == 0 ? RHISubmitResult::Accepted : RHISubmitResult::Rejected;
        if ( write.getTotalBytes() == 0 )
            return RHISubmitResult::Accepted;

        if ( route == IRHIDevice::BufferUploadRoute::Queue )
        {
            // 줄은 바이트를 가져야 한다. 다른 스레드가 부를 수 있어 기록 스레드의 임시 배열을 쓰지 않는다.
            vector<FillBlock> listByte( static_cast<size_t>( ( write.getTotalBytes() + sizeof( FillBlock ) - 1 ) / sizeof( FillBlock ) ) );
            write.fill( listByte.data() );
            _bufferUploadQueue.push( RHICheckedBufferRegions::fromFill( write, listByte.data() ) );
            return RHISubmitResult::Accepted;
        }

        const RHISubmitResult result = fillBufferNative( write );
        if ( result == RHISubmitResult::Accepted && _bResourceFrontBound != SW_FALSE )
            _uploadBudget.recordUpload( write.getTotalBytes() );
        return result;
    }

    RHISubmitResult IRHIDevice::fillBufferNative( const RHICheckedBufferFill& write )
    {
        // 꺼내 쓰고 돌려놓는다. 본문이 다시 올려도 채우던 배열은 옮겨지지 않는다.
        // 렌더 스레드가 없는 실행에서는 어느 스레드든 이 길로 온다. 꺼내고 돌려놓는 것만 잠근다.
        vector<FillBlock> listBytes;
        {
            scoped_lock<mutex> lock{ _fillScratchMutex };
            listBytes.swap( _listFillScratch );
        }
        VectorUtil::resizeForOverwrite( listBytes, static_cast<size_t>( ( write.getTotalBytes() + sizeof( FillBlock ) - 1 ) / sizeof( FillBlock ) ) ); // 본문이 곧 덮어쓴다
        write.fill( listBytes.data() );
        const RHISubmitResult result = updateBufferRegionsNative( RHICheckedBufferRegions::fromFill( write, listBytes.data() ) );
        {
            scoped_lock<mutex> lock{ _fillScratchMutex };
            _listFillScratch.swap( listBytes );
        }
        return result;
    }

    RHISubmitResult IRHIDevice::fillFromRegions( const RHICheckedBufferRegions& regions )
    {
        // 채우기의 원본 자리는 앞 조각 크기의 합이다(`RHICheckedBufferFill::check`). 조각 수와 목적 자리는 그대로다.
        // 큰 갱신은 프레임마다 온다 — 조각 배열도 `_listFillScratch` 처럼 꺼내 쓰고 돌려놓는다.
        vector<RHIBufferCopyRegion> listRegion;
        {
            scoped_lock<mutex> lock{ _fillScratchMutex };
            listRegion.swap( _listFillRegionScratch );
        }
        listRegion.clear();
        uint32 filledBytes = 0;
        for ( uint32 regionIndex = 0; regionIndex < regions.getRegionCount(); ++regionIndex )
        {
            const RHIBufferCopyRegion& region = regions.getRegion( regionIndex );
            listRegion.push_back( RHIBufferCopyRegion{ filledBytes, region._destinationOffset, region._sizeBytes } );
            filledBytes += region._sizeBytes;
        }
        const RHIBufferFillDelegate fill   = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&regions]( void* pDestination )
        {
            constexpr uint64 kBlockBytes = kParallelUploadBytes / 4u; // 한 블록이 16 us 쯤이다
            const uint64     totalBytes  = regions.getTotalBytes();
            uint8* const     pByte       = static_cast<uint8*>( pDestination );
            SW_PROFILE_SCOPE( "RT.Upload.copyBlocks" ); // 나눈 스테이징 복사와 합류 — 스테이징 확보 · 복사 명령 기록은 밖이다
            // 읽는 것: 조각 원본. 쓰는 것: 블록의 제 바이트 범위. 공유 쓰기는 없다.
            EngineThreadAccess::parallelFor( static_cast<uint32>( MathUtil::divideAndRoundUp( totalBytes, kBlockBytes ) ), ParallelSchedule::byCost(), [&regions, totalBytes, pByte]( uint32 start, uint32 end )
            { regions.packRangeTo( pByte, start * kBlockBytes, MathUtil::min( totalBytes, end * kBlockBytes ) ); } );
        } );
        const RHISubmitResult       result = fillBufferNative( RHICheckedBufferFill::check( regions.getBuffer(), findBufferAccessBytesNative( regions.getBuffer() ), listRegion.data(), static_cast<uint32>( listRegion.size() ), fill, "updateBufferRegions" ) );
        {
            scoped_lock<mutex> lock{ _fillScratchMutex };
            _listFillRegionScratch.swap( listRegion );
        }
        return result;
    }

    IRHIDevice::BufferUploadRoute IRHIDevice::acceptBufferUpload( RHIBufferHandle buffer, const utf8* pWhat )
    {
        // 장치를 묶기 전(백엔드 기동)에는 프레임이 없어 볼 순서가 없다.
        const IRHIDevice::BufferUploadRoute route = _bResourceFrontBound != SW_FALSE ? routeBufferUpload( buffer, pWhat ) : IRHIDevice::BufferUploadRoute::Record;
        // 상수 버퍼(기록 경로 · 페이지 구간)와 되읽기 버퍼(GPU 가 쓴다)만 받지 않는다.
        const RHIBufferTypeSet kWritable{ RHIBufferType::Structured, RHIBufferType::GPUVertex, RHIBufferType::GPUIndex, RHIBufferType::Vertex, RHIBufferType::Index };
        if ( route == IRHIDevice::BufferUploadRoute::Reject || validateBufferType( buffer, kWritable, pWhat ) == false )
            return IRHIDevice::BufferUploadRoute::Reject;
        return route;
    }

    RHISubmitResult IRHIDevice::submitBufferRegions( const RHICheckedBufferRegions& regions )
    {
        const RHISubmitResult result = updateBufferRegionsNative( regions );
        // 예산은 받은 갱신만 센다. `Busy` 는 아무것도 쓰지 않았고 부르는 쪽이 다음 프레임에 다시 낸다.
        // 장치를 묶기 전(기동 · 테스트 가짜)이면 셀 프레임이 없다.
        if ( result == RHISubmitResult::Accepted && _bResourceFrontBound != SW_FALSE )
            _uploadBudget.recordUpload( regions.getTotalBytes() );
        return result;
    }

    void IRHIDevice::BufferUploadQueue::push( const RHICheckedBufferRegions& regions )
    {
        Entry upload;
        upload._buffer = regions.getBuffer();
        upload._bytes.resize( static_cast<size_t>( regions.getTotalBytes() ) );
        regions.packTo( upload._bytes.data() );
        upload._listRegion.reserve( regions.getRegionCount() );
        uint32 cursor = 0;
        for ( uint32 regionIndex = 0; regionIndex < regions.getRegionCount(); ++regionIndex )
        {
            const RHIBufferCopyRegion& region = regions.getRegion( regionIndex );
            RHIBufferCopyRegion::append( upload._listRegion, RHIBufferCopyRegion{ cursor, region._destinationOffset, region._sizeBytes } ); // 원본은 모은 바이트라 늘 이어지고, 목적이 이어지면 한 조각이다
            cursor += region._sizeBytes;
        }
        scoped_lock<mutex> lock{ _mutex };
        _listEntry.push_back( std::move( upload ) );
    }

    const vector<IRHIDevice::BufferUploadQueue::Entry>* IRHIDevice::BufferUploadQueue::takeAll()
    {
        // 지난 비움이 clear 로 남긴 용량이 줄로 돌아가, 프레임마다 줄이 빈 벡터에서 다시 자라지 않는다.
        scoped_lock<mutex> lock{ _mutex };
        if ( _listEntry.empty() )
            return nullptr;
        _listTaken.swap( _listEntry );
        return &_listTaken;
    }

    void IRHIDevice::BufferUploadQueue::finishTaken( size_t sentCount )
    {
        if ( sentCount < _listTaken.size() )
        {
            vector<Entry> listKept;
            for ( size_t index = sentCount; index < _listTaken.size(); ++index )
            {
                listKept.push_back( std::move( _listTaken[index] ) );
            }
            scoped_lock<mutex> lock{ _mutex };
            for ( Entry& upload : _listEntry )
            {
                listKept.push_back( std::move( upload ) );
            }
            _listEntry.swap( listKept );
        }
        _listTaken.clear(); // 용량은 남긴다
    }

    void IRHIDevice::BufferUploadQueue::removeBuffer( RHIBufferHandle buffer )
    {
        scoped_lock<mutex> lock{ _mutex };
        (void)VectorUtil::removeIf( _listEntry, [buffer]( const Entry& upload )
        { return upload._buffer == buffer; } );
    }

    void IRHIDevice::flushQueuedBufferUploads()
    {
        const vector<BufferUploadQueue::Entry>* const pListUpload = _bufferUploadQueue.takeAll();
        if ( pListUpload == nullptr )
            return;
        // 하나가 `Busy` 면(스테이징이 바닥났다) 그것과 뒤의 것을 모두 남긴다. 같은 버퍼의 뒤 갱신이 앞 갱신보다 먼저 나가면 다음 프레임에 옛 내용이 덮는다.
        size_t sentCount = 0;
        for ( const BufferUploadQueue::Entry& upload : *pListUpload )
        {
            // 넣은 뒤 버퍼 크기가 바뀌지 않으므로 다시 본 검사는 늘 지난다. 놓은 버퍼의 갱신은 해제가 이미 뺐다(`BufferUploadQueue::removeBuffer`).
            const uint32                  regionCount = static_cast<uint32>( upload._listRegion.size() );
            const RHICheckedBufferRegions regions     = RHICheckedBufferRegions::check( upload._buffer, findBufferAccessBytesNative( upload._buffer ), upload._bytes.data(), upload._bytes.size(),
                                                                                        upload._listRegion.data(), regionCount, "flushQueuedBufferUploads" );
            if ( regions.isEmpty() == false )
            {
                if ( _bResourceFrontBound != SW_FALSE )
                    (void)routeBufferUpload( upload._buffer, "flushQueuedBufferUploads" ); // 프레임 시작의 렌더 스레드라 쓰는 것은 검사 구성의 내용 기록뿐이다
                if ( submitBufferRegions( regions ) == RHISubmitResult::Busy )
                    break;
            }
            ++sentCount;
        }
        _bufferUploadQueue.finishTaken( sentCount );
    }

    RHITransferSubmit IRHIDevice::submitTextureUpload( RHITextureHandle texture, const RHITextureUploadDesc& desc )
    {
        const ScopedRHIDeviceMemoryTag memoryScope{}; // 올린 텍스처 집합과 백엔드의 전송 표 · 스테이징은 올린 쪽(텍스처 로더)의 것이 아니다
        if ( acceptTextureTransfer( texture, "submitTextureUpload" ) == false || acceptTextureUpload( texture, "submitTextureUpload" ) == false )
            return RHITransferSubmit::makeRejected();
        RHITextureInfo                info{};
        const RHICheckedTextureUpload upload = RHICheckedTextureUpload::check( texture, describeTexture( texture, info ) ? &info : nullptr, desc, "submitTextureUpload" );
        return upload.isEmpty() ? RHITransferSubmit::makeRejected() : recordUploadedTexture( texture, upload.getTotalBytes(), submitTextureUploadNative( upload ) );
    }

    RHITransferSubmit IRHIDevice::submitTextureRegionUpload( RHITextureHandle texture, const RHITextureRegionUploadDesc& desc )
    {
        const ScopedRHIDeviceMemoryTag memoryScope{}; // `submitTextureUpload` 와 같다
        if ( acceptTextureTransfer( texture, "submitTextureRegionUpload" ) == false || acceptTextureUpload( texture, "submitTextureRegionUpload" ) == false )
            return RHITransferSubmit::makeRejected();
        RHITextureInfo                      info{};
        const RHICheckedTextureRegionUpload upload = RHICheckedTextureRegionUpload::check( texture, describeTexture( texture, info ) ? &info : nullptr, desc, "submitTextureRegionUpload" );
        return upload.isEmpty() ? RHITransferSubmit::makeRejected() : recordUploadedTexture( texture, upload.getSizeBytes(), submitTextureRegionUploadNative( upload ) );
    }

    bool IRHIDevice::acceptTextureTransfer( RHITextureHandle texture, const utf8* pWhat )
    {
        if ( pollTextureTransferReadyNative() )
            return true;
        SW_LOG_ERROR_ID( "RHI.TextureTransferDeviceNotUsable", "%#: 장치나 큐를 쓸 수 없다(초기화 전이거나 잃음). 텍스처 %# 를 전송하지 않는다", pWhat, texture.getPacked() );
        return false;
    }

    bool IRHIDevice::acceptTextureUpload( RHITextureHandle texture, const utf8* pWhat )
    {
        // 장치를 묶기 전(백엔드 기동)에는 프레임이 없어 볼 순서가 없다.
        if ( _bResourceFrontBound == SW_FALSE )
            return true;
        return acceptTextureUpload( texture, _uploadedTextureSet.contains( texture ), pWhat );
    }

    RHITransferSubmit IRHIDevice::recordUploadedTexture( RHITextureHandle texture, uint64 bytes, const RHITransferSubmit& submit )
    {
        // 받아들인 것만 내용으로 세고 예산에 센다(`Busy` · `Rejected` 는 올리지 않았다). `Busy` 를 세면 다른 스레드의 첫 업로드 재시도(`submitWhileBusy`)가 다시 쓰기로 거절된다.
        if ( submit.isAccepted() && _bResourceFrontBound != SW_FALSE )
        {
            _uploadedTextureSet.add( texture );
            _uploadBudget.recordUpload( bytes );
        }
        return submit;
    }

    void IRHIDevice::UploadedTextureSet::add( RHITextureHandle texture )
    {
        scoped_lock<mutex> lock{ _mutex };
        (void)_uniqueTexture.insert( texture ); // 이미 있으면 다시 쓰기다
    }

    void IRHIDevice::UploadedTextureSet::remove( RHITextureHandle texture )
    {
        scoped_lock<mutex> lock{ _mutex };
        (void)_uniqueTexture.erase( texture ); // 올린 적 없는 텍스처(렌더 타깃)면 지울 것이 없다
    }

    bool IRHIDevice::UploadedTextureSet::contains( RHITextureHandle texture ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _uniqueTexture.count( texture ) != 0;
    }

    RHITransferSubmit IRHIDevice::submitTextureReadback( RHITextureHandle texture, uint32 mip, uint32 arraySlice, RHITextureMipSpan& outLayout )
    {
        const ScopedRHIDeviceMemoryTag memoryScope{}; // 되읽기 대기 표와 스테이징은 백엔드가 든다(결과 바이트는 `takeTextureReadback` 이 부른 쪽 배열에 준다)
        if ( acceptTextureTransfer( texture, "submitTextureReadback" ) == false )
            return RHITransferSubmit::makeRejected();
        if ( _bResourceFrontBound != SW_FALSE && acceptTextureReadback( texture, "submitTextureReadback" ) == false )
            return RHITransferSubmit::makeRejected();
        RHITextureInfo                  info{};
        const RHICheckedTextureReadback readback = RHICheckedTextureReadback::check( texture, describeTexture( texture, info ) ? &info : nullptr, mip, arraySlice, "submitTextureReadback" );
        if ( readback.isEmpty() )
            return RHITransferSubmit::makeRejected();
        outLayout = readback.getLayout();
        return submitTextureReadbackNative( readback );
    }

    bool IRHIDevice::compilePipelineStages( const RHIPipelineStateDesc& desc, RHICompiledGraphicsStages& outStages ) const
    {
        if ( _bResourceFrontBound == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RHI.PipelineFrontUnbound", "createPipelineState before IRHIDevice::initialize bound the resource front - '%#'", desc._vertexShaderPath );
            return false;
        }
        // 위상은 삼각형 목록과 (테셀레이션의) 3 점 패치만 받는다. DX11 · DX12 · Vulkan 은 이 값을 읽지 않고 스테이지로 정해, 선 · 점 목록을 GL · WebGPU 만 따랐다.
        // 선 · 점 PSO 를 만드는 곳은 없다(2026-11-27 전수 확인 — 위상을 적는 곳은 FramePSOManager 의 PatchList3 둘뿐). 필요해지면 다섯 백엔드가 따르게 한 뒤 푼다.
        const bool bTopologySupported = desc._topology == RHIPrimitiveTopology::TriangleList || desc._topology == RHIPrimitiveTopology::PatchList3;
        if ( bTopologySupported == false )
        {
            SW_LOG_ERROR_ID( "RHI.PipelineTopologyUnsupported", "createPipelineState: topology %# is not drawn the same on every backend (only TriangleList and PatchList3) - '%#'", static_cast<uint32>( desc._topology ),
                             desc._vertexShaderPath );
            return false;
        }
        ScopedBusyTime busy{ engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        if ( RHIShaderRequest::populateGraphicsStages( desc, _shaderTargetFormat, _startupCapabilities, outStages ) == false )
            return false;
        // 셰이더가 요구하는 장치 기능(SPIR-V capability · 단계의 저장 자원 쓰기)은 켠 기능 안이어야 한다 — 백엔드마다 따로 보지 않는다.
        const RHIDeviceFeatureMask required = outStages._vertex._requiredFeatures | outStages._pixel._requiredFeatures | outStages._geometry._requiredFeatures | outStages._hull._requiredFeatures |
                                              outStages._domain._requiredFeatures;
        if ( RHIDeviceFeatureTable::validateEnabled( required, _startupCapabilities._deviceFeatures, "createPipelineState", desc._vertexShaderPath.c_str() ) == false )
            return false;
        outStages._desc = desc; // 생성이 서술을 따로 받지 않게 스테이지가 들고 간다
        return true;
    }

    RHIPipelineStateHandle IRHIDevice::createPipelineState( const RHIResourceCreateKey&, const RHICompiledGraphicsStages& stages )
    {
        SW_ASSERT( _bResourceFrontBound != SW_FALSE );
        ScopedBusyTime               busy{ engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() }; // 드라이버 링크 · 특수화도 컴파일 시간이다
        const RHIPipelineStateHandle pso = createPipelineStateNative( stages._desc, stages );
        PipelineShaderInfo           info{};
        for ( const RHICompiledShaderStage* pStage : { &stages._vertex, &stages._pixel, &stages._geometry, &stages._hull, &stages._domain } )
        {
            info._rootConstantBytes = MathUtil::max( info._rootConstantBytes, pStage->_rootConstantBytes );
        }
        _pipelineShaderTable.record( pso, info );
        return pso;
    }

    bool IRHIDevice::compileComputeStage( string_view shaderPath, string_view entryPoint, const vector<string>& listDefine, RHICompiledShaderStage& outStage ) const
    {
        if ( _bResourceFrontBound == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RHI.PipelineFrontUnbound", "createComputePipelineState before IRHIDevice::initialize bound the resource front - '%#'", shaderPath );
            return false;
        }
        if ( shaderPath.empty() ) // 빈 레코드를 등록하지 않는다
            return false;
        ScopedBusyTime busy{ engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        if ( RHIShaderRequest::populateComputeStage( shaderPath, entryPoint, listDefine, _shaderTargetFormat, outStage ) == false )
            return false;
        if ( RHIDeviceFeatureTable::validateEnabled( outStage._requiredFeatures, _startupCapabilities._deviceFeatures, "createComputePipelineState", string( shaderPath ).c_str() ) == false )
            return false;
        return IRHIDeviceInternal::validateGroupShared( outStage, _startupCapabilities, "createComputePipelineState", shaderPath );
    }

    RHIPipelineStateHandle IRHIDevice::createComputePipelineState( const RHIResourceCreateKey&, const RHICompiledShaderStage& stage, string_view label )
    {
        SW_ASSERT( _bResourceFrontBound != SW_FALSE && stage.isPresent() ); // 앞단(`compileComputeStage`)이 성공한 스테이지만 온다
        ScopedBusyTime               busy{ engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        const RHIPipelineStateHandle pso = createComputePipelineStateNative( stage, label );
        _pipelineShaderTable.record( pso, PipelineShaderInfo{ stage._groupSize, stage._rootConstantBytes } );
        return pso;
    }

    IRHIDevice::PipelineShaderInfo IRHIDevice::getPipelineShaderInfo( RHIPipelineStateHandle pso ) const
    {
        return _pipelineShaderTable.get( pso );
    }

    IRHIDevice::PipelineShaderInfo IRHIDevice::PipelineShaderTable::get( RHIPipelineStateHandle pso ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        const auto             it = _mapInfo.find( pso.getPacked() );
        return it != _mapInfo.end() ? it->second : PipelineShaderInfo{};
    }

    void IRHIDevice::PipelineShaderTable::record( RHIPipelineStateHandle pso, const PipelineShaderInfo& info )
    {
        if ( pso == nullptr )
            return;
        unique_lock<spin_lock> lock{ _mutex };
        _mapInfo[pso.getPacked()] = info;
    }

    void IRHIDevice::PipelineShaderTable::remove( RHIPipelineStateHandle pso )
    {
        unique_lock<spin_lock> lock{ _mutex };
        _mapInfo.erase( pso.getPacked() );
    }
} // namespace sw

#include "IRHIDevice.cpp.gen.inl"
