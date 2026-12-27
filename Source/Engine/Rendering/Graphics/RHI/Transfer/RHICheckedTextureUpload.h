/**
 * @file RHICheckedTextureUpload.h
 * @brief 공용 입구가 바이트를 본 텍스처 전송(업로드 전체 · 영역, 되읽기)입니다. 백엔드의 전송(`…Native`)은 이 값만 받습니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

namespace sw
{
    /**
     * @class RHICheckedTextureUpload
     * @brief 면 하나에 밉 0 부터 차례로 올리는, 바이트가 모자라지 않은 업로드입니다(`IRHIDevice::submitTextureUpload`). `check` 만 만듭니다.
     * @details 밉마다 행 바이트(블록 행)와 크기를 넘침 없이 셈한다(`ByteReader::tryMultiplyCounts`). BC 는 행 하나가 블록 한 줄이고 4 미만 밉도 블록 하나를 차지한다.
     *          백엔드는 이 밉 구간을 그대로 네이티브 배치(DX12 256 B 행 피치 풋프린트 · GL `UNPACK_ALIGNMENT` 1 …)로 옮긴다.
     */
    class SW_API RHICheckedTextureUpload
    {
    public:
        /**
         * @brief 올릴 수 있으면 업로드를 만듭니다. 아니면 @p pCaller 이름과 까닭을 `RHI.TextureUploadRejected` 로 남기고 빈 업로드입니다.
         * @param pInfo 대상 서술입니다. 산 텍스처가 아니면 nullptr 입니다.
         * @details 거절: 모르는 텍스처 · 깊이 · 블록 표가 없는 형식(Unknown), 면이 범위 밖, 텍스처보다 많은 밉, 데이터 없음 · 모자람, 32 비트를 넘는 밉 크기.
         */
        [[nodiscard]] static RHICheckedTextureUpload check( RHITextureHandle texture, const RHITextureInfo* pInfo, const RHITextureUploadDesc& desc, const utf8* pCaller );

        bool                     isEmpty() const { return _mipCount == 0; }
        RHITextureHandle         getTexture() const { return _texture; }
        const RHITextureInfo&    getInfo() const { return _info; }
        uint32                   getArraySlice() const { return _arraySlice; }
        uint32                   getMipCount() const { return _mipCount; }
        const RHITextureMipSpan& getMip( uint32 index ) const { return _arrMip[index]; }
        /** @brief 올리는 밉들의 바이트 합입니다. */
        uint64 getTotalBytes() const { return _totalBytes; }

    private:
        RHICheckedTextureUpload() = default;

    private:
        RHITextureHandle  _texture{ 0 };
        RHITextureInfo    _info{};
        uint32            _arraySlice{ 0 };
        uint32            _mipCount{ 0 };
        uint64            _totalBytes{ 0 };
        RHITextureMipSpan _arrMip[constant::render::kMaxTextureMipCount]{};
    };

    /**
     * @class RHICheckedTextureRegionUpload
     * @brief 밉 하나 · 면 하나 안의 사각형에 올리는, 바이트가 모자라지 않은 업로드입니다(`IRHIDevice::submitTextureRegionUpload`). `check` 만 만듭니다.
     * @details 비압축 컬러 형식만 받는다. 압축 블록 경계에 맞지 않는 사각형을 백엔드마다 다르게 자르지 않으려고 압축 형식은 거절한다.
     */
    class SW_API RHICheckedTextureRegionUpload
    {
    public:
        /**
         * @brief 올릴 수 있으면 업로드를 만듭니다. 아니면 @p pCaller 이름과 까닭을 `RHI.RegionUploadRejected` 로 남기고 빈 업로드입니다.
         * @details 거절: 모르는 텍스처 · 깊이 · 압축 · Unknown 형식, 범위 밖의 밉 · 면 · 사각형(더하기 넘침 포함), 빈 사각형, 데이터 없음 · 모자람.
         */
        [[nodiscard]] static RHICheckedTextureRegionUpload check( RHITextureHandle texture, const RHITextureInfo* pInfo, const RHITextureRegionUploadDesc& desc, const utf8* pCaller );

        bool                              isEmpty() const { return _rowBytes == 0; }
        RHITextureHandle                  getTexture() const { return _texture; }
        const RHITextureInfo&             getInfo() const { return _info; }
        const RHITextureRegionUploadDesc& getRegion() const { return _region; }
        /** @brief 빈틈없는 한 행의 바이트입니다(`_width × 픽셀 바이트`). */
        uint32 getRowBytes() const { return _rowBytes; }
        /** @brief 올리는 바이트(`getRowBytes() × _height`)입니다. 32 비트에 든다. */
        uint32 getSizeBytes() const { return _sizeBytes; }

    private:
        RHICheckedTextureRegionUpload() = default;

    private:
        RHITextureHandle           _texture{ 0 };
        RHITextureInfo             _info{};
        RHITextureRegionUploadDesc _region{};
        uint32                     _rowBytes{ 0 };
        uint32                     _sizeBytes{ 0 };
    };

    /**
     * @class RHICheckedTextureReadback
     * @brief 밉 하나 · 면 하나를 빈틈없는 행으로 읽는 되읽기입니다(`IRHIDevice::submitTextureReadback`). `check` 만 만듭니다.
     * @details 배치(`getLayout`)는 결과 바이트의 배치다. 깊이는 깊이 성분만 0..1 float32(`kRHIDepthReadbackFormat`)로 읽고, BC 는 블록 행이다. 백엔드는 이 배치를
     *          네이티브 복사(D3D12 풋프린트 · Vulkan `vkCmdCopyImageToBuffer` · WebGPU 256 B 행 · GL PBO)로 옮기고 밉 · 면 · 형식을 다시 보지 않는다.
     */
    class SW_API RHICheckedTextureReadback
    {
    public:
        /**
         * @brief 읽을 수 있으면 되읽기를 만듭니다. 아니면 @p pCaller 이름과 까닭을 `RHI.TextureReadbackRejected` 로 남기고 빈 되읽기입니다.
         * @param pInfo 원본 서술입니다. 산 텍스처가 아니면 nullptr 입니다.
         * @details 거절: 모르는 텍스처, 범위 밖의 밉 · 면, 블록 표가 없는 형식(Unknown), 32 비트를 넘는 밉 크기.
         */
        [[nodiscard]] static RHICheckedTextureReadback check( RHITextureHandle texture, const RHITextureInfo* pInfo, uint32 mip, uint32 arraySlice, const utf8* pCaller );

        bool                  isEmpty() const { return _layout._sizeBytes == 0; }
        RHITextureHandle      getTexture() const { return _texture; }
        const RHITextureInfo& getInfo() const { return _info; }
        uint32                getMip() const { return _layout._mip; }
        uint32                getArraySlice() const { return _arraySlice; }
        /** @brief 깊이 텍스처면 true 입니다(깊이 성분만 읽는다). */
        bool isDepth() const { return _info._bDepthStencil != SW_FALSE; }
        /** @brief 결과 바이트의 배치(밉 크기 · 빈틈없는 행 바이트 · 크기)입니다. */
        const RHITextureMipSpan& getLayout() const { return _layout; }

    private:
        RHICheckedTextureReadback() = default;

    private:
        RHITextureHandle  _texture{ 0 };
        RHITextureInfo    _info{};
        uint32            _arraySlice{ 0 };
        RHITextureMipSpan _layout{};
    };
} // namespace sw
