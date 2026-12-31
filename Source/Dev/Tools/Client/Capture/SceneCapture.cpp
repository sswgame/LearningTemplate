#include "pch.h"

#include "Dev/Tools/Client/Capture/SceneCapture.h"

#include "Core/Base/atomic.h"
#include "Core/Math/AABB.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    SceneCapture::SceneCapture()
        : _pRenderThread{ nullptr }
        , _pipeline{}
        , _outputTarget{ nullptr }
        , _scene{}
        , _job{}
        , _sceneKey{}
    {
    }

    SceneCapture::~SceneCapture()
    {
        shutdown();
    }

    bool SceneCapture::initialize( RenderThread& renderThread, string_view pipelinePath )
    {
        shutdown();
        const bool bNoRenderer = renderThread.isAttached() == false || renderThread.getFrameRenderer() == nullptr;
        if ( bNoRenderer || renderThread.getOffscreenRenderers() == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCapture.RenderThreadNoDevice", "The render thread has no device, renderer or off-screen renderers - nothing can be captured" );
            return false;
        }
        // 파일은 여기(게임 스레드)서 읽는다 — 렌더 스레드는 읽은 것을 받는다.
        _pipeline = pipelinePath.empty() ? RenderPipelineRequest{} : RenderPipelineRequest::load( pipelinePath );
        if ( pipelinePath.empty() == false && _pipeline._asset == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCapture.PipelineNotLoaded", "The capture pipeline could not be loaded - nothing can be captured ('%#')", pipelinePath );
            return false;
        }
        _pRenderThread = &renderThread;
        _scene.initialize( *renderThread.getDevice() );                              // 배치 합치기는 주 화면 · 미리보기와 같은 규칙(디바이스가 정한다)
        _sceneKey = renderThread.getOffscreenRenderers()->allocateCaptureSceneKey(); // 키의 주인은 키로 렌더러를 드는 화면 밖 렌더러 표다
        return true;
    }

    void SceneCapture::shutdown()
    {
        // 씬 렌더러와 출력 타깃의 GPU 자원은 렌더 스레드가 놓는다. 명령을 실행하지 못했으면(렌더 스레드가 멈췄다) 디바이스 통보가 자원을 거둔다.
        // 출력 타깃이 없어도 부른다. 크기를 바꾸다 타깃을 못 만든 캡처도 앞 장에서 씬 렌더러를 세웠다.
        if ( _pRenderThread != nullptr )
            (void)_pRenderThread->executeAndWait( SW_DELEGATE_METHOD( RenderCommandDelegate, &SceneCapture::releaseOnRenderThread, this ) );
        _outputTarget.reset();
        _pRenderThread = nullptr;
    }

    IRHIDevice* SceneCapture::getDevice() const
    {
        return _pRenderThread != nullptr ? _pRenderThread->getDevice() : nullptr;
    }

    bool SceneCapture::capture( Scene& scene, const Request& request, Result& outResult )
    {
        outResult = Result{};
        if ( _pRenderThread == nullptr )
            return false;
        _job._request                 = request;
        _job._bSucceeded              = true;
        _job._bRead                   = false;
        _job._pendingPSOBatches       = 0;
        _job._pResult                 = &outResult;
        MonotonicNanoseconds deadline = MonotonicClock::now() + CaptureReadiness::kReadyWait;
        while ( _job._bSucceeded && _job._bRead == false )
        {
            if ( MonotonicClock::now() > deadline )
            {
                SW_LOG_ERROR_ID( "SceneCapture.CaptureNeverDrewComplete", "The capture never drew a complete frame within %# s (scene work %#, or batches waiting for their material PSO) - nothing was read ('%#')",
                                 CaptureReadiness::kReadyWait.toSeconds(), CaptureReadiness::countPendingSceneJobs( scene.getObjectManager() ) + _job._packet._pendingAssetCount, _pipeline._path.c_str() );
                _job._bSucceeded = false;
                break;
            }
            _job._packet.resetForFrame();
            _job._packet._settings = RenderFrameSettings::capture(); // 렌더 스레드는 전역 변수 대신 이 사본을 읽는다
            _scene.fillSceneView( _job._packet, scene, request._view, nullptr );
            _job._packet._sceneKey = _sceneKey;
            // 읽을 첨부는 그래프 앞에 알린다 — 그 첨부의 마지막 쓰기를 버리지 않는다(`FrameGraphExecutor::isAttachmentExtracted`).
            _job._packet._extractedAttachment = request._attachmentName.empty() ? hashed_string{} : hashed_string( request._attachmentName.c_str() );
            _job._bReadNow                    = CaptureReadiness::countPendingSceneJobs( scene.getObjectManager() ) == 0 && _job._packet._pendingAssetCount == 0;
            const bool bRan                   = _pRenderThread->executeAndWait( SW_DELEGATE_METHOD( RenderCommandDelegate, &SceneCapture::renderFrameOnRenderThread, this ) );
            _job._bSucceeded                  = bRan && _job._bSucceeded;
            if ( _job._pendingPSOBatches > 0 ) // 셰이더를 컴파일하는 중이다 — 진척이 있으니 시한을 다시 센다
                deadline = MonotonicClock::now() + CaptureReadiness::kReadyWait;
        }
        _job._pResult = nullptr;
        _scene.shutdown(); // 씬의 소유(메시 · 머티리얼)를 여기서 놓는다 — 씬보다 먼저 사라지는 쪽이 놓아야 한다
        return _job._bSucceeded;
    }

    bool SceneCapture::tryComputeVisibleBounds( const GameObjectManager& manager, AABB& outBounds )
    {
        outBounds = AABB::empty();
        for ( const MeshComponent* pMesh : manager.getPrimitiveRegistry().getAll() )
        {
            const bool bLive  = pMesh != nullptr && pMesh->isPendingDestroy() == false;
            const bool bShown = bLive && pMesh->isActiveInHierarchy() && pMesh->isVisible();
            if ( bShown == false )
                continue;
            AABB box;
            if ( pMesh->getRawMesh() != nullptr && pMesh->tryGetWorldBox( box ) ) // 메시가 없으면 단위 상자를 돌려준다
                outBounds = outBounds.unionWith( box );
        }
        return outBounds.isValid();
    }

    void SceneCapture::releaseOnRenderThread( IRHIDevice& device )
    {
        if ( OffscreenSceneRenderers* const pOffscreen = _pRenderThread->getOffscreenRenderers() )
            pOffscreen->retire( _sceneKey ); // 캡처가 끝났다 — 이 캡처의 씬 렌더러를 내린다(씬 키는 캡처마다 새것이다)
        if ( _outputTarget != nullptr )
            _outputTarget->releaseRHI( &device );
        _outputTarget.reset();
    }

    void SceneCapture::renderFrameOnRenderThread( IRHIDevice& device )
    {
        const Request& request = _job._request;
        if ( ensureOutputTarget( device, request._view._width, request._view._height ) == false )
        {
            _job._bSucceeded = false;
            return;
        }
        _job._packet._outputRenderTarget = _outputTarget->getHandle();
        device.beginFrame();
        FrameRenderer::updateTextureUploads( &device, request._view._height ); // 기록 전에 한 번(`RenderThread` 의 프레임과 같다)
        if ( device.isFrameStarted() == false )
        {
            device.endFrame( false, false ); // 기록이 제출되지 않을 프레임이다 — 그리지 않은 출력을 읽지 않고 다음 장에서 다시 그린다(시한은 `capture` 가 센다)
            return;
        }
        OffscreenSceneRenderers* const pOffscreen = _pRenderThread->getOffscreenRenderers();
        FrameRenderer* const           pRenderer  = pOffscreen != nullptr ? pOffscreen->execute( *_pRenderThread->getFrameRenderer(), &device, _job._packet, request._clearColor, &_pipeline ) : nullptr;
        device.endFrame( false, false ); // GPU 를 기다리지 않는다 — 읽기 전송이 앞서 제출한 이 프레임 뒤에 실행된다(전송 계약). 다 그려지지 않은 장은 읽지 않으니 기다릴 까닭이 없다
        if ( pRenderer == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCapture.CaptureCouldNotDraw", "The capture could not draw the frame ('%#')", _pipeline._path.c_str() );
            _job._bSucceeded = false;
            return;
        }
        _job._pendingPSOBatches = pRenderer->getLastPendingPSOBatchCount();
        // 다 그려진 장만 읽는다 — 씬 쪽 남은 일(게임 스레드가 보고 넘겼다)과 이 렌더러가 빠뜨린 배치. 아니면 다음 장을 그린다(`capture`).
        if ( _job._bReadNow == false || _job._pendingPSOBatches != 0 )
            return;
        const uint32 failedBatchCount = pRenderer->getLastFailedBatchCount();
        if ( failedBatchCount != 0 )
        {
            // 기다려도 그려지지 않는다 — 대상이 빠진 그림을 성공으로 돌려주지 않는다.
            SW_LOG_ERROR_ID( "SceneCapture.BatchesNotDrawn", "캡처가 배치 묶음 %# 개를 그리지 못했다 — 읽지 않는다. 까닭은 앞선 셰이더 · PSO 오류다 ('%#')", failedBatchCount, _pipeline._path.c_str() );
            _job._bSucceeded = false;
            return;
        }
        _job._bRead    = true;
        Result& result = *_job._pResult;
        if ( request._attachmentName.empty() )
        {
            result._format   = constant::render::kOffscreenColorFormat;
            _job._bSucceeded = RHITransferUtil::readbackTexture2DAndWait( device, _outputTarget->getHandle(), 0, 0, result._bytes, result._layout );
        }
        else
        {
            // 첨부 읽기는 렌더러의 캡처가 한다. 개발 도구가 없는 구성은 캡처가 없어 아래 오류로 끝난다(첨부를 읽는 쪽은 에디터 반사 프로브 굽기뿐이다).
            const IFrameCapture* const pCapture = pRenderer->findCapture();
            _job._bSucceeded                    = pCapture != nullptr && pCapture->readbackTransient( request._attachmentName, result._bytes, result._layout, result._format );
        }
        if ( _job._bSucceeded == false )
            SW_LOG_ERROR_ID( "SceneCapture.CaptureCouldNotRead", "The capture could not read back '%#'", request._attachmentName.empty() ? "output" : request._attachmentName.c_str() );
    }

    bool SceneCapture::ensureOutputTarget( IRHIDevice& device, uint32 width, uint32 height )
    {
        const bool bSameSize = _outputTarget != nullptr && _outputTarget->getWidth() == width && _outputTarget->getHeight() == height;
        if ( bSameSize )
            return true;
        if ( _outputTarget != nullptr )
            _outputTarget->releaseRHI( &device ); // 크기가 바뀌었다 — 옛 타깃은 디바이스가 그 프레임 뒤로 미뤄 놓는다
        _outputTarget = make_unique<Texture2D>();
        if ( _outputTarget->createRenderTarget( &device, "SceneCaptureOutput", width, height, constant::render::kOffscreenColorFormat,
                                                RenderTargetColorSpace::DisplaySignal ) ) // 호스트 출력(`_outputRenderTarget`)이라 화면처럼 부호화된다
            return true;
        SW_LOG_ERROR_ID( "SceneCapture.CaptureOutputTargetX", "The capture output target (%#x%#) could not be created", width, height );
        _outputTarget.reset();
        return false;
    }
} // namespace sw
