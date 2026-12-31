/**
 * @file RHICheckedBufferWrite.h
 * @brief 공용 입구가 범위를 본 버퍼 쓰기(상수 버퍼 쓰기 · 구간 갱신), 버퍼 간 · 되읽기 복사, UAV 배리어, 간접 인자입니다. 백엔드의 쓰기 · 복사(`…Native`)는 이 값만 받습니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"

namespace sw
{
    class IRHIDevice;
    class RHICheckedBufferFill;

    /// @brief 버퍼 구간 갱신 · 버퍼 복사가 받는 오프셋 · 크기 정렬(바이트)입니다. WebGPU 큐 쓰기 · `copyBufferToBuffer` 규칙을 다섯 백엔드에 같이 둔다
    ///        (https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer "bufferOffset ... multiple of 4", "size ... multiple of 4").
    constexpr uint32 kRHIBufferCopyAlignment = 4;

    /**
     * @class RHICheckedBufferWrite
     * @brief 버퍼의 쓰기 칸 안에 드는 한 덩어리 쓰기입니다(`updateConstantBuffer` · `writeConstantBufferSlice`). `check` 만 만듭니다.
     * @details 백엔드는 범위를 다시 보지 않고 쓴다. 범위를 백엔드마다 보면 같은 입력이 DX12 · Vulkan 은 칸 크기로 잘리고 DX11 은 매핑 뒤를 덮었다.
     */
    class SW_API RHICheckedBufferWrite
    {
    public:
        /**
         * @brief [@p offset, @p offset + @p size) 가 쓰기 칸(@p writableBytes 바이트) 안이면 쓰기를 만듭니다. 아니면 @p pCaller 이름으로 오류를 남기고 빈 쓰기입니다.
         * @details 핸들 0 · 크기 0 은 할 일이 없는 빈 쓰기다(알리지 않는다). @p writableBytes 가 0 이면 놓은 핸들이라 알리지 않는다(`copyBufferRegion` 과 같다).
         */
        [[nodiscard]] static RHICheckedBufferWrite check( RHIBufferHandle buffer, uint64 writableBytes, uint32 offset, const void* pData, uint32 size, const utf8* pCaller );

        bool            isEmpty() const { return _size == 0; }
        RHIBufferHandle getBuffer() const { return _buffer; }
        uint32          getOffset() const { return _offset; }
        const void*     getData() const { return _pData; }
        uint32          getSize() const { return _size; }
        /** @brief 오프셋부터 쓰기 칸 끝까지의 바이트입니다(`getSize` 이상). 쓰기를 정렬 단위로 늘리는 백엔드(DX11 16 B · WebGPU 4 B 꼬리)가 칸을 넘지 않는지 본다. */
        uint64 getCapacity() const { return _capacity; }

    private:
        RHICheckedBufferWrite() = default;

    private:
        RHIBufferHandle _buffer{ 0 };
        uint32          _offset{ 0 };
        uint32          _size{ 0 };
        uint64          _capacity{ 0 };
        const void*     _pData{ nullptr };
    };

    /**
     * @class RHICheckedBufferRegions
     * @brief 모든 조각이 목적 버퍼 안에 드는 구간 갱신입니다(`updateBufferRegions`). `check` 만 만듭니다.
     * @details 범위를 백엔드마다 보면 같은 입력이 Vulkan 은 잘라 쓰고, WebGPU · GL · DX11 은 그 조각을 버리고, DX12 는 범위 밖 `CopyBufferRegion` 을 그대로 기록했다.
     *          https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copybufferregion ·
     *          https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdCopyBuffer.html (VUID-vkCmdCopyBuffer-size-00116)
     */
    class SW_API RHICheckedBufferRegions
    {
    public:
        /**
         * @brief 조각마다 [_destinationOffset, _destinationOffset + _sizeBytes) 가 @p bufferBytes 안이고 [_sourceOffset, _sourceOffset + _sizeBytes) 가 @p sourceBytes 안이면 갱신을 만듭니다. 하나라도 넘으면 @p pCaller 이름으로 오류를 남기고 빈 갱신입니다(넘는 조각만 빼지 않는다).
         * @details 핸들 0 · 조각 0 개는 할 일이 없는 빈 갱신이다. 조각이 있는데 원본이 없으면 오류다. @p bufferBytes 가 0 이면 놓은 핸들이라 알리지 않는다.
         *          오프셋 · 크기가 `kRHIBufferCopyAlignment` 의 배수가 아닌 조각이 있으면 범위 밖과 같이 갱신 전체를 거절한다. WebGPU 만 버리고 다른 백엔드는 받던 입력을 다섯 백엔드가 같이 거절한다.
         */
        [[nodiscard]] static RHICheckedBufferRegions check( RHIBufferHandle buffer, uint64 bufferBytes, const void* pBaseSource, uint64 sourceBytes, const RHIBufferCopyRegion* pRegions,
                                                            uint32 regionCount, const utf8* pCaller );
        /** @brief 검사를 지난 채우기 @p fill 을, 본문이 채운 @p pFilled(`getTotalBytes` 바이트)를 원본으로 하는 구간 갱신으로 옮깁니다. */
        [[nodiscard]] static RHICheckedBufferRegions fromFill( const RHICheckedBufferFill& fill, const void* pFilled );

        bool                       isEmpty() const { return _regionCount == 0; }
        RHIBufferHandle            getBuffer() const { return _buffer; }
        uint32                     getRegionCount() const { return _regionCount; }
        const RHIBufferCopyRegion& getRegion( uint32 index ) const { return _pRegions[index]; }
        /** @brief 조각 @p index 의 원본 바이트입니다(원본 블롭 + `_sourceOffset`). */
        const uint8* getRegionSource( uint32 index ) const { return _pBaseSource + _pRegions[index]._sourceOffset; }
        /** @brief 조각 크기의 합(바이트)입니다. 프레임 업로드 예산(`IRHIDevice::UploadBudget`)이 센다. */
        uint64 getTotalBytes() const { return _totalBytes; }
        /**
         * @brief 조각 원본을 @p pDestination 에 차례로 빈틈없이 모읍니다(`getTotalBytes` 바이트). 조각은 앞 조각 크기의 합 자리에 놓인다.
         * @details 크기가 `kRHIBufferCopyAlignment` 의 배수라(`check`) 그 자리도 정렬된다. 스테이징 하나에 모아 한 번에 복사하는 백엔드 · 미룬 갱신 줄이 쓴다.
         */
        void packTo( uint8* pDestination ) const { packRangeTo( pDestination, 0, _totalBytes ); }
        /** @brief `packTo` 가 쓰는 바이트 가운데 [@p begin, @p end) 만 제자리에 씁니다. 겹치지 않는 범위끼리는 여러 스레드가 함께 불러도 된다. */
        void packRangeTo( uint8* pDestination, uint64 begin, uint64 end ) const;

    private:
        RHICheckedBufferRegions() = default;

    private:
        RHIBufferHandle            _buffer{ 0 };
        const uint8*               _pBaseSource{ nullptr };
        const RHIBufferCopyRegion* _pRegions{ nullptr };
        uint64                     _totalBytes{ 0 };
        uint32                     _regionCount{ 0 };
    };

    /**
     * @class RHICheckedBufferFill
     * @brief 채우는 본문으로 쓰는, 모든 조각이 버퍼 안에 드는 갱신입니다(`IRHIDevice::fillBufferRegions`). `check` 만 만듭니다.
     */
    class SW_API RHICheckedBufferFill
    {
    public:
        /**
         * @brief 조각마다 목적 구간이 @p bufferBytes 안이고 정렬됐으며, `_sourceOffset` 이 앞 조각 크기의 합이고, @p fill 이 묶였으면 갱신을 만듭니다. 하나라도 아니면 @p pCaller 이름으로 오류를 남기고 빈 갱신입니다.
         * @details 본문은 조각을 빈틈없이 이은 바이트를 채운다. 빈틈이 있으면 본문이 쓴 자리와 백엔드가 복사하는 자리가 어긋나 거절한다.
         *          핸들 0 · 조각 0 개는 할 일이 없는 빈 갱신이다. @p bufferBytes 가 0 이면 놓은 핸들이라 알리지 않는다. @p pRegions · @p fill 은 이 갱신보다 오래 살아야 한다.
         */
        [[nodiscard]] static RHICheckedBufferFill check( RHIBufferHandle buffer, uint64 bufferBytes, const RHIBufferCopyRegion* pRegions, uint32 regionCount, const RHIBufferFillDelegate& fill,
                                                         const utf8* pCaller );

        bool                       isEmpty() const { return _regionCount == 0; }
        RHIBufferHandle            getBuffer() const { return _buffer; }
        uint32                     getRegionCount() const { return _regionCount; }
        const RHIBufferCopyRegion* getRegions() const { return _pRegions; }
        /** @brief 조각 크기의 합(바이트)이고, 본문이 채우는 크기입니다. */
        uint64 getTotalBytes() const { return _totalBytes; }
        /** @brief 본문을 불러 @p pDestination 에 `getTotalBytes` 바이트를 채웁니다. 잠금을 쥐지 않고 부른다(본문은 병렬 작업을 낼 수 있다). */
        void fill( void* pDestination ) const { ( *_pFill )( pDestination ); }

    private:
        RHICheckedBufferFill() = default;

    private:
        RHIBufferHandle              _buffer{ 0 };
        const RHIBufferFillDelegate* _pFill{ nullptr };
        const RHIBufferCopyRegion*   _pRegions{ nullptr };
        uint64                       _totalBytes{ 0 };
        uint32                       _regionCount{ 0 };
    };

    /**
     * @class RHICheckedBufferReadback
     * @brief 원본 버퍼 앞부분을 되읽기 버퍼 앞부분으로 옮기는, 두 버퍼 안에 드는 복사입니다(`IRHICommandList::copyBufferToReadback`). `check` 만 만듭니다.
     * @details 복사 크기는 `kRHIBufferCopyAlignment` 의 배수로 올린다. WebGPU `copyBufferToBuffer` 는 크기가 4 의 배수가 아니면 명령 묶음 전체를 버리고, 다른 백엔드는 그대로 옮긴다
     *          (https://developer.mozilla.org/en-US/docs/Web/API/GPUCommandEncoder/copyBufferToBuffer "size ... multiples of 4").
     *          그래서 올린 크기가 두 버퍼 안에 들 때만 받는다. 읽는 쪽(`readReadbackBuffer`)은 요청한 크기만 읽는다.
     */
    class SW_API RHICheckedBufferReadback
    {
    public:
        /**
         * @brief 4 의 배수로 올린 @p sizeBytes 가 두 버퍼 안이면 복사를 만듭니다. 아니면 @p pCaller 이름으로 `RHI.CopyBufferToReadbackOutside` 를 남기고 빈 복사입니다.
         * @details 핸들 0 · 크기 0 은 할 일이 없는 빈 복사다. 바이트 수가 0 이면 놓은 핸들이라 알리지 않는다(`copyBufferRegion` 과 같다). 같은 버퍼는 거절한다.
         */
        [[nodiscard]] static RHICheckedBufferReadback check( RHIBufferHandle source, uint64 sourceBytes, RHIBufferHandle readback, uint64 readbackBytes, uint32 sizeBytes, const utf8* pCaller );

        bool            isEmpty() const { return _copyBytes == 0; }
        RHIBufferHandle getSource() const { return _source; }
        RHIBufferHandle getReadback() const { return _readback; }
        /** @brief 옮기는 바이트(요청 크기를 `kRHIBufferCopyAlignment` 로 올린 값)입니다. 두 버퍼 안이다. */
        uint32 getCopyBytes() const { return _copyBytes; }

    private:
        RHICheckedBufferReadback() = default;

    private:
        RHIBufferHandle _source{ 0 };
        RHIBufferHandle _readback{ 0 };
        uint32          _copyBytes{ 0 };
    };

    /**
     * @class RHICheckedBufferCopy
     * @brief 서로 다른 두 버퍼 안에 드는, 4 바이트로 맞춘 버퍼 간 복사입니다(`IRHICommandList::copyBufferRegion`). `check` 만 만듭니다.
     * @details 범위 밖 복사를 백엔드마다 다루면 Vulkan(하위 할당)은 이웃 버퍼를 조용히 덮고 GL 은 그 복사만, WebGPU 는 명령 묶음 전체를 버린다.
     *          정렬도 WebGPU 만 보던 것을 다섯 백엔드가 같이 거절한다(`RHICheckedBufferRegions` 와 같다).
     *          https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdCopyBuffer.html (VUID-vkCmdCopyBuffer-size-00115 · 00116) ·
     *          https://www.w3.org/TR/webgpu/#dom-gpucommandencoder-copybuffertobuffer
     */
    class SW_API RHICheckedBufferCopy
    {
    public:
        /**
         * @brief 두 구간이 각 버퍼 안이고 오프셋 · 크기가 `kRHIBufferCopyAlignment` 의 배수면 복사를 만듭니다. 아니면 @p pCaller 이름으로 오류를 남기고 빈 복사입니다.
         * @details 핸들 0 · 크기 0 · 같은 버퍼(겹칠 수 있어 DX12 · Vulkan 은 미정의)는 알리지 않는 빈 복사다. 바이트 수가 0 이면 놓은 핸들이라 알리지 않는다.
         */
        [[nodiscard]] static RHICheckedBufferCopy check( RHIBufferHandle destination, uint64 destinationBytes, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceBytes, uint64 sourceOffset,
                                                         uint64 sizeBytes, const utf8* pCaller );
        /** @brief 검사를 지난 되읽기 복사를 두 버퍼 앞(오프셋 0)의 구간 복사로 옮깁니다. 크기는 이미 정렬 배수이고 두 버퍼 안이다. */
        [[nodiscard]] static RHICheckedBufferCopy fromReadback( const RHICheckedBufferReadback& readback );

        bool            isEmpty() const { return _sizeBytes == 0; }
        RHIBufferHandle getDestination() const { return _destination; }
        uint64          getDestinationOffset() const { return _destinationOffset; }
        RHIBufferHandle getSource() const { return _source; }
        uint64          getSourceOffset() const { return _sourceOffset; }
        uint64          getSizeBytes() const { return _sizeBytes; }

    private:
        RHICheckedBufferCopy() = default;

    private:
        RHIBufferHandle _destination{ 0 };
        RHIBufferHandle _source{ 0 };
        uint64          _destinationOffset{ 0 };
        uint64          _sourceOffset{ 0 };
        uint64          _sizeBytes{ 0 };
    };

    /**
     * @class RHICheckedUAVBarrier
     * @brief UAV 를 가진 살아 있는 버퍼의 UAV 배리어입니다(`IRHICommandList::uavBarrier`). `check` 만 만듭니다.
     * @details 무효 핸들을 DX12 · Vulkan 은 조용히 건너뛰고 DX11 · GL · WebGPU 는 보지도 않아서 공용 입구가 한 번 거른다.
     */
    class SW_API RHICheckedUAVBarrier
    {
    public:
        /** @brief @p buffer 가 @p pDevice 에서 @p allowed 종류면 배리어를 만듭니다. 핸들 0 · 놓은 핸들 · 다른 종류는 장치가 알리고, 장치가 없으면 그냥 빈 배리어입니다. */
        [[nodiscard]] static RHICheckedUAVBarrier check( const IRHIDevice* pDevice, RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pCaller );

        bool            isEmpty() const { return _buffer == nullptr; }
        RHIBufferHandle getBuffer() const { return _buffer; }

    private:
        RHICheckedUAVBarrier() = default;

    private:
        RHIBufferHandle _buffer{ 0 };
    };

    /**
     * @class RHICheckedIndirectArgs
     * @brief 인자 버퍼 · 개수 버퍼 안에 드는 간접 그리기 · 디스패치 인자입니다(`drawIndirect` · `drawIndexedIndirect` · `dispatchIndirect`). `check` 만 만듭니다.
     * @details 범위 밖 인자는 Vulkan 에서 정의되지 않은 동작, DX12 `ExecuteIndirect` 에서 장치 제거, WebGPU 에서 명령 묶음 전체 무효라 복사(`copyBufferRegion`)처럼 공용 입구가 거절한다.
     *          언리얼 RHIValidation 의 간접 인자 검사(오프셋 정렬 · 인자 버퍼 크기)와 같은 자리다.
     *          https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdDrawIndirect.html (VUID-vkCmdDrawIndirect-offset-02710 · drawCount-00488) ·
     *          https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdDrawIndirectCount.html (VUID-vkCmdDrawIndirectCount-countBufferOffset-02716)
     */
    class SW_API RHICheckedIndirectArgs
    {
    public:
        /** @brief 개수 버퍼가 읽는 바이트(uint32 하나)입니다. */
        static constexpr uint32 kCountBytes = 4;

        /**
         * @brief [@p argumentOffset, @p argumentOffset + @p commandCount * @p commandBytes) 가 인자 버퍼 안이고, 개수 버퍼가 있으면 그 uint32 도 개수 버퍼 안이며,
         *        두 오프셋이 `kRHIBufferCopyAlignment` 의 배수면 인자를 만듭니다. 아니면 @p pCaller 이름으로 오류를 남기고 빈 인자입니다.
         * @details 핸들 0 · 커맨드 0 개는 할 일이 없는 빈 인자다. 바이트 수가 0 이면 놓은 핸들이라 알리지 않는다(`copyBufferRegion` 과 같다).
         *          개수 버퍼가 있어도 인자 버퍼는 @p commandCount(상한) 개를 담아야 한다(GPU 가 적는 개수는 CPU 가 모른다).
         */
        [[nodiscard]] static RHICheckedIndirectArgs check( RHIBufferHandle argumentBuffer, uint64 argumentBytes, uint32 argumentOffset, uint32 commandCount, uint32 commandBytes,
                                                           RHIBufferHandle countBuffer, uint64 countBytes, uint32 countOffset, const utf8* pCaller );

        bool            isEmpty() const { return _commandCount == 0; }
        RHIBufferHandle getArgumentBuffer() const { return _argumentBuffer; }
        uint32          getArgumentOffset() const { return _argumentOffset; }
        uint32          getCommandCount() const { return _commandCount; }
        RHIBufferHandle getCountBuffer() const { return _countBuffer; }
        uint32          getCountOffset() const { return _countOffset; }

    private:
        RHICheckedIndirectArgs() = default;

    private:
        RHIBufferHandle _argumentBuffer{ 0 };
        RHIBufferHandle _countBuffer{ 0 };
        uint32          _argumentOffset{ 0 };
        uint32          _commandCount{ 0 };
        uint32          _countOffset{ 0 };
    };
} // namespace sw
