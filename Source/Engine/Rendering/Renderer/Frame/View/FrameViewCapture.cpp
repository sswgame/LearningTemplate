#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewCapture.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        /** @brief R11G11B10 으로 읽은 행들(좁은 색 버퍼 판의 장면 색)을 되읽기 계약인 RGBA16F(빈틈 없는 행)로 폅니다. */
        void expandToRGBA16F( FrameViewCaptureResult& inoutResult )
        {
            constexpr size_t kChannelCount = 4;
            const size_t     width         = inoutResult._width;
            const half       one           = half::fromFloat( 1.0f );
            vector<uint8>    bytes( width * inoutResult._height * kChannelCount * sizeof( half ) );
            for ( size_t row = 0; row < inoutResult._height; ++row )
            {
                for ( size_t column = 0; column < width; ++column )
                {
                    uint32 packed{ 0 };
                    Memory::copy( &packed, inoutResult._bytes.data() + row * inoutResult._rowBytes + column * sizeof( packed ), sizeof( packed ) );
                    const R11G11B10Float texel = R11G11B10Float::fromPacked( packed );
                    const half           arrHalf[kChannelCount]{ texel.getRed(), texel.getGreen(), texel.getBlue(), one };
                    Memory::copy( bytes.data() + ( row * width + column ) * sizeof( arrHalf ), arrHalf, sizeof( arrHalf ) );
                }
            }
            inoutResult._bytes    = std::move( bytes );
            inoutResult._rowBytes = static_cast<uint32>( width * kChannelCount * sizeof( half ) );
        }
    } // namespace

    void FrameViewCaptureMailbox::publish( FrameViewCaptureResult&& result )
    {
        scoped_lock<mutex> lock{ _mutex };
        _result = std::move( result );
    }

    bool FrameViewCaptureMailbox::take( uint64 serial, FrameViewCaptureResult& outResult )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _result._serial == 0 )
            return false;
        const bool bWanted = _result._serial == serial;
        if ( bWanted )
            outResult = std::move( _result );
        _result = FrameViewCaptureResult{};
        return bWanted;
    }

    FrameViewCapture::FrameViewCapture( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline )
        : _pDevice{ pDevice }
        , _pipeline{ pipeline }
        , _pMailbox{ make_shared<FrameViewCaptureMailbox>() }
        , _pending{}
        , _pendingFormat{ RHIFormat::Unknown }
        , _ticket{}
        , _drawnSerial{ 0 }
        , _publishedSerial{ 0 }
        , _failedReadbackCount{ 0 }
        , _bUnsupported{ SW_FALSE }
    {
    }

    bool FrameViewCapture::update( const FrameViewTarget& view, uint64 serial )
    {
        if ( _pDevice == nullptr || finishReadback() == false )
            return false;
        if ( _drawnSerial != 0 )
            submitReadback( view );
        const bool bBusy = _ticket.isValid() || _drawnSerial != 0;
        if ( bBusy || _bUnsupported == SW_TRUE )
            return false;
        return serial != _publishedSerial;
    }

    void FrameViewCapture::markDrawn( uint64 serial )
    {
        _drawnSerial = serial;
        _pMailbox->setDrawnSerial( serial );
    }

    void FrameViewCapture::discardDrawn()
    {
        if ( _drawnSerial == 0 )
            return; // 그린 것이 없거나 이미 되읽는 중이다
        _drawnSerial = 0;
        _pMailbox->setDrawnSerial( 0 );
    }

    void FrameViewCapture::release()
    {
        if ( _pDevice != nullptr && _ticket.isValid() )
            _pDevice->discardTextureReadback( _ticket );
        _pMailbox->setDrawnSerial( 0 );
        _pending             = FrameViewCaptureResult{};
        _ticket              = RHITransferTicket{};
        _drawnSerial         = 0;
        _publishedSerial     = 0;
        _failedReadbackCount = 0;
        _bUnsupported        = SW_FALSE;
    }

    bool FrameViewCapture::finishReadback()
    {
        if ( _ticket.isValid() == false )
            return true;
        const AsyncLoadState status = _pDevice->pollTransfer( _ticket );
        if ( status == AsyncLoadState::Pending )
            return false;
        const bool bTaken = status == AsyncLoadState::Ready && _pDevice->takeTextureReadback( _ticket, _pending._bytes );
        if ( bTaken )
        {
            if ( _pendingFormat == RHIFormat::R11G11B10_FLOAT )
                expandToRGBA16F( _pending );
            _publishedSerial     = _pending._serial;
            _failedReadbackCount = 0;
            _pMailbox->publish( std::move( _pending ) );
        }
        else
        {
            _pDevice->discardTextureReadback( _ticket );
            _pMailbox->setDrawnSerial( 0 );
            SW_LOG_ERROR_ONCE_ID( "FrameViewCapture.ReadbackFailed", "실시간 반사 프로브의 면을 되읽지 못했습니다 - 다시 그립니다. %#번 이어서 실패하면 갱신을 멈춥니다", kMaxFailedReadbackCount );
            ++_failedReadbackCount;
            if ( _failedReadbackCount >= kMaxFailedReadbackCount )
                _bUnsupported = SW_TRUE;
        }
        _pending = FrameViewCaptureResult{};
        _ticket  = RHITransferTicket{};
        return true;
    }

    void FrameViewCapture::submitReadback( const FrameViewTarget& view )
    {
        // 톤맵하는 패스의 원본이 후처리 앞의 선형 HDR 이다(디퍼드 · 포워드 공통, 효과가 꺼지면 이름이 그 앞 첨부로 이어진다). 톤맵 패스가 없는 파이프라인(2D)은 찍을 것이 없다.
        const RenderGraphPassDesc* const               pTonemap = _pipeline.findTonemapPass();
        const RenderGraphPassDesc::ResolvedAttachment* pInput   = pTonemap != nullptr ? pTonemap->findInputByRole( EngineTextureRole::SourceColor ) : nullptr;
        const TransientAttachmentPool::Attachment*     pSource  = pInput != nullptr ? &view._transientPool.find( pInput->_attachment ) : nullptr;
        const bool                                     bMissing = pSource != nullptr && pSource->_texture == nullptr;
        if ( bMissing )
        {
            // 그린 프레임의 풀이 사라졌다 - 다시 그린다.
            release();
            return;
        }
        const bool bReadable = pSource != nullptr && ( pSource->_format == RHIFormat::R16G16B16A16_FLOAT || pSource->_format == RHIFormat::R11G11B10_FLOAT );
        if ( bReadable )
        {
            RHITextureMipSpan       layout{};
            const RHITransferSubmit submit = _pDevice->submitTextureReadback( pSource->_texture, 0, 0, layout );
            if ( submit._result == RHISubmitResult::Busy )
                return; // 스테이징이 찼다 - 그린 그림을 둔 채 다음 프레임에 다시 낸다
            if ( submit.isAccepted() )
            {
                _pending._serial   = _drawnSerial;
                _pending._rowBytes = layout._rowBytes;
                _pending._width    = layout._width;
                _pending._height   = layout._height;
                _pendingFormat     = pSource->_format;
                _ticket            = submit._ticket;
                _drawnSerial       = 0;
                return;
            }
        }
        SW_LOG_ERROR_ID( "FrameViewCapture.SourceUnreadable", "이 렌더 파이프라인의 HDR 장면 색(톤맵 원본, RGBA16F · R11G11B10)을 되읽을 수 없습니다 - 실시간 반사 프로브를 갱신하지 않습니다" );
        _drawnSerial  = 0;
        _bUnsupported = SW_TRUE;
    }
} // namespace sw
