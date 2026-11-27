/**
 * @file RHITextureMipLayout.h
 * @brief 텍스처 밉 배치 계산입니다: 밉 하나의 크기 · 행 바이트(`computeRHITextureMipLayout`, 되읽기 배치). 업로드의 밉 배치는 공용 입구가 푼다(`RHICheckedTextureUpload`).
 * @details 포맷 블록 표(`RHIFormatInfo.h`)를 읽으므로 서술체 묶음(`RHITypes.h`)에서 떼었다 — 업로드 · 되읽기를 하는 곳만 포함한다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/RHI/RHIFormat.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    /**
     * @brief 텍스처 밉 하나의 크기와 행 바이트를 계산합니다. 업로드(빈틈없는 행)와 읽기(readback)가 같은 배치를 씁니다.
     * @details BC 는 행 하나가 블록 한 줄(ceil(w/4) 블록)이고, 밉 크기가 4 미만이어도 블록 하나를 차지한다.
     * @return 포맷이 대상이 아니거나 크기가 0 이면 false 입니다.
     */
    inline bool computeRHITextureMipLayout( RHIFormat format, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan )
    {
        const RHIFormatBlockInfo info                = RHIFormatInfo::getBlockInfo( format );
        const bool               bInvalidBlockLayout = info._blockBytes == 0 || width == 0 || height == 0;
        if ( bInvalidBlockLayout )
            return false;
        const uint32 mipWidth  = ( width >> mip ) > 0 ? ( width >> mip ) : 1u;
        const uint32 mipHeight = ( height >> mip ) > 0 ? ( height >> mip ) : 1u;
        const uint32 blocksX   = MathUtil::divideAndRoundUp( mipWidth, info._blockWidth );
        const uint32 blocksY   = MathUtil::divideAndRoundUp( mipHeight, info._blockHeight );
        outSpan._pData         = nullptr;
        outSpan._offsetBytes   = 0;
        outSpan._rowBytes      = blocksX * info._blockBytes;
        outSpan._sizeBytes     = outSpan._rowBytes * blocksY;
        outSpan._width         = mipWidth;
        outSpan._height        = mipHeight;
        outSpan._mip           = mip;
        return true;
    }
} // namespace sw
