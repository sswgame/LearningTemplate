#include "pch.h"

#include "Engine/Graphics/RHI/RHICheckedTextureBlit.h"

namespace sw
{
    namespace
    {
        struct RHICheckedTextureBlitInternal
        {
            /** @brief 블릿 한쪽이 받을 수 있는 텍스처면 nullptr, 아니면 까닭입니다. */
            static const utf8* findSideProblem( const RHITextureInfo* pInfo )
            {
                if ( pInfo == nullptr )
                    return "not a live texture";
                if ( pInfo->_dimension != RHITextureDimension::Texture2D || pInfo->_arraySize != 1 )
                    return "not a single Texture2D";
                if ( pInfo->_bDepthStencil != SW_FALSE )
                    return "a depth texture";
                if ( pInfo->_bRenderTarget == SW_FALSE )
                    return "not a color render target";
                return nullptr;
            }

            static void report( const utf8* pCaller, RHITextureHandle src, RHITextureHandle dst, const utf8* pWhat, const utf8* pProblem )
            {
                SW_LOG_ERROR_ID( "RHI.BlitNotAllowed", "%#: blit %# -> %# is not allowed - %# is %#; skipped", pCaller, src.getPacked(), dst.getPacked(), pWhat, pProblem );
            }
        };
    } // namespace

    RHITextureInfo RHICheckedTextureBlit::makeBackBufferInfo( RHIFormat format, uint32 width, uint32 height )
    {
        RHITextureInfo info{};
        info._format        = format;
        info._width         = width;
        info._height        = height;
        info._mipLevels     = 1;
        info._arraySize     = 1;
        info._bRenderTarget = SW_TRUE;
        return info;
    }

    RHICheckedTextureBlit RHICheckedTextureBlit::check( RHITextureHandle src, const RHITextureInfo* pSrcInfo, RHITextureHandle dst, const RHITextureInfo* pDstInfo, const utf8* pCaller )
    {
        using Internal = RHICheckedTextureBlitInternal;
        RHICheckedTextureBlit blit;
        if ( src == dst )
        {
            Internal::report( pCaller, src, dst, "the destination", "the source itself" );
            return blit;
        }
        if ( const utf8* pProblem = Internal::findSideProblem( pSrcInfo ) )
        {
            Internal::report( pCaller, src, dst, "the source", pProblem );
            return blit;
        }
        if ( const utf8* pProblem = Internal::findSideProblem( pDstInfo ) )
        {
            Internal::report( pCaller, src, dst, "the destination", pProblem );
            return blit;
        }
        if ( pSrcInfo->_format != pDstInfo->_format || pSrcInfo->_width != pDstInfo->_width || pSrcInfo->_height != pDstInfo->_height )
        {
            SW_LOG_ERROR_ID( "RHI.BlitNotAllowed", "%#: blit %# -> %# needs the same format and size (format %# %#x%# -> format %# %#x%#); skipped", pCaller, src.getPacked(), dst.getPacked(),
                             static_cast<uint32>( pSrcInfo->_format ), pSrcInfo->_width, pSrcInfo->_height, static_cast<uint32>( pDstInfo->_format ), pDstInfo->_width, pDstInfo->_height );
            return blit;
        }
        blit._src    = src;
        blit._dst    = dst;
        blit._format = pSrcInfo->_format;
        blit._width  = pSrcInfo->_width;
        blit._height = pSrcInfo->_height;
        return blit;
    }
} // namespace sw
