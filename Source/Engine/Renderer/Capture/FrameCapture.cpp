#include "pch.h"

#include "Engine/Renderer/Capture/FrameCapture.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/RHI/RHICheckedTextureBlit.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        struct FrameCaptureInternal
        {
            /** @brief 화면 형식(BGRA8)으로 읽은 바이트를 계약 배치(RGBA8)로 되돌린다 — 읽는 쪽은 한 배치만 안다. */
            static void restoreContractChannelOrder( RHIFormat format, vector<uint8>& inoutBytes )
            {
                if ( RHICheckedTextureBlit::isChannelSwizzlePair( format, constant::render::kBackBufferFormat ) == false )
                    return;
                constexpr size_t kTexelBytes = 4;
                for ( size_t offset = 0; offset + kTexelBytes <= inoutBytes.size(); offset += kTexelBytes )
                {
                    const uint8 first      = inoutBytes[offset];
                    inoutBytes[offset]     = inoutBytes[offset + 2];
                    inoutBytes[offset + 2] = first;
                }
            }
        };
    } // namespace

    // 로그 머리는 렌더러와 같게 둔다(로그를 읽는 스크립트와 사람이 같은 이름으로 찾는다).
    FrameCapture::FrameCapture( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline )
        : _pDevice{ pDevice }
        , _mainPool{ mainPool }
        , _pipeline{ pipeline }
        , _texture{}
        , _outputWidth{ 0 }
        , _outputHeight{ 0 }
        , _exchangeFormat{ RHIFormat::Unknown }
        , _format{ constant::render::kBackBufferFormat }
        , _bEnabled{ SW_FALSE }
        , _bChannelSwizzle{ SW_FALSE }
        , _bMismatchLogged{ 0 }
    {
    }

    void FrameCapture::setPresentEnabled( bool bEnabled )
    {
        _bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        if ( bEnabled )
        {
            ensurePresent( _outputWidth, _outputHeight, _exchangeFormat );
            return;
        }
        releasePresent();
    }

    void FrameCapture::ensurePresent( uint32 outputWidth, uint32 outputHeight, RHIFormat exchangeFormat )
    {
        _outputWidth    = outputWidth;
        _outputHeight   = outputHeight;
        _exchangeFormat = exchangeFormat;
        if ( _pDevice == nullptr || _bEnabled == SW_FALSE )
            return;
        // 캡처는 주 출력과 크기가 같아야 한다(주 시점과 화면 사각형 뷰가 그 안에 그린다). 출력 크기가 바뀌었으면 다시 만든다.
        const uint32 width  = outputWidth != 0 ? outputWidth : FrameRendererUtil::kDefaultTransientSize;
        const uint32 height = outputHeight != 0 ? outputHeight : FrameRendererUtil::kDefaultTransientSize;

        // 형식은 계약값(kBackBufferFormat)을 바란다. 읽는 쪽(PPM · 골든)이 한 배치만 알면 된다. 캡처는 화면 대상으로 나가거나 출력 RT 에서 들어오므로, 장치가 계약 형식을
        // 그 상대와 옮기지 못하면(D3D · WebGPU 의 BGRA8 표면, 복사 API 가 채널 순서를 바꾸지 않는다) 상대 형식으로 만들고 읽을 때 계약 배치로 되돌린다(`readbackPresent`).
        // 화면 형식의 Present PSO 변종은 캡처 없이 화면에 그리는 길에도 있다.
        const bool      bChannelSwizzle = _pDevice->getCapabilities()._bBlitChannelSwizzle != SW_FALSE;
        const RHIFormat partnerFormat   = exchangeFormat != RHIFormat::Unknown ? exchangeFormat : constant::render::kBackBufferFormat;
        _format                         = RHICheckedTextureBlit::findCopyableFormat( constant::render::kBackBufferFormat, partnerFormat, bChannelSwizzle );
        _bChannelSwizzle                = bChannelSwizzle ? SW_TRUE : SW_FALSE;
        RHITextureDesc captureDesc{};
        captureDesc._width             = width;
        captureDesc._height            = height;
        captureDesc._format            = _format;
        captureDesc._bIsRenderTarget   = SW_TRUE;
        captureDesc._bIsShaderResource = SW_TRUE;
        if ( _texture.ensure( *_pDevice, captureDesc, "PresentCapture" ) == RHITextureEnsureResult::Failed )
            SW_LOG_ERROR_ID( "FrameRenderer.PresentCaptureTexture", "Present capture texture (%#x%#) could not be created - the present is not captured", width, height );
    }

    void FrameCapture::releasePresent()
    {
        _texture.release( _pDevice );
#if !defined( SW_SHIPPING )
        _backBufferCopy.release( _pDevice );
#endif
    }

    bool FrameCapture::matchesOutput( uint32 width, uint32 height, RHIFormat format )
    {
        // 캡처는 출력 크기와 `ensurePresent` 가 출력 RT 형식에 맞춰 고른 형식이다. 같은 형식이거나, 장치가 채널 순서를 바꿔 옮긴다.
        const bool bSameSize   = _texture._width == width && _texture._height == height;
        const bool bSameFormat = RHICheckedTextureBlit::isFormatPairAllowed( format, _format, _bChannelSwizzle != SW_FALSE );
        if ( bSameSize && bSameFormat )
            return true;
        // 포맷을 모르는 출력은 아직(또는 이미) 없는 렌더 타깃이다. 에디터 모듈을 다시 로드하는 프레임의 게임 뷰가 그 예다. 어긋남이 아니라 건너뛸 프레임이다.
        if ( format == RHIFormat::Unknown )
            return false;
        if ( _bMismatchLogged.exchange( 1 ) == 0 )
            SW_LOG_WARNING_ID( "FrameRenderer.PresentCaptureSkippedOutput", "Present capture skipped - the output render target (%#x%#, format %#) does not match the capture (%#x%#, format %#)",
                               width, height, static_cast<uint32>( format ), _texture._width, _texture._height, static_cast<uint32>( _format ) );
        return false;
    }

    void FrameCapture::copyPresentFromOutput( IRHIPassCommandList& cmd, RHITextureHandle output, uint32 width, uint32 height, RHIFormat format )
    {
        if ( matchesOutput( width, height, format ) )
            cmd.blitTexture( output, _texture._texture );
    }

    bool FrameCapture::readbackPresent( vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const
    {
        if ( _pDevice == nullptr || isPresentActive() == false )
            return false;
        if ( RHITransferUtil::readbackTexture2DAndWait( *_pDevice->getResourceFactory(), _texture._texture, 0, 0, outBytes, outLayout ) == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackPresentReadbackTexture2DAndWaitFailed", "readbackPresent: readbackTexture2DAndWait failed." );
            return false;
        }
        FrameCaptureInternal::restoreContractChannelOrder( _format, outBytes );
        return outLayout._width != 0 && outLayout._height != 0;
    }

#if !defined( SW_SHIPPING )
    void FrameCapture::recordBackBufferCopy( IRHICommandList& cmd )
    {
        if ( _pDevice == nullptr )
            return;
        // 사본은 스왑체인 이미지와 크기 · 형식이 같아야 복사된다(`RHICheckedTextureBlit`). 회전 중이면 이미지 크기는 논리 크기와 너비 · 높이가 맞바뀐다.
        const RHIPhysicalExtent image = _pDevice->getSurfaceRotation().getPhysicalExtent();
        RHITextureDesc          desc{};
        desc._width             = image._width;
        desc._height            = image._height;
        desc._format            = _pDevice->getBackBufferFormat();
        desc._bIsRenderTarget   = SW_TRUE;
        desc._bIsShaderResource = SW_TRUE;
        if ( _backBufferCopy.ensure( *_pDevice, desc, "BackBufferCopy" ) == RHITextureEnsureResult::Failed )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.BackBufferCopyTexture", "Back buffer copy texture (%#x%#) could not be created - the swap chain image is not captured", image._width, image._height );
            return;
        }
        cmd.blitTexture( kRHIBackBufferTexture, _backBufferCopy._texture );
    }

    bool FrameCapture::readbackBackBuffer( vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const
    {
        if ( _pDevice == nullptr || _backBufferCopy.isValid() == false )
            return false;
        if ( RHITransferUtil::readbackTexture2DAndWait( *_pDevice->getResourceFactory(), _backBufferCopy._texture, 0, 0, outBytes, outLayout ) == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackBackBufferFailed", "readbackBackBuffer: readbackTexture2DAndWait failed." );
            return false;
        }
        // HDR 백버퍼(R10G10B10A2 · R16G16B16A16F)는 계약 배치로 되돌릴 수 없다 — 그 형식을 그대로 넘겨 사진 쓰기가 8 비트로 푼다(`RenderTargetImageFile::unpackRGBA8`).
        const RHIFormat format = _pDevice->getResourceFactory()->getTextureFormat( _backBufferCopy._texture );
        FrameCaptureInternal::restoreContractChannelOrder( format, outBytes );
        outFormat = RHICheckedTextureBlit::isChannelSwizzlePair( format, constant::render::kBackBufferFormat ) ? constant::render::kBackBufferFormat : format;
        return outLayout._width != 0 && outLayout._height != 0;
    }
#endif

    bool FrameCapture::readbackTransient( string_view attachmentName, vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const
    {
        if ( _pDevice == nullptr )
            return false;
        const TransientAttachmentPool::Attachment found   = _mainPool.find( hashed_string::findInterned( attachmentName ) ); // 첨부 이름은 이미 intern 되어 있다 — 요청 글을 표에 넣지 않는다
        const RHITextureHandle                    texture = found._texture;
        if ( texture == nullptr )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackTransientTransientNotFound", "readbackTransient: transient '%#' not found.", string( attachmentName ).c_str() );
            return false;
        }
        if ( found._bMemoryless != 0 )
        {
            // 타일 메모리에만 있는 첨부는 복사 원본이 될 수 없다 — 읽으려면 파이프라인이 그 첨부를 읽는 패스를 선언해 묶음 밖으로 내보낸다.
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackTransientMemoryless", "readbackTransient: '%#' lives only in tile memory (memoryless, read by no pass) and cannot be read back.",
                             string( attachmentName ).c_str() );
            return false;
        }
        outFormat = RHIFormat::R8G8B8A8_UNORM;
        for ( const RenderPassAttachment& attachment : _pipeline.getDesc()._listAttachment )
        {
            if ( attachment._name == attachmentName )
            {
                outFormat = attachment._format;
                break;
            }
        }
        if ( RHITransferUtil::readbackTexture2DAndWait( *_pDevice->getResourceFactory(), texture, 0, 0, outBytes, outLayout ) == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackTransientReadbackTexture2DAndWaitFailed", "readbackTransient: readbackTexture2DAndWait failed ('%#').", string( attachmentName ).c_str() );
            return false;
        }
        // 깊이 첨부는 네 백엔드 모두 텍셀마다 0..1 float32 하나로 읽힌다(스텐실 없음). 선언 포맷(D24S8)을 그대로 넘기면 바이트를 색으로 잘못 푼다.
        if ( RHIFormatInfo::isDepth( outFormat ) )
            outFormat = kRHIDepthReadbackFormat;
        return outLayout._width != 0 && outLayout._height != 0;
    }

    bool FrameCapture::readbackTexture( RHITextureHandle texture, vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const
    {
        if ( _pDevice == nullptr || texture == nullptr )
            return false;
        const bool bReadbackFailed = RHITransferUtil::readbackTexture2DAndWait( *_pDevice->getResourceFactory(), texture, 0, 0, outBytes, outLayout ) == false || outLayout._width == 0 ||
                                     outLayout._height == 0;
        if ( bReadbackFailed )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ReadbackTextureReadbackTexture2DAndWaitFailedTexture", "readbackTexture: readbackTexture2DAndWait failed (texture %#).", texture.getPacked() );
            return false;
        }
        return true;
    }
} // namespace sw
