#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/BusyTimeAccumulator.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/RHI/RHICheckedBufferWrite.h"
#include "Engine/Graphics/RHI/RHICheckedTextureUpload.h"
#include "Engine/Graphics/RHI/RHICompiledGraphicsStages.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct IRHIDeviceResourcesInternal
        {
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
            /**
             * @brief 버퍼 종류 칸(`_listBufferKind`)의 값입니다: 세대 << kKindBits | (종류 + 1). 아래 바이트 0 은 빈 칸이다(종류에 1 을 더해 0 번 종류와 가르고, 세대 0 인 핸들도 담는다).
             * @details 칸은 핸들의 칸 번호이고 세대가 맞아야 산 핸들이다. 놓은 핸들 · 칸을 다시 쓴 핸들은 세대가 달라 모르는 핸들로 읽힌다.
             */
            static constexpr uint32 kKindBits = 8;
            static constexpr uint64 kKindMask = 0xFF;
            static uint64           makeKindEntry( uint32 generation, RHIBufferKind kind ) { return ( uint64{ generation } << kKindBits ) | ( static_cast<uint64>( kind ) + 1u ); }
            static bool             isKindEntryOf( uint64 entry, uint32 generation ) { return ( entry & kKindMask ) != 0 && ( entry >> kKindBits ) == generation; }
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
             * @details 백엔드는 이 링 하나를 만들고 칸 오프셋을 32 비트로 센다. 장치 한도(`_maxUniformBufferRange`)가 4 GB 인 장치(AMD)와 한도를 보지 않는 페이지는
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

    RHICompiledGraphicsStages::RHICompiledGraphicsStages() noexcept
        : _vertex{}
        , _pixel{}
        , _geometry{}
        , _hull{}
        , _domain{}
        , _compute{}
        , _desc{}
        , _numRenderTargets{ 1 }
        , _consumedAttributeMask{ 0 }
        , _vertexSlotMask{ 0 }
    {
    }

    bool IRHIDevice::isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller )
    {
        const bool bOtherKind = EnumUtil::hasAnyFlag( desc._usage, RHIBufferUsage::Vertex | RHIBufferUsage::Index | RHIBufferUsage::Constant );
        if ( bOtherKind )
        {
            SW_LOG_ERROR_ID( "RHI.BufferDescOtherKind", "%#: vertex, index and constant buffers have their own buffer kinds (RHIBufferDesc::_kind, usage %#)", pCaller, static_cast<uint32>( desc._usage ) );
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
        recordBufferKind( buffer, RHIBufferKind::Structured );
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

    RHIBufferHandle IRHIDevice::trackCreated( RHIBufferHandle buffer, RHIBufferKind kind )
    {
        recordBufferKind( buffer, kind );
        if ( buffer != nullptr && _bResourceFrontBound != SW_FALSE )
            getMemoryTracker().recordAllocation( RHIMemoryKey::makeBuffer( buffer ), RHIMemoryKind::Buffer, findAllocationBytesNative( buffer ) );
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
        using Internal         = IRHIDeviceResourcesInternal;
        const uint32 sizeBytes = desc._sizeBytes;
        switch ( desc._kind )
        {
            case RHIBufferKind::Constant:
            {
                // 페이지(`ConstantPage`)는 구간만 묶으니 한도는 구간 등록이 본다. 이 버퍼는 통째로 묶는다.
                const bool bValid = Internal::isValidConstantRing( sizeBytes, "createBuffer(Constant)" ) &&
                                    Internal::isWithinLimit( sizeBytes, getDeviceLimits()._maxConstantBufferBytes, "_maxConstantBufferBytes", "createBuffer(Constant)" );
                return bValid ? trackCreated( createBufferNative( desc ), RHIBufferKind::Constant ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferKind::ConstantPage:
            {
                return Internal::isValidConstantRing( sizeBytes, "createBuffer(ConstantPage)" ) ? trackCreated( createBufferNative( desc ), RHIBufferKind::Constant ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferKind::Structured:
            {
                const bool bValid = isValidBufferDesc( desc, "createBuffer" ) &&
                                    Internal::isWithinLimit( sizeBytes, getDeviceLimits()._maxStorageBufferBytes, "_maxStorageBufferBytes", "createBuffer" );
                return bValid ? recordContent( trackCreated( createBufferNative( desc ), RHIBufferKind::Structured ), desc._pInitialData ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferKind::Vertex:
            case RHIBufferKind::Index:
            {
                const utf8* const pCaller = desc._kind == RHIBufferKind::Vertex ? "createBuffer(Vertex)" : "createBuffer(Index)";
                if ( Internal::isValidContent( desc._pInitialData, sizeBytes, pCaller ) == false )
                    return RHIBufferHandle{ 0 };
                const RHIBufferHandle buffer = Internal::createWithAlignedContent( desc._pInitialData, sizeBytes, pCaller, [this, &desc]( const void* pContent, uint32 contentBytes )
                { return createBufferNative( Internal::withContent( desc, pContent, contentBytes ) ); } );
                return recordContent( trackCreated( buffer, desc._kind ), desc._pInitialData );
            }
            case RHIBufferKind::GPUVertex:
            {
                if ( Internal::isValidBytes( sizeBytes, "createBuffer(GPUVertex)" ) == false )
                    return RHIBufferHandle{ 0 };
                const uint32 alignedBytes = Internal::alignBufferBytes( sizeBytes, "createBuffer(GPUVertex)" );
                return alignedBytes != 0 ? trackCreated( createBufferNative( Internal::withContent( desc, nullptr, alignedBytes ) ), RHIBufferKind::GPUVertex ) : RHIBufferHandle{ 0 };
            }
            case RHIBufferKind::Readback:
            {
                if ( Internal::isValidElements( desc._elementSize, desc._elementCount, "createBuffer(Readback)" ) == false )
                    return RHIBufferHandle{ 0 };
                // 백엔드는 원소 곱을 다시 하지 않고 검사한 `_sizeBytes` 만 읽는다(백엔드마다 uint32 · uint64 로 갈려 곱하면 넘침 검사가 한 곳에 모이지 않는다).
                const uint32 readbackBytes = desc._elementSize * desc._elementCount;
                return trackCreated( createBufferNative( Internal::withContent( desc, nullptr, readbackBytes ) ), RHIBufferKind::Readback );
            }
        }
        SW_LOG_ERROR_ID( "RHI.BufferDescUnknownKind", "createBuffer: unknown buffer kind %#", static_cast<uint32>( desc._kind ) );
        return RHIBufferHandle{ 0 };
    }

    bool IRHIDevice::validateBufferKind( RHIBufferHandle buffer, RHIBufferKindSet allowed, const utf8* pCaller ) const
    {
        constexpr uint32 kUnknownKind = 0xFF;
        RHIBufferKind    kind         = RHIBufferKind::Constant;
        const bool       bKnown       = findBufferKind( buffer, kind );
        if ( bKnown && allowed.contains( kind ) )
            return true;
        SW_LOG_ERROR_ID( "RHI.BufferKindRejected", "%#: buffer %# (kind %#, %# = unknown or released) is not a kind this call takes; skipped", pCaller, buffer.getPacked(),
                         bKnown ? static_cast<uint32>( kind ) : kUnknownKind, kUnknownKind );
        return false;
    }

    bool IRHIDevice::findBufferKind( RHIBufferHandle buffer, RHIBufferKind& outKind ) const
    {
        // 기록 명령마다 불리는 길이라 잠금이 없다 — 칸 하나를 acquire 로 한 번 읽는다(핸들 표의 `find` 와 같은 계약).
        using Internal                     = IRHIDeviceResourcesInternal;
        const SlotHandle            slot   = buffer.getSlot();
        const atomic<uint64>* const pEntry = _listBufferKind.find( slot.index() );
        if ( pEntry == nullptr )
            return false;
        const uint64 entry = pEntry->load( std::memory_order_acquire );
        if ( Internal::isKindEntryOf( entry, slot.generation() ) == false )
            return false;
        outKind = static_cast<RHIBufferKind>( ( entry & Internal::kKindMask ) - 1u );
        return true;
    }

    uint32 IRHIDevice::findConstantPageBytes( RHIBufferHandle buffer ) const
    {
        RHIBufferKind kind = RHIBufferKind::Structured;
        if ( findBufferKind( buffer, kind ) == false || kind != RHIBufferKind::Constant )
            return 0;
        return static_cast<uint32>( findBufferAccessBytesNative( buffer ) ); // 상수 버퍼는 32 비트 크기로 만든다(createBuffer(Constant))
    }

    void IRHIDevice::recordBufferKind( RHIBufferHandle buffer, RHIBufferKind kind )
    {
        using Internal = IRHIDeviceResourcesInternal;
        if ( buffer == nullptr )
            return;
        const SlotHandle slot   = buffer.getSlot();
        atomic<uint64>*  pEntry = _listBufferKind.getOrCreate( slot.index() );
        if ( pEntry == nullptr )
        {
            // 백엔드 핸들 표와 같은 칸 수(`PagedArray` 기본)라 표가 낸 핸들은 늘 들어간다. 못 담으면 그 버퍼는 종류를 모르는 핸들로 거절된다.
            SW_LOG_ERROR_ID( "RHI.BufferKindTableFull", "recordBufferKind: slot %# of buffer %# is outside the kind table - the buffer is rejected by every kind check", slot.index(), buffer.getPacked() );
            return;
        }
        pEntry->store( Internal::makeKindEntry( slot.generation(), kind ), std::memory_order_release );
    }

    void IRHIDevice::removeBufferKind( RHIBufferHandle buffer )
    {
        using Internal          = IRHIDeviceResourcesInternal;
        const SlotHandle slot   = buffer.getSlot();
        atomic<uint64>*  pEntry = _listBufferKind.find( slot.index() );
        if ( pEntry != nullptr )
        {
            // 같은 핸들을 두 번 놓아도 그사이 칸을 다시 쓴 새 핸들의 칸은 지우지 않는다(세대가 맞을 때만 비운다).
            uint64 expected = pEntry->load( std::memory_order_acquire );
            if ( Internal::isKindEntryOf( expected, slot.generation() ) )
                (void)pEntry->compare_exchange_strong( expected, uint64{ 0 }, std::memory_order_acq_rel, std::memory_order_acquire );
        }
        ScopedLock<mutex> lock{ _queuedUploadMutex };
        (void)VectorUtil::removeIf( _listQueuedUpload, [buffer]( const QueuedBufferUpload& upload )
        { return upload._buffer == buffer; } );
    }

    bool IRHIDevice::readReadbackBuffer( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination )
    {
        if ( pDestination == nullptr || sizeBytes == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.ReadbackDestinationMissing", "readReadbackBuffer: buffer %# needs a destination and a size (%# bytes)", readback.getPacked(), sizeBytes );
            return false;
        }
        // 종류 · 크기는 다섯 백엔드가 같이 여기서 본다(크기는 Vulkan 만 알리지 않고 false 였고, 종류는 백엔드마다 힙 형식 · 용도 비트로 따로 가렸다).
        if ( validateBufferKind( readback, { RHIBufferKind::Readback }, "readReadbackBuffer" ) == false )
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
            SW_LOG_ERROR_ID( "RHI.TextureShapeInvalid", "%#: dimension %# with %# slices and %# mips (%#x%#) is not a valid texture shape", pCaller, static_cast<uint32>( desc._dimension ), desc._arraySize,
                             desc._mipLevels, desc._width, desc._height );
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

    RHITextureAllocationInfo IRHIDevice::getTextureAllocationInfo( const RHITextureDesc& desc )
    {
        return validateTextureDesc( desc, "getTextureAllocationInfo" ) ? getTextureAllocationInfoNative( desc ) : RHITextureAllocationInfo{};
    }

    RHITransientHeapHandle IRHIDevice::createTransientHeap( const RHIResourceCreateKey&, uint64 sizeBytes )
    {
        return IRHIDeviceResourcesInternal::isValidBytes( sizeBytes, "createTransientHeap" ) ? createTransientHeapNative( sizeBytes ) : RHITransientHeapHandle{ 0 };
    }

    void IRHIDevice::setTextureDebugName( RHITextureHandle texture, const utf8* pName )
    {
        if ( texture == nullptr || pName == nullptr )
            return;
        if ( _bResourceFrontBound != SW_FALSE )
            getMemoryTracker().setLabel( RHIMemoryKey::makeTexture( texture ), pName );
        setTextureDebugNameNative( texture, pName );
    }

    void IRHIDevice::requireRegistryMutable( const utf8* pCaller ) const
    {
        if ( _bResourceFrontBound != SW_FALSE )
            requireRegistryMutableNow( pCaller );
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
        requireRegistryMutable( "registerBindlessTexture" );
        if ( validateBindlessTexture( texture, "registerBindlessTexture" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceResourcesInternal::validateIndex( registerBindlessTextureNative( texture ), "registerBindlessTexture", texture.getPacked() );
    }

    bool IRHIDevice::rebindBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        requireRegistryMutable( "rebindBindlessTexture" );
        return validateBindlessTexture( texture, "rebindBindlessTexture" ) && rebindBindlessTextureNative( index, texture );
    }

    RHITextureSRVIndex IRHIDevice::reserveBindlessTextureIndex()
    {
        return IRHIDeviceResourcesInternal::validateIndex( reserveBindlessTextureIndexNative(), "reserveBindlessTextureIndex", 0 );
    }

    bool IRHIDevice::activateReservedBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        requireRegistryMutable( "activateReservedBindlessTexture" );
        return validateBindlessTexture( texture, "activateReservedBindlessTexture" ) && activateReservedBindlessTextureNative( index, texture );
    }

    bool IRHIDevice::isTextureReadyToSample( RHITextureHandle texture ) const
    {
        RHITextureInfo info{};
        return describeTexture( texture, info ) && info._bFirstUploadComplete != SW_FALSE;
    }

    void IRHIDevice::unregisterBindlessTexture( RHITextureSRVIndex index )
    {
        requireRegistryMutable( "unregisterBindlessTexture" );
        IRHIDeviceResourcesInternal::reportIndexNotOwned( unregisterBindlessTextureNative( index ), "unregisterBindlessTexture", index.getValue() );
    }

    RHIBufferSRVIndex IRHIDevice::registerBindlessBufferSRV( RHIBufferHandle buffer )
    {
        requireRegistryMutable( "registerBindlessBufferSRV" );
        // 읽기 자리는 구조 버퍼(t)와 상수 버퍼(b)가 같은 표를 쓴다. 정점 버퍼를 SRV 로 거는 곳은 없다(RHIStructuredBuffer · RHIConstantBuffer 만 부른다).
        if ( validateBufferKind( buffer, { RHIBufferKind::Structured, RHIBufferKind::Constant }, "registerBindlessBufferSRV" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceResourcesInternal::validateIndex( registerBindlessBufferSRVNative( buffer ), "registerBindlessBufferSRV", buffer.getPacked() );
    }

    RHIBufferSRVIndex IRHIDevice::registerBindlessBufferSRV( const RHIBufferSlice& slice )
    {
        requireRegistryMutable( "registerBindlessBufferSRV(slice)" );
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
        if ( IRHIDeviceResourcesInternal::isWithinLimit( slice._size, getDeviceLimits()._maxConstantBufferBytes, "_maxConstantBufferBytes", "registerBindlessBufferSRV(slice)" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceResourcesInternal::validateIndex( registerBindlessBufferSRVNative( slice ), "registerBindlessBufferSRV(slice)", slice._buffer.getPacked() );
    }

    void IRHIDevice::unregisterBindlessResource( RHIBufferSRVIndex index )
    {
        requireRegistryMutable( "unregisterBindlessResource" );
        IRHIDeviceResourcesInternal::reportIndexNotOwned( unregisterBindlessResourceNative( index ), "unregisterBindlessResource", index.getValue() );
    }

    RHIUnorderedAccessIndex IRHIDevice::registerBindlessBufferUAV( RHIBufferHandle buffer )
    {
        requireRegistryMutable( "registerBindlessBufferUAV" );
        // 쓰기 자리에 거는 곳은 RHIStructuredBuffer 하나다. Vulkan 정점 버퍼에는 STORAGE 용도가 없다.
        if ( validateBufferKind( buffer, { RHIBufferKind::Structured }, "registerBindlessBufferUAV" ) == false )
            return kInvalidDescriptorIndex;
        return IRHIDeviceResourcesInternal::validateIndex( registerBindlessBufferUAVNative( buffer ), "registerBindlessBufferUAV", buffer.getPacked() );
    }

    RHIUnorderedAccessIndex IRHIDevice::registerBindlessTextureUAV( RHITextureHandle texture )
    {
        requireRegistryMutable( "registerBindlessTextureUAV" );
        RHITextureInfo info{};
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
        return IRHIDeviceResourcesInternal::validateIndex( registerBindlessTextureUAVNative( texture ), "registerBindlessTextureUAV", texture.getPacked() );
    }

    void IRHIDevice::unregisterBindlessUAV( RHIUnorderedAccessIndex index )
    {
        requireRegistryMutable( "unregisterBindlessUAV" );
        IRHIDeviceResourcesInternal::reportIndexNotOwned( unregisterBindlessUAVNative( index ), "unregisterBindlessUAV", index.getValue() );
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
        if ( validateBufferKind( slice._buffer, { RHIBufferKind::Constant }, "writeConstantBufferSlice" ) == false )
            return;
        // 위 검사가 상수 버퍼임을 확인했으니 종류 표를 다시 찾지 않고(공유 잠금 + 맵 조회) 크기만 묻는다.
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
        // 장치를 묶기 전(백엔드 기동)에는 프레임이 없어 볼 순서가 없다.
        const IRHIDevice::BufferUploadRoute route = _bResourceFrontBound != SW_FALSE ? routeBufferUpload( buffer, "updateBufferRegions" ) : IRHIDevice::BufferUploadRoute::Record;
        if ( route == IRHIDevice::BufferUploadRoute::Reject )
            return RHISubmitResult::Rejected;
        // 상수 버퍼(기록 경로 · 페이지 구간)와 되읽기 버퍼(GPU 가 쓴다)만 받지 않는다.
        const RHIBufferKindSet kWritable{ RHIBufferKind::Structured, RHIBufferKind::GPUVertex, RHIBufferKind::Vertex, RHIBufferKind::Index };
        if ( validateBufferKind( buffer, kWritable, "updateBufferRegions" ) == false )
            return RHISubmitResult::Rejected;
        const uint64                  bufferBytes = findBufferAccessBytesNative( buffer );
        const RHICheckedBufferRegions regions     = RHICheckedBufferRegions::check( buffer, bufferBytes, pBaseSource, sourceBytes, pRegions, regionCount, "updateBufferRegions" );
        // 조각이 없으면 할 일이 없다. 조각이 있는데 비었으면 검사가 거절했다(로그는 검사가 남겼다).
        if ( regions.isEmpty() )
            return regionCount == 0 ? RHISubmitResult::Accepted : RHISubmitResult::Rejected;
        if ( route == IRHIDevice::BufferUploadRoute::Record )
            return submitBufferRegions( regions );
        queueBufferRegions( regions );
        return RHISubmitResult::Accepted;
    }

    RHISubmitResult IRHIDevice::submitBufferRegions( const RHICheckedBufferRegions& regions )
    {
        const RHISubmitResult result = updateBufferRegionsNative( regions );
        // 예산은 받은 갱신만 센다. `Busy` 는 아무것도 쓰지 않았고 부르는 쪽이 다음 프레임에 다시 낸다.
        // 장치를 묶기 전(기동 · 테스트 가짜)이면 셀 프레임이 없다.
        if ( result == RHISubmitResult::Accepted && _bResourceFrontBound != SW_FALSE )
            chargeUploadBytes( regions.getTotalBytes() );
        return result;
    }

    void IRHIDevice::queueBufferRegions( const RHICheckedBufferRegions& regions )
    {
        QueuedBufferUpload upload;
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
        ScopedLock<mutex> lock{ _queuedUploadMutex };
        _listQueuedUpload.push_back( std::move( upload ) );
    }

    void IRHIDevice::flushQueuedBufferUploads()
    {
        // 지난 비움이 clear 로 남긴 용량이 큐로 돌아가, 프레임마다 큐가 빈 벡터에서 다시 자라지 않는다.
        vector<QueuedBufferUpload>& listUpload = _listFlushingUpload;
        {
            ScopedLock<mutex> lock{ _queuedUploadMutex };
            if ( _listQueuedUpload.empty() )
                return;
            listUpload.swap( _listQueuedUpload );
        }
        // 하나가 `Busy` 면(스테이징이 바닥났다) 그것과 뒤의 것을 모두 남긴다. 같은 버퍼의 뒤 갱신이 앞 갱신보다 먼저 나가면 다음 프레임에 옛 내용이 덮는다.
        vector<QueuedBufferUpload> listKept;
        for ( QueuedBufferUpload& upload : listUpload )
        {
            if ( listKept.empty() == false )
            {
                listKept.push_back( std::move( upload ) );
                continue;
            }
            // 넣은 뒤 버퍼 크기가 바뀌지 않으므로 다시 본 검사는 늘 지난다. 놓은 버퍼의 갱신은 `removeBufferKind` 가 이미 뺐다.
            const uint32                  regionCount = static_cast<uint32>( upload._listRegion.size() );
            const RHICheckedBufferRegions regions     = RHICheckedBufferRegions::check( upload._buffer, findBufferAccessBytesNative( upload._buffer ), upload._bytes.data(), upload._bytes.size(),
                                                                                        upload._listRegion.data(), regionCount, "flushQueuedBufferUploads" );
            if ( regions.isEmpty() )
                continue;
            if ( _bResourceFrontBound != SW_FALSE )
                (void)routeBufferUpload( upload._buffer, "flushQueuedBufferUploads" ); // 프레임 시작의 렌더 스레드라 쓰는 것은 검사 구성의 내용 기록뿐이다
            if ( submitBufferRegions( regions ) == RHISubmitResult::Busy )
                listKept.push_back( std::move( upload ) );
        }
        listUpload.clear(); // 용량은 남긴다
        if ( listKept.empty() )
            return;
        // 남긴 것은 비우는 동안 새로 들어온 것보다 앞이다(넣은 순서).
        ScopedLock<mutex> lock{ _queuedUploadMutex };
        for ( QueuedBufferUpload& upload : _listQueuedUpload )
        {
            listKept.push_back( std::move( upload ) );
        }
        _listQueuedUpload.swap( listKept );
    }

    RHITransferSubmit IRHIDevice::submitTextureUpload( RHITextureHandle texture, const RHITextureUploadDesc& desc )
    {
        if ( acceptTextureTransfer( texture, "submitTextureUpload" ) == false || acceptTextureUpload( texture, "submitTextureUpload" ) == false )
            return RHITransferSubmit::rejected();
        RHITextureInfo                info{};
        const RHICheckedTextureUpload upload = RHICheckedTextureUpload::check( texture, describeTexture( texture, info ) ? &info : nullptr, desc, "submitTextureUpload" );
        return upload.isEmpty() ? RHITransferSubmit::rejected() : recordUploadedTexture( texture, upload.getTotalBytes(), submitTextureUploadNative( upload ) );
    }

    RHITransferSubmit IRHIDevice::submitTextureRegionUpload( RHITextureHandle texture, const RHITextureRegionUploadDesc& desc )
    {
        if ( acceptTextureTransfer( texture, "submitTextureRegionUpload" ) == false || acceptTextureUpload( texture, "submitTextureRegionUpload" ) == false )
            return RHITransferSubmit::rejected();
        RHITextureInfo                      info{};
        const RHICheckedTextureRegionUpload upload = RHICheckedTextureRegionUpload::check( texture, describeTexture( texture, info ) ? &info : nullptr, desc, "submitTextureRegionUpload" );
        return upload.isEmpty() ? RHITransferSubmit::rejected() : recordUploadedTexture( texture, upload.getSizeBytes(), submitTextureRegionUploadNative( upload ) );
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
        bool bRewrite = false;
        {
            ScopedLock<mutex> lock{ _uploadedTextureMutex };
            bRewrite = _uniqueUploadedTexture.count( texture ) != 0;
        }
        return acceptTextureUpload( texture, bRewrite, pWhat );
    }

    RHITransferSubmit IRHIDevice::recordUploadedTexture( RHITextureHandle texture, uint64 bytes, const RHITransferSubmit& submit )
    {
        // 받아들인 것만 내용으로 세고 예산에 센다(`Busy` · `Rejected` 는 올리지 않았다). `Busy` 를 세면 다른 스레드의 첫 업로드 재시도(`submitWhileBusy`)가 다시 쓰기로 거절된다.
        if ( submit.isAccepted() && _bResourceFrontBound != SW_FALSE )
        {
            {
                ScopedLock<mutex> lock{ _uploadedTextureMutex };
                (void)_uniqueUploadedTexture.insert( texture ); // 이미 있으면 다시 쓰기다
            }
            chargeUploadBytes( bytes );
        }
        return submit;
    }

    void IRHIDevice::removeUploadedTexture( RHITextureHandle texture )
    {
        ScopedLock<mutex> lock{ _uploadedTextureMutex };
        (void)_uniqueUploadedTexture.erase( texture ); // 올린 적 없는 텍스처(렌더 타깃)면 지울 것이 없다
    }

    RHITransferSubmit IRHIDevice::submitTextureReadback( RHITextureHandle texture, uint32 mip, uint32 arraySlice, RHITextureMipSpan& outLayout )
    {
        if ( acceptTextureTransfer( texture, "submitTextureReadback" ) == false )
            return RHITransferSubmit::rejected();
        if ( _bResourceFrontBound != SW_FALSE && acceptTextureReadback( texture, "submitTextureReadback" ) == false )
            return RHITransferSubmit::rejected();
        RHITextureInfo                  info{};
        const RHICheckedTextureReadback readback = RHICheckedTextureReadback::check( texture, describeTexture( texture, info ) ? &info : nullptr, mip, arraySlice, "submitTextureReadback" );
        if ( readback.isEmpty() )
            return RHITransferSubmit::rejected();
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
        BusyScope busy{ engine::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        if ( RHIShaderRequest::buildGraphicsStages( desc, _shaderTargetFormat, _startupCapabilities, outStages ) == false )
            return false;
        // 셰이더가 요구하는 장치 기능(SPIR-V capability · 단계의 저장 자원 쓰기)은 켠 기능 안이어야 한다 — 백엔드마다 따로 보지 않는다.
        const RHIDeviceFeatureMask required = outStages._vertex._requiredFeatures | outStages._pixel._requiredFeatures | outStages._geometry._requiredFeatures | outStages._hull._requiredFeatures |
                                              outStages._domain._requiredFeatures | outStages._compute._requiredFeatures;
        if ( RHIDeviceFeatureTable::validateEnabled( required, _startupCapabilities._deviceFeatures, "createPipelineState", desc._vertexShaderPath.c_str() ) == false )
            return false;
        if ( IRHIDeviceResourcesInternal::validateGroupShared( outStages._compute, _startupCapabilities, "createPipelineState", desc._computeShaderPath ) == false )
            return false;
        outStages._desc = desc; // 생성이 서술을 따로 받지 않게 스테이지가 들고 간다
        return true;
    }

    RHIPipelineStateHandle IRHIDevice::createPipelineState( const RHIResourceCreateKey&, const RHICompiledGraphicsStages& stages )
    {
        SW_ASSERT( _bResourceFrontBound != SW_FALSE );
        BusyScope                    busy{ engine::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() }; // 드라이버 링크 · 특수화도 컴파일 시간이다
        const RHIPipelineStateHandle pso = createPipelineStateNative( stages._desc, stages );
        RHIPipelineShaderInfo        info{};
        if ( stages._compute.isPresent() )
            info._groupSize = stages._compute._groupSize;
        for ( const RHICompiledShaderStage* pStage : { &stages._vertex, &stages._pixel, &stages._geometry, &stages._hull, &stages._domain } )
        {
            info._rootConstantBytes = MathUtil::max( info._rootConstantBytes, pStage->_rootConstantBytes );
        }
        recordPipelineShaderInfo( pso, info );
        return pso;
    }

    bool IRHIDevice::compileComputeStage( string_view shaderPath, string_view entryPoint, const vector<string>& listDefine, RHICompiledShaderStage& outStage ) const
    {
        if ( _bResourceFrontBound == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RHI.PipelineFrontUnbound", "createComputePipelineState before IRHIDevice::initialize bound the resource front - '%#'", shaderPath );
            return false;
        }
        if ( shaderPath.empty() ) // 빈 레코드를 등록하지 않는다(예전 다섯 백엔드와 같은 답)
            return false;
        BusyScope busy{ engine::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        if ( RHIShaderRequest::buildComputeStage( shaderPath, entryPoint, listDefine, _shaderTargetFormat, outStage ) == false )
            return false;
        if ( RHIDeviceFeatureTable::validateEnabled( outStage._requiredFeatures, _startupCapabilities._deviceFeatures, "createComputePipelineState", string( shaderPath ).c_str() ) == false )
            return false;
        return IRHIDeviceResourcesInternal::validateGroupShared( outStage, _startupCapabilities, "createComputePipelineState", shaderPath );
    }

    RHIPipelineStateHandle IRHIDevice::createComputePipelineState( const RHIResourceCreateKey&, const RHICompiledShaderStage& stage, string_view label )
    {
        SW_ASSERT( _bResourceFrontBound != SW_FALSE && stage.isPresent() ); // 앞단(`compileComputeStage`)이 성공한 스테이지만 온다
        BusyScope                    busy{ engine::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator() };
        const RHIPipelineStateHandle pso = createComputePipelineStateNative( stage, label );
        recordPipelineShaderInfo( pso, RHIPipelineShaderInfo{ stage._groupSize, stage._rootConstantBytes } );
        return pso;
    }

    RHIPipelineShaderInfo IRHIDevice::getPipelineShaderInfo( RHIPipelineStateHandle pso ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _pipelineShaderInfoMutex };
        const auto                     it = _mapPipelineShaderInfo.find( pso.getPacked() );
        return it != _mapPipelineShaderInfo.end() ? it->second : RHIPipelineShaderInfo{};
    }

    void IRHIDevice::recordPipelineShaderInfo( RHIPipelineStateHandle pso, const RHIPipelineShaderInfo& info )
    {
        if ( pso == nullptr )
            return;
        UniqueLock<shared_mutex> lock{ _pipelineShaderInfoMutex };
        _mapPipelineShaderInfo[pso.getPacked()] = info;
    }

    void IRHIDevice::removePipelineShaderInfo( RHIPipelineStateHandle pso )
    {
        UniqueLock<shared_mutex> lock{ _pipelineShaderInfoMutex };
        _mapPipelineShaderInfo.erase( pso.getPacked() );
    }
} // namespace sw
