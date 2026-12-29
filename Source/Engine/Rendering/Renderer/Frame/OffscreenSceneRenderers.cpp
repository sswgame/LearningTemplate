#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"

namespace sw
{
    OffscreenSceneRenderers::OffscreenSceneRenderers()
        : _listEntry{}
        , _liveCount{ 0 }
        , _failedCount{ 0 }
        , _captureKeyIDs{}
    {
    }

    SceneKey OffscreenSceneRenderers::allocateCaptureSceneKey()
    {
        // 번호가 표시 비트에 닿으면 미리보기 키 공간과 겹치거나 앞 캡처 키로 감긴다. 잘라 내지 않고 단언한다.
        const uint32 id = _captureKeyIDs.allocate();
        SW_ASSERT( ( id & kCaptureSceneKeyBit ) == 0 );
        return SceneKey::makePreview( kCaptureSceneKeyBit | id );
    }

    OffscreenSceneRenderers::~OffscreenSceneRenderers()
    {
        shutdown();
    }

    FrameRenderer* OffscreenSceneRenderers::execute( FrameRenderer& mainRenderer, IRHIDevice* pDevice, RenderFramePacket& packet, const float4& clearColor, const RenderPipelineRequest* pPipeline )
    {
        const bool          bCanRender       = mainRenderer.isReady() && pDevice != nullptr && packet._bValid == SW_TRUE;
        const bool          bIsOffscreenView = packet._sceneKey.isActive() == false && packet._outputRenderTarget != nullptr;
        IRHICommandContext* pFrameStream     = pDevice != nullptr ? pDevice->getFrameStreamContext() : nullptr;
        const bool          bOffscreenPacket = bCanRender && bIsOffscreenView;
        if ( bOffscreenPacket == false || pFrameStream == nullptr )
            return nullptr;

        // 타깃의 열기 · 읽기 전환은 게임 뷰(`RenderThread::executeFrameBody`)와 같은 규칙이다. 그리지 못해도 타깃은 지운 색 · 읽기 상태로 남는다.
        const RHITextureHandle outputTarget = packet._outputRenderTarget;
        pFrameStream->clearRenderTargets( RHIRenderPassBeginInfo::color( outputTarget, RHIRenderPassLoadOp::Clear, clearColor ) );
        FrameRenderer* const pRenderer = getOrCreate( mainRenderer, pDevice, packet._sceneKey, pPipeline );
        const bool           bDrew     = pRenderer != nullptr && pRenderer->executePacket( pDevice, packet ); // 보기 모드는 패킷의 뷰 설정이 정한다
        pFrameStream->transitionTextureToShaderRead( outputTarget );
        return bDrew ? pRenderer : nullptr;
    }

    FrameRenderer* OffscreenSceneRenderers::getOrCreate( FrameRenderer& mainRenderer, IRHIDevice* pDevice, SceneKey sceneKey, const RenderPipelineRequest* pPipeline )
    {
        // 렌더러가 든 판으로 찾는다(`RenderPipelineRequest::isSameAs`). 경로만 보면 다시 읽은 캡처 파이프라인에도 옛 판의 렌더러를 돌려준다.
        const RenderPipelineRequest& wanted        = ( pPipeline == nullptr || pPipeline->_path.empty() ) ? mainRenderer.getPipeline() : *pPipeline;
        const bool                   bMainPipeline = wanted.isSameAs( mainRenderer.getPipeline() );
        // 서지 못한 렌더러도 항목으로 남는다 — 같은 (씬, 판)은 다시 짓지 않고 그리지 않는다(프레임마다 파이프라인을 다시 짓고 오류를 남기지 않게). 씬이 사라지거나(`retire`) 파이프라인이 바뀌면(`shutdown`) 지운다.
        for ( Entry& entry : _listEntry )
        {
            if ( entry._sceneKey == sceneKey && entry._renderer->getPipeline().isSameAs( wanted ) )
                return entry._renderer->isReady() ? entry._renderer.get() : nullptr;
        }
        Entry created;
        created._renderer   = make_unique<FrameRenderer>();
        created._sceneKey   = sceneKey;
        const bool bStarted = created._renderer->initializeOffscreen( pDevice, mainRenderer, bMainPipeline ? RenderPipelineRequest{} : wanted );
        if ( bStarted )
        {
            SW_LOG_INFO_ID( "Renderer.OffscreenStarted", "Offscreen renderer started for scene key %# ('%#')", sceneKey.getPreviewKey(), created._renderer->getPipelinePath().c_str() );
        }
        else
        {
            SW_LOG_ERROR_ID( "FrameRenderer.OffscreenRendererSceneKey", "Offscreen renderer for scene key %# ('%#') could not start: %#", sceneKey.getPreviewKey(),
                             created._renderer->getPipelinePath().c_str(), created._renderer->getStatusMessage() );
        }
        FrameRenderer* const pRenderer = created._renderer.get();
        _listEntry.push_back( std::move( created ) );
        publishCounts();
        return bStarted ? pRenderer : nullptr;
    }

    void OffscreenSceneRenderers::retire( SceneKey sceneKey )
    {
        VectorUtil::removeIf( _listEntry, [sceneKey]( Entry& entry )
        {
            if ( entry._sceneKey != sceneKey )
                return false;
            entry._renderer->shutdown();
            return true;
        } );
        publishCounts();
    }

    void OffscreenSceneRenderers::publishCounts()
    {
        uint32 liveCount = 0;
        for ( const Entry& entry : _listEntry )
        {
            liveCount += entry._renderer->isReady() ? 1u : 0u;
        }
        _liveCount.store( liveCount );
        _failedCount.store( static_cast<uint32>( _listEntry.size() ) - liveCount );
    }

    void OffscreenSceneRenderers::onShaderRecompiled( const vector<string>& listShaderPath )
    {
        // 제 저장소를 든 렌더러(캡처 파이프라인)는 내린다 — 여기는 렌더 패킷 안이라 그 패스 PSO 를 컴파일할 수 없고, 다음 캡처 프레임이 패킷 밖에서 새 셰이더로 다시 짓는다.
        VectorUtil::removeIf( _listEntry, [&listShaderPath]( Entry& entry )
        {
            if ( entry._renderer->hasOwnPSOCache() )
            {
                entry._renderer->shutdown();
                return true;
            }
            entry._renderer->onShaderRecompiled( listShaderPath );
            return false;
        } );
        publishCounts();
    }

    void OffscreenSceneRenderers::resetViewTargets()
    {
        for ( Entry& entry : _listEntry )
        {
            entry._renderer->resetViewTargets();
        }
    }

    void OffscreenSceneRenderers::shutdown()
    {
        for ( Entry& entry : _listEntry )
        {
            entry._renderer->shutdown();
        }
        _listEntry.clear();
        publishCounts();
    }
} // namespace sw
