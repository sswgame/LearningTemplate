#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"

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

            static void report( const utf8* pCaller, RHITextureHandle sourceTexture, RHITextureHandle destinationTexture, const utf8* pWhat, const utf8* pProblem )
            {
                SW_LOG_ERROR_ID( "RHI.BlitNotAllowed", "%#: blit %# -> %# is not allowed - %# is %#; skipped", pCaller, sourceTexture.getPacked(), destinationTexture.getPacked(), pWhat, pProblem );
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

    bool RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat source, RHIFormat destination )
    {
        const bool bRGBAToBGRA = source == RHIFormat::R8G8B8A8_UNORM && destination == RHIFormat::B8G8R8A8_UNORM;
        const bool bBGRAToRGBA = source == RHIFormat::B8G8R8A8_UNORM && destination == RHIFormat::R8G8B8A8_UNORM;
        return bRGBAToBGRA || bBGRAToRGBA;
    }

    bool RHICheckedTextureBlit::isFormatPairAllowed( RHIFormat source, RHIFormat destination, bool bChannelSwizzle )
    {
        return source == destination || ( bChannelSwizzle && isChannelSwizzlePair( source, destination ) );
    }

    RHIFormat RHICheckedTextureBlit::findCopyableFormat( RHIFormat preferred, RHIFormat destination, bool bChannelSwizzle )
    {
        if ( isFormatPairAllowed( preferred, destination, bChannelSwizzle ) || isChannelSwizzlePair( preferred, destination ) == false )
            return preferred;
        return destination;
    }

    RHICheckedTextureBlit RHICheckedTextureBlit::check( RHITextureHandle sourceTexture, const RHITextureInfo* pSourceInfo, RHITextureHandle destinationTexture, const RHITextureInfo* pDestinationInfo, bool bChannelSwizzle,
                                                        const utf8* pCaller )
    {
        using Internal = RHICheckedTextureBlitInternal;
        RHICheckedTextureBlit blit;
        if ( sourceTexture == destinationTexture )
        {
            Internal::report( pCaller, sourceTexture, destinationTexture, "the destination", "the source itself" );
            return blit;
        }
        if ( const utf8* pProblem = Internal::findSideProblem( pSourceInfo ) )
        {
            Internal::report( pCaller, sourceTexture, destinationTexture, "the source", pProblem );
            return blit;
        }
        if ( const utf8* pProblem = Internal::findSideProblem( pDestinationInfo ) )
        {
            Internal::report( pCaller, sourceTexture, destinationTexture, "the destination", pProblem );
            return blit;
        }
        if ( pDestinationInfo->_sampleCount != 1 )
        {
            Internal::report( pCaller, sourceTexture, destinationTexture, "the destination", "a multisample texture" );
            return blit;
        }
        // 리졸브는 채널 순서를 바꾸지 못한다.
        const bool bResolve       = pSourceInfo->_sampleCount != 1;
        const bool bFormatAllowed = isFormatPairAllowed( pSourceInfo->_format, pDestinationInfo->_format, bChannelSwizzle && bResolve == false );
        const bool bSameSize      = pSourceInfo->_width == pDestinationInfo->_width && pSourceInfo->_height == pDestinationInfo->_height;
        if ( bFormatAllowed == false || bSameSize == false )
        {
            SW_LOG_ERROR_ID( "RHI.BlitNotAllowed",
                             "%#: blit %# -> %# needs the same size and the same format (or RGBA8 <-> BGRA8 where the device swizzles: %#) (format %# %#x%# -> format %# %#x%#); skipped", pCaller,
                             sourceTexture.getPacked(), destinationTexture.getPacked(), bChannelSwizzle, static_cast<uint32>( pSourceInfo->_format ), pSourceInfo->_width, pSourceInfo->_height,
                             static_cast<uint32>( pDestinationInfo->_format ), pDestinationInfo->_width, pDestinationInfo->_height );
            return blit;
        }
        blit._source          = sourceTexture;
        blit._destination     = destinationTexture;
        blit._format          = pSourceInfo->_format;
        blit._width           = pSourceInfo->_width;
        blit._height          = pSourceInfo->_height;
        blit._bChannelSwizzle = pSourceInfo->_format != pDestinationInfo->_format ? SW_TRUE : SW_FALSE;
        blit._bResolve        = bResolve ? SW_TRUE : SW_FALSE;
        return blit;
    }
} // namespace sw
