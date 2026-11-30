#include "pch.h"

#include "Engine/Renderer/Canvas/CanvasRenderer.h"

#include "Core/Math/BitUtil.h"

#include "Engine/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Frame/Resource/RenderPSOCache.h"

namespace sw
{
    namespace
    {
        struct CanvasRendererInternal
        {
            /** @brief 루트 상수 칸입니다 — canvas.hlsl 의 SwRootConstants 순서(시작 · 텍스처 넷 · 대상 너비 · 높이 · 색각 보정 · 선형 칸 비트 · 회전 수). */
            static constexpr uint32 kRootQuadBase      = 0;
            static constexpr uint32 kRootTexture0      = 1;
            static constexpr uint32 kRootTargetWidth   = kRootTexture0 + shaderslot::kCanvasTextureCount;
            static constexpr uint32 kRootTargetHeight  = kRootTargetWidth + 1;
            static constexpr uint32 kRootColorVision   = kRootTargetHeight + 1;
            static constexpr uint32 kRootLinearMask    = kRootColorVision + 1; ///< 칸마다 한 비트: 샘플이 선형인 이미지(`Texture2D::isSampledLinear`, 셰이더가 감마 공간으로 다시 부호화)
            static constexpr uint32 kRootQuarterTurns  = kRootLinearMask + 1;  ///< 미리 돌린 백버퍼의 회전 수(`RHISurfaceRotation::getQuarterTurns`)
            static constexpr uint32 kRootConstantCount = kRootQuarterTurns + 1;
            static_assert( shaderslot::kCanvasTextureCount <= std::numeric_limits<uint32>::digits, "canvas linear mask holds one bit per texture slot" );
            static_assert( kRootConstantCount * sizeof( uint32 ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/canvas.hlsl", shaderslot::cbname::kRootConstants ),
                           "canvas.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );

            /** @brief 사각형 하나의 정점 수입니다 — canvas.hlsl 이 SV_VertexID 로 모서리 여섯을 만든다(정점 입력이 없는 PSO 라 정점 버퍼를 걸지 않는다). */
            static constexpr uint32 kVerticesPerQuad = 6;
        };
    } // namespace
} // namespace sw

namespace sw
{
    CanvasRenderer::CanvasRenderer()
        : _atlas{}
        , _textures{}
        , _quadBuffer{}
        , _markers{}
    {
    }

    CanvasRenderer::~CanvasRenderer() = default;

    void CanvasRenderer::acceptAtlasUploads( vector<GlyphAtlasUpload>& inoutListUpload, GlyphAtlas* pSource )
    {
        _atlas.applyUploads( inoutListUpload, pSource );
    }

    void CanvasRenderer::prepareFrame( const RHIUploadPhase& phase, CanvasFrameData& inoutFrame, const RenderPSOCache& psoCache )
    {
        IRHIDevice& device = phase.getDevice();
        _textures.prepareTargets( device, inoutFrame, psoCache );
        _markers.prepare( phase, inoutFrame );
        SW_PROFILE_SCOPE( "RT.Canvas.Upload" );

        // 페이지 텍스처 — 없으면 만들고 거울의 바뀐 구간을 올린다(GPU 완료를 기다리지 않는다). 아틀라스 업로드는 렌더 스레드가 패킷 차분을 받을 때 이미 거울에 옮겼다.
        _atlas.uploadPages( device );
        // 경로 그림 — 게임 스레드는 디바이스가 없어 경로만 실었다. 머티리얼 텍스처와 같은 캐시에서 빌린다(기록 전이라 만들 수 있다).
        _textures.acquirePathTextures( inoutFrame.getMainOutput() );
        _textures.acquirePathTextures( inoutFrame.getDevOverlay() );
        for ( const CanvasTargetDrawList& target : inoutFrame._listTarget )
        {
            _textures.acquirePathTextures( target._list );
        }

        // 3) 사각형 버퍼 — 마커 투영 컴퓨트가 앵커 원소를 쓰는 프레임이면 UAV 가 있어야 한다.
        _quadBuffer.upload( phase, inoutFrame, _markers.getMarkerCount() > 0 );
    }

    void CanvasRenderer::recordMarkerProjection( IRHIPassCommandList& cmd, const ComputePipeline& pipeline, RHIBufferHandle instanceBuffer, RHIBufferSRVIndex instanceSRV,
                                                 RHIBufferSRVIndex placeholderSRV, const GPUMessageChannel& messages, bool bShowInstanceSlots )
    {
        _markers.record( cmd, _quadBuffer, pipeline, instanceBuffer, instanceSRV, placeholderSRV, messages, bShowInstanceSlots );
    }

    uint32 CanvasRenderer::drawList( IRHIPassCommandList& cmd, const CanvasDrawList& list, uint32 quadBase, RHIPipelineStateHandle pso, const RHISurfaceRotation& target,
                                     uint32 colorVisionMode ) const
    {
        const uint32 targetWidth    = target._logicalExtent._width;
        const uint32 targetHeight   = target._logicalExtent._height;
        const bool   bNothingToDraw = list.isEmpty() || pso == nullptr || _quadBuffer.getSlot().isValid() == false || target._logicalExtent.isEmpty();
        if ( bNothingToDraw )
            return 0;
        SW_PROFILE_SCOPE( "RT.Canvas.Draw" );

        // 정점은 셰이더가 SV_VertexID 로 만든다 — PSO 의 입력 레이아웃이 비어 정점 버퍼를 걸지 않는다.
        cmd.setPipelineState( pso );
        // setPipelineState 가 슬롯 상태를 비운다 — 버퍼는 PSO 뒤에 건다.
        cmd.bindStructuredBuffer( _quadBuffer.getSlot()._srv, shaderslot::kPassBuffer );

        // 가위는 대상 이미지 픽셀이다 — 일괄의 논리 사각형을 미리 돌린 자리로 옮긴다(Android pre-rotation 지침의 가위 대응, Identity 면 그대로).
        const RHIPhysicalExtent physical = target.getPhysicalExtent();
        const RHIScissorRect    wholeTarget{ 0, 0, physical._width, physical._height };
        uint32                  drawnBatchCount = 0;
        for ( const CanvasBatch& batch : list._listBatch )
        {
            if ( batch._quadCount == 0 )
                continue;
            const CanvasScissorRect& scissor = batch._scissor;
            cmd.setScissorRect( batch._bScissor == SW_TRUE ? target.mapLogicalRect( RHILogicalRect{ scissor._x, scissor._y, scissor._width, scissor._height } ) : wholeTarget );

            uint32 arrRoot[CanvasRendererInternal::kRootConstantCount]{};
            arrRoot[CanvasRendererInternal::kRootQuadBase]     = quadBase + batch._firstQuad;
            arrRoot[CanvasRendererInternal::kRootTargetWidth]  = BitUtil::floatToBits( static_cast<float32>( targetWidth ) );
            arrRoot[CanvasRendererInternal::kRootTargetHeight] = BitUtil::floatToBits( static_cast<float32>( targetHeight ) );
            arrRoot[CanvasRendererInternal::kRootColorVision]  = colorVisionMode;
            arrRoot[CanvasRendererInternal::kRootQuarterTurns] = target.getQuarterTurns();
            for ( uint32 slot = 0; slot < shaderslot::kCanvasTextureCount; ++slot )
            {
                RHITextureSRVIndex srv = kInvalidDescriptorIndex;
                if ( slot < batch._textureCount )
                    srv = findTextureSRV( batch._arrTexture[slot] );
                if ( srv == kInvalidDescriptorIndex )
                {
                    arrRoot[CanvasRendererInternal::kRootTexture0 + slot] = constant::invalid_index::kUint32;
                    continue;
                }
                // 네이티브는 전역 번호, 에뮬은 머티리얼 칸의 서수(MaterialTexture::sampleIndex 가 고른다). 캔버스는 감마 공간이라 표지 없이 아래 선형 칸 표로 고친다.
                arrRoot[CanvasRendererInternal::kRootTexture0 + slot] = cmd.bindTextureParameter( RHITextureParameter::materialSlot( slot ), srv );
                // 글리프 아틀라스 페이지는 신호 값 그대로라 텍스처 객체 · 경로 이미지만 본다(sRGB 형식 · 선형 렌더 텍스처는 미니맵 같은 카메라 출력).
                const Texture2D* pImage = findImageTexture( batch._arrTexture[slot] );
                if ( pImage != nullptr && pImage->isSampledLinear() )
                    arrRoot[CanvasRendererInternal::kRootLinearMask] |= 1u << slot;
            }
            cmd.setGraphicsRootConstants( CanvasRendererInternal::kRootConstantCount, arrRoot );
            // 시작 인스턴스는 0 — D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않는다. 시작 사각형은 루트 상수로 간다.
            cmd.drawInstanced( CanvasRendererInternal::kVerticesPerQuad, batch._quadCount, 0, 0 );
            ++drawnBatchCount;
        }
        // 가위를 대상 전체로 되돌린다(같은 패스에서 뒤에 그리는 것이 있어도 잘리지 않게).
        cmd.setScissorRect( wholeTarget );
        SW_PROFILE_COUNT( "RT.Draw.canvasBatches", drawnBatchCount );
        return drawnBatchCount;
    }

    void CanvasRenderer::release( IRHIDevice* pDevice )
    {
        _atlas.release( pDevice );
        _textures.release();
        _quadBuffer.release( pDevice );
        _markers.release( pDevice );
    }

    void CanvasRenderer::drawTargets( IRHICommandList& cmd, IRHIDevice& device, const CanvasFrameData& frame, const RenderPSOCache& psoCache )
    {
        for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( frame._listTarget.size() ); ++targetIndex )
        {
            const CanvasTargetDrawList& target                 = frame._listTarget[targetIndex];
            CanvasTargetLease*          pState                 = _textures.findTarget( target._targetPath );
            const bool                  bUnusableCanvasTexture = pState == nullptr || pState->_pTexture == nullptr || pState->_pTexture->isRHIValid() == false;
            if ( bUnusableCanvasTexture )
                continue;
            // 텍스처는 그린 것을 지킨다 — 내용이 같고 같은 텍스처면 다시 그리지 않는다.
            const RHITextureHandle texture          = pState->_pTexture->getHandle();
            const bool             bCanvasUnchanged = target._contentRevision != 0 && target._contentRevision == pState->_drawnRevision && texture == pState->_drawnTexture;
            if ( bCanvasUnchanged )
                continue;
            const uint32 width  = pState->_pTexture->getWidth();
            const uint32 height = pState->_pTexture->getHeight();
            // 셋업에 없는 포맷은 등록(`CanvasTextureLeases::prepareTargets`)이 거절하고 알렸다 — 다른 포맷의 PSO 로 대신 그리지 않는다.
            RHIPipelineStateHandle pso{ 0 };
            const bool             bHasPSO              = psoCache.findOutputPSO( RenderPassKind::Canvas, pState->_pTexture->getFormat(), pso );
            const bool             bInvalidCanvasTarget = bHasPSO == false || pso == nullptr || width == 0 || height == 0;
            if ( bInvalidCanvasTarget )
                continue;
            cmd.beginRenderPass( RHIRenderPassBeginInfo::color( texture, RHIRenderPassLoadOp::Clear, target._clearColor ).setExtent( RHIPhysicalExtent{ width, height } ) );
            (void)drawList( cmd, target._list, getTargetQuadBase( targetIndex ), pso, RHISurfaceRotation{
                                                                                          RHISurfaceTransform::Identity, RHILogicalExtent{ width, height }
            } );
            cmd.endRenderPass();
            // 그린 텍스처는 셰이더가 읽는다(머티리얼 · 에디터 ImGui 이미지) — 카메라 렌더 텍스처 출력과 같이 읽기 상태로 둔다(Vulkan 레이아웃).
            cmd.prepareTextureForShaderRead( texture );
            // 이미지가 온 프레임의 셰이더 가시 사본은 아직 자리 텍스처일 수 있다(예약한 번호의 다시 묶기는 다음 프레임부터 보인다 — `LightCookieAtlas` 와 같다). 두 프레임 이어 다 와 있을 때 굳힌다.
            const bool bWhole      = hasAllTextures( target._list );
            pState->_drawnRevision = bWhole && pState->_bDrawnWhole == SW_TRUE ? target._contentRevision : 0;
            pState->_bDrawnWhole   = bWhole ? SW_TRUE : SW_FALSE;
            pState->_drawnTexture  = texture;
        }
    }

    bool CanvasRenderer::hasAllTextures( const CanvasDrawList& list ) const
    {
        for ( const CanvasBatch& batch : list._listBatch )
        {
            for ( uint32 slot = 0; slot < batch._textureCount; ++slot )
            {
                const CanvasTextureRef& texture  = batch._arrTexture[slot];
                bool                    bArrived = true;
                if ( texture._texture != nullptr )
                    bArrived = texture._texture->isRHIValid();
                else if ( texture._texturePath.empty() == false )
                    bArrived = _textures.isPathTexturePending( texture._texturePath ) == false && TextureCache::isRenderTargetPath( texture._texturePath.view() ) == false;
                else
                    bArrived = texture._atlasPage == constant::invalid_index::kUint16 || _atlas.isPagePending( texture._atlasPage ) == false;
                if ( bArrived == false )
                    return false;
            }
        }
        return true;
    }

    RHITextureSRVIndex CanvasRenderer::findTextureSRV( const CanvasTextureRef& texture ) const
    {
        if ( texture._texture != nullptr )
            return texture._texture->isRHIValid() ? texture._texture->getSRV() : kInvalidDescriptorIndex;
        if ( texture._texturePath.empty() == false )
            return _textures.findPathTextureSRV( texture._texturePath );
        return _atlas.findPageSRV( texture._atlasPage );
    }

    const Texture2D* CanvasRenderer::findImageTexture( const CanvasTextureRef& texture ) const
    {
        if ( texture._texture != nullptr )
            return texture._texture.get();
        if ( texture._texturePath.empty() == false )
            return _textures.findPathTexture( texture._texturePath );
        return nullptr;
    }
} // namespace sw
