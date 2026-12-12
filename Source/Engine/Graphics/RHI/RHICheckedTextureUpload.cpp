#include "pch.h"

#include "Engine/Graphics/RHI/RHICheckedTextureUpload.h"

#include "Core/Serialization/ByteReader.h"

#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    namespace
    {
        struct RHICheckedTextureUploadInternal
        {
            static constexpr uint64 kMaxUint32 = ~uint32{ 0 };

            /** @brief 밉 @p mip 의 크기 · 블록 행 바이트를 넘침 없이 셉니다. 32 비트를 넘으면 false 입니다. */
            static bool computeMip( const RHIFormatBlockInfo& block, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan )
            {
                const uint32 mipWidth  = MathUtil::max( width >> mip, 1u );
                const uint32 mipHeight = MathUtil::max( height >> mip, 1u );
                uint64       rowBytes  = 0;
                uint64       sizeBytes = 0;
                const bool   bFits     = ByteReader::tryMultiplyCounts( { MathUtil::divideAndRoundUp( mipWidth, block._blockWidth ), block._blockBytes }, rowBytes ) &&
                                   ByteReader::tryMultiplyCounts( { rowBytes, MathUtil::divideAndRoundUp( mipHeight, block._blockHeight ) }, sizeBytes ) && sizeBytes <= kMaxUint32;
                if ( bFits == false )
                    return false;
                outSpan._rowBytes  = static_cast<uint32>( rowBytes );
                outSpan._sizeBytes = static_cast<uint32>( sizeBytes );
                outSpan._width     = mipWidth;
                outSpan._height    = mipHeight;
                outSpan._mip       = mip;
                return true;
            }
        };
    } // namespace

    RHICheckedTextureUpload RHICheckedTextureUpload::check( RHITextureHandle texture, const RHITextureInfo* pInfo, const RHITextureUploadDesc& desc, const utf8* pCaller )
    {
        using Internal = RHICheckedTextureUploadInternal;
        RHICheckedTextureUpload upload;
        if ( pInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.TextureUploadRejected", "%#: %# is not a live texture", pCaller, texture.getPacked() );
            return upload;
        }
        const RHIFormatBlockInfo block = RHIFormatInfo::getBlockInfo( pInfo->_format );
        if ( pInfo->_bDepthStencil != SW_FALSE || block._blockBytes == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.TextureUploadRejected", "%#: texture %# has format %# (depth or no texel blocks) - only color formats are uploaded", pCaller, texture.getPacked(),
                             static_cast<uint32>( pInfo->_format ) );
            return upload;
        }
        const uint32 mipCount         = desc._mipLevels == 0 ? pInfo->_mipLevels : desc._mipLevels;
        const bool   bMipCountInvalid = mipCount == 0 || mipCount > pInfo->_mipLevels || mipCount > constant::render::kMaxTextureMipCount;
        if ( desc._arraySlice >= pInfo->_arraySize || bMipCountInvalid )
        {
            SW_LOG_ERROR_ID( "RHI.TextureUploadRejected", "%#: slice %# of %#, %# mips of %# is out of range for texture %#", pCaller, desc._arraySlice, pInfo->_arraySize, mipCount, pInfo->_mipLevels,
                             texture.getPacked() );
            return upload;
        }
        if ( desc._pData == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.TextureUploadRejected", "%#: no data for texture %#", pCaller, texture.getPacked() );
            return upload;
        }
        const uint8* const pBase  = static_cast<const uint8*>( desc._pData );
        uint64             offset = 0;
        for ( uint32 mip = 0; mip < mipCount; ++mip )
        {
            RHITextureMipSpan& span = upload._arrMip[mip];
            if ( Internal::computeMip( block, pInfo->_width, pInfo->_height, mip, span ) == false || offset + span._sizeBytes > desc._sizeBytes )
            {
                SW_LOG_ERROR_ID( "RHI.TextureUploadRejected", "%#: %# bytes do not hold mip %# of the %#x%# texture %# (format %#, %# mips)", pCaller, desc._sizeBytes, mip, pInfo->_width, pInfo->_height,
                                 texture.getPacked(), static_cast<uint32>( pInfo->_format ), mipCount );
                return RHICheckedTextureUpload{};
            }
            span._pData       = pBase + offset;
            span._offsetBytes = static_cast<uint32>( offset ); // offset + 크기가 desc._sizeBytes(32 비트) 이하다
            offset += span._sizeBytes;
        }
        upload._texture    = texture;
        upload._info       = *pInfo;
        upload._arraySlice = desc._arraySlice;
        upload._mipCount   = mipCount;
        upload._totalBytes = offset;
        return upload;
    }

    RHICheckedTextureRegionUpload RHICheckedTextureRegionUpload::check( RHITextureHandle texture, const RHITextureInfo* pInfo, const RHITextureRegionUploadDesc& desc, const utf8* pCaller )
    {
        RHICheckedTextureRegionUpload upload;
        if ( pInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.RegionUploadRejected", "%#: %# is not a live texture", pCaller, texture.getPacked() );
            return upload;
        }
        const uint32 bytesPerPixel = pInfo->_bDepthStencil != SW_FALSE ? 0u : RHIFormatInfo::getBytesPerPixel( pInfo->_format );
        if ( bytesPerPixel == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.RegionUploadRejected", "%#: format %# is compressed, depth or unknown", pCaller, static_cast<uint32>( pInfo->_format ) );
            return upload;
        }
        const bool bInvalidUploadRegion = desc._mip >= pInfo->_mipLevels || desc._arraySlice >= pInfo->_arraySize || desc._width == 0 || desc._height == 0;
        if ( bInvalidUploadRegion )
        {
            SW_LOG_ERROR_ID( "RHI.RegionUploadRejected", "%#: mip %# of %#, slice %# of %#, or an empty %#x%# region", pCaller, desc._mip, pInfo->_mipLevels, desc._arraySlice, pInfo->_arraySize, desc._width,
                             desc._height );
            return upload;
        }
        const uint32 mipWidth  = MathUtil::max( pInfo->_width >> desc._mip, 1u );
        const uint32 mipHeight = MathUtil::max( pInfo->_height >> desc._mip, 1u );
        // 더하기가 넘치지 않게 뺄셈으로 비교한다(x + width 가 uint32 를 넘으면 안쪽으로 보인다).
        const bool bInsideX = desc._x < mipWidth && desc._width <= mipWidth - desc._x;
        const bool bInsideY = desc._y < mipHeight && desc._height <= mipHeight - desc._y;
        if ( bInsideX == false || bInsideY == false )
        {
            SW_LOG_ERROR_ID( "RHI.RegionUploadRejected", "%#: region (%#,%# %#x%#) is outside the %#x%# mip %#", pCaller, desc._x, desc._y, desc._width, desc._height, mipWidth, mipHeight, desc._mip );
            return upload;
        }
        uint64     rowBytes  = 0;
        uint64     sizeBytes = 0;
        const bool bFits     = ByteReader::tryMultiplyCounts( { desc._width, bytesPerPixel }, rowBytes ) && ByteReader::tryMultiplyCounts( { rowBytes, desc._height }, sizeBytes ) &&
                           sizeBytes <= RHICheckedTextureUploadInternal::kMaxUint32;
        const bool bSourceTooSmall = desc._pData == nullptr || desc._sizeBytes < sizeBytes;
        if ( bFits == false || bSourceTooSmall )
        {
            SW_LOG_ERROR_ID( "RHI.RegionUploadRejected", "%#: %# bytes for %# rows of %# bytes", pCaller, desc._sizeBytes, desc._height, rowBytes );
            return upload;
        }
        upload._texture   = texture;
        upload._info      = *pInfo;
        upload._region    = desc;
        upload._rowBytes  = static_cast<uint32>( rowBytes );
        upload._sizeBytes = static_cast<uint32>( sizeBytes );
        return upload;
    }

    RHICheckedTextureReadback RHICheckedTextureReadback::check( RHITextureHandle texture, const RHITextureInfo* pInfo, uint32 mip, uint32 arraySlice, const utf8* pCaller )
    {
        RHICheckedTextureReadback readback;
        if ( pInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.TextureReadbackRejected", "%#: %# is not a live texture", pCaller, texture.getPacked() );
            return readback;
        }
        if ( mip >= pInfo->_mipLevels || arraySlice >= pInfo->_arraySize )
        {
            SW_LOG_ERROR_ID( "RHI.TextureReadbackRejected", "%#: mip %# / slice %# is out of range (%# mips, %# slices) for texture %#", pCaller, mip, arraySlice, pInfo->_mipLevels, pInfo->_arraySize,
                             texture.getPacked() );
            return readback;
        }
        // 깊이는 백엔드가 고른 네이티브 형식(D24S8 · D32 · typeless)과 상관없이 깊이 성분만 float32 로 낸다.
        const RHIFormat          layoutFormat = pInfo->_bDepthStencil != SW_FALSE ? kRHIDepthReadbackFormat : pInfo->_format;
        const RHIFormatBlockInfo block        = RHIFormatInfo::getBlockInfo( layoutFormat );
        const bool               bNoTexels    = block._blockBytes == 0 || pInfo->_width == 0 || pInfo->_height == 0;
        if ( bNoTexels || RHICheckedTextureUploadInternal::computeMip( block, pInfo->_width, pInfo->_height, mip, readback._layout ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.TextureReadbackRejected", "%#: format %# (%#x%# mip %#) of texture %# has no readable layout", pCaller, static_cast<uint32>( pInfo->_format ), pInfo->_width,
                             pInfo->_height, mip, texture.getPacked() );
            return RHICheckedTextureReadback{};
        }
        readback._texture    = texture;
        readback._info       = *pInfo;
        readback._arraySlice = arraySlice;
        return readback;
    }
} // namespace sw
