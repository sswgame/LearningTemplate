/**
 * @file RHICheckedTextureUpload.h
 * @brief 공용 입구가 바이트를 본 텍스처 업로드(전체 · 영역)입니다. 백엔드의 업로드(`…Native`)는 이 값만 받습니다.
 */
#pragma once
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHIConstants.h"

namespace sw
{
    /**
     * @class RHICheckedTextureUpload
     * @brief 면 하나에 밉 0 부터 차례로 올리는, 바이트가 모자라지 않은 업로드입니다(`IRHIResourceFactory::submitTextureUpload`). `check` 만 만듭니다.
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
     * @brief 밉 하나 · 면 하나 안의 사각형에 올리는, 바이트가 모자라지 않은 업로드입니다(`IRHIResourceFactory::submitTextureRegionUpload`). `check` 만 만듭니다.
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
} // namespace sw
