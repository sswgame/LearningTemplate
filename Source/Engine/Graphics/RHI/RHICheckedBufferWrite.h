/**
 * @file RHICheckedBufferWrite.h
 * @brief 공용 입구가 범위를 본 버퍼 쓰기(상수 버퍼 쓰기 · 구간 갱신)입니다. 백엔드의 쓰기(`…Native`)는 이 값만 받습니다.
 */
#pragma once
#include "Engine/Graphics/RHI/RHIBufferDesc.h"
#include "Engine/Graphics/RHI/RHIHandles.h"

namespace sw
{
    /**
     * @class RHICheckedBufferWrite
     * @brief 버퍼의 쓰기 칸 안에 드는 한 덩어리 쓰기입니다(`updateConstantBuffer` · `writeConstantBufferSlice`). `check` 만 만듭니다.
     * @details 백엔드는 범위를 다시 보지 않고 쓴다. 범위를 백엔드마다 보면 같은 입력이 DX12 · Vulkan 은 칸 크기로 잘리고 DX11 은 매핑 뒤를 덮었다.
     */
    class RHICheckedBufferWrite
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
     * @brief 모든 조각이 목적 버퍼 안에 드는 구간 갱신입니다(`updateStructuredBufferRegions` · `updateGeometryBufferRegions`). `check` 만 만듭니다.
     * @details 범위를 백엔드마다 보면 같은 입력이 Vulkan 은 잘라 쓰고, WebGPU · GL · DX11 은 그 조각을 버리고, DX12 는 범위 밖 `CopyBufferRegion` 을 그대로 기록했다.
     *          https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copybufferregion ·
     *          https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdCopyBuffer.html (VUID-vkCmdCopyBuffer-size-00116)
     */
    class RHICheckedBufferRegions
    {
    public:
        /**
         * @brief 조각마다 [_dstOffset, _dstOffset + _sizeBytes) 가 @p bufferBytes 안이면 갱신을 만듭니다. 하나라도 넘으면 @p pCaller 이름으로 오류를 남기고 빈 갱신입니다(넘는 조각만 빼지 않는다).
         * @details 핸들 0 · 조각 0 개는 할 일이 없는 빈 갱신이다. 조각이 있는데 원본이 없으면 오류다. @p bufferBytes 가 0 이면 놓은 핸들이라 알리지 않는다.
         */
        [[nodiscard]] static RHICheckedBufferRegions check( RHIBufferHandle buffer, uint64 bufferBytes, const void* pBaseSource, const RHIBufferCopyRegion* pRegions, uint32 regionCount,
                                                            const utf8* pCaller );

        bool                       isEmpty() const { return _regionCount == 0; }
        RHIBufferHandle            getBuffer() const { return _buffer; }
        uint32                     getRegionCount() const { return _regionCount; }
        const RHIBufferCopyRegion& getRegion( uint32 index ) const { return _pRegions[index]; }
        /** @brief 조각 @p index 의 원본 바이트입니다(원본 블롭 + `_srcOffset`). */
        const uint8* getRegionSource( uint32 index ) const { return _pBaseSource + _pRegions[index]._srcOffset; }

    private:
        RHICheckedBufferRegions() = default;

    private:
        RHIBufferHandle            _buffer{ 0 };
        const uint8*               _pBaseSource{ nullptr };
        const RHIBufferCopyRegion* _pRegions{ nullptr };
        uint32                     _regionCount{ 0 };
    };
} // namespace sw
