/**
 * @file OutputPassExecutor.cpp
 * @brief 주 출력에 닿는 실행 원형입니다 — 톤맵(화면에 바로 그릴 수 있는 뷰), Present(블릿 · 업스케일), Canvas(화면 2D).
 * @details 출력 대상(`FrameGraphExecutor::PresentTarget`) · 캡처 복사 · 개발 겹치기는 세 원형이 함께 쓰는 실행기의 일이다(`resolvePresentTarget` · `copyCaptureAndDrawDevOverlay`).
 */
#include "pch.h"

#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIViewport.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        struct OutputPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 출력 원형들의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<OutputPassExecutor>
    {
        static constexpr float4 kBlackClear = { 0.0f, 0.0f, 0.0f, 1.0f }; ///< 정수 업스케일이 남기는 띠의 색

        /**
         * @brief 정수 업스케일 뷰를 출력 사각형 가운데에 놓는 한 축의 시작 픽셀입니다. 남는 픽셀은 양쪽에 반씩(왼쪽 · 위가 내림) 띠로 남습니다.
         */
        static uint32 computeUpscaleOffset( uint32 rectStartPixels, uint32 rectPixels, uint32 poolPixels, uint32 upscaleZoom )
        {
            const uint32 scaledPixels = poolPixels * upscaleZoom;
            return rectStartPixels + ( scaledPixels < rectPixels ? ( rectPixels - scaledPixels ) / 2u : 0u );
        }

        /** @brief 톤맵 패스입니다. 일반 풀스크린과 같고, 톤맵이 화면에 바로 그릴 수 있는 뷰(`FrameViewTarget::_bTonemapToOutput`)는 주 출력에 그립니다(`drawTonemapToOutput`). */
        static void executeTonemapPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            if ( executor.prepareGenericFullscreenPass( input ) == false )
                return;
            if ( input._context._pView->_bTonemapToOutput == SW_TRUE )
            {
                drawTonemapToOutput( input );
                return;
            }
            executor.executeFullscreenInto( input._context, executor._psoManager.getPassPSO( input._passDesc ), input._listDeclaredColor[0]._attachment );
        }

        /** @brief Tonemap 패스의 그리기를 주 출력(캡처를 미리 돌린 화면에 내는 프레임은 화면에도 한 번 더)에 합니다. 입력은 부른 쪽이 걸었습니다. */
        static void drawTonemapToOutput( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // shortcut: 톤맵 첨부는 그대로 잡혀 있고 렌더 타깃 목록은 쓰지 않은 그 첨부를 보인다. 메모리를 아끼거나 캡처에 필요해지면 고친다.
            FramePassContext&                       context = input._context;
            const FrameGraphExecutor::PresentTarget target  = executor.resolvePresentTarget( *context._pView, true );
            executor.applyPassResolutionSpace( context, context._pView->_transientPool.find( input._listDeclaredColor[0]._attachment )._space );
            (void)executor.claimLoad( context, input._listDeclaredColor[0]._attachment ); // 이 뷰에서 톤맵 첨부를 읽는 쪽이 없다(`canDrawTonemapToOutput`) — 패스 끝이 지우지 않게 한다
            const auto drawTo = [&]( const FrameGraphExecutor::PresentTarget& to )
            {
                const RHISurfaceRotation rotation = to.getRotation();
                context.beginRenderPass( RHIRenderPassBeginInfo::color( to._texture, RHIRenderPassLoadOp::DontCare ).setExtent( rotation.getPhysicalExtent() ) );
                executor.drawFullscreen( context, executor._psoManager.findOutputPSO( "Tonemap", to._format ), rotation.getQuarterTurns() );
                context._pCmd->endRenderPass(); // Tonemap 은 렌더 패스를 이어 두는 패스일 수 있다 — `context.endRenderPass` 는 닫지 않는다
            };
            drawTo( target );
            if ( executor.shouldDrawCaptureOnScreen( target ) )
                drawTo( executor.resolveScreenTarget( target ) );
        }

        /** @brief 최종 출력(백버퍼 · 캡처 · 렌더 텍스처)으로의 블릿입니다. 화면 사각형 · 정수 업스케일 뷰포트를 적용합니다. */
        static void executePresentPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor&        executor = input._executor;
            FramePassContext&          context  = input._context;
            const RenderGraphPassDesc& passDesc = input._passDesc;
            // Tonemap 패스가 출력에 이미 그렸다 — 캡처 · 개발 겹치기만 남는다.
            if ( context._pView->_bTonemapToOutput == SW_TRUE )
            {
                executor.copyCaptureAndDrawDevOverlay( context, passDesc, executor.resolvePresentTarget( *context._pView, true ) );
                return;
            }
            const hashed_string    sourceName    = executor.resolvePresentSource( *context._pView );
            const RHITextureHandle sourceTexture = sourceName.empty() ? nullptr : context._pView->_transientPool.findTexture( sourceName );
            // 출력은 뷰가 정한다(resolvePresentTarget. Canvas 와 같은 판단). 스크린샷 실행이면 백버퍼 대신 캡처 텍스처에 그리고,
            // Swapchain 을 쓰는 마지막 패스(보통 Canvas) 끝에서 백버퍼로 복사한다. 여기서 복사하면 뒤의 UI 가 캡처에 없다.
            const FrameViewTarget&                  activeView   = *context._pView;
            const FrameGraphExecutor::PresentTarget target       = executor.resolvePresentTarget( activeView, true );
            const bool                              bOwnOutput   = target._bOwnOutput == SW_TRUE;
            const uint32                            outputWidth  = target._width;
            const uint32                            outputHeight = target._height;
            // 정수 업스케일(픽셀 퍼펙트)은 주 출력에만 있다 — 원본(사각형 픽셀 / 배율)을 배율만큼 키워 사각형 가운데에 놓으므로 사각형 전체가 아니다.
            const uint32 upscaleZoom = bOwnOutput ? 0u : static_cast<uint32>( activeView._settings._upscaleZoom );
            const bool   bFullRect   = ( bOwnOutput || activeView._settings.isFullRect() ) && upscaleZoom == 0;
            // 주 시점이 사각형 하나만 쓰면 바깥은 지운다(업스케일의 남는 띠는 검게). 화면 사각형 뷰는 주 시점 위에 겹치므로 남긴다.
            const RHIRenderPassLoadOp outputLoad  = ( executor.isExtraView( activeView ) && bOwnOutput == false ) ? RHIRenderPassLoadOp::Load
                                                  : bFullRect                                                     ? RHIRenderPassLoadOp::DontCare
                                                                                                                  : RHIRenderPassLoadOp::Clear;
            const float4&             outputClear = upscaleZoom > 0 ? kBlackClear : executor._state._clearColor;
            if ( sourceTexture != nullptr )
            {
                executor.registerPassTexture( context, EngineTextureRole::SourceColor, sourceName );
                // 선언한 입력을 모두 바인딩한다. Present 가 후처리 체인을 겸하면 깊이(외곽선)와 AO 가 필요하고,
                // 그냥 블릿이면 선언이 컬러 하나뿐이라 위 등록을 덮어쓸 뿐이다.
                executor.registerDeclaredInputs( context, passDesc );
                // 개발 보기 `gpu.show <첨부>` — 주 시점이 화면에 낼 원본을 그 첨부로 바꾼다(언리얼 Buffer Visualization). 선언한 입력 등록 뒤라 그것을 덮는다.
                executor.registerVisualizedAttachment( context );
                // 후처리 체인이 톤맵까지 하면 자동 노출을 이 그리기 앞에서 측정한다(Tonemap 패스와 같은 자리).
                executor._autoExposure.recordAutoExposure( context, *context._pView, passDesc );
                // FSR 1 로 키우는 뷰는 렌더 패스를 열기 전에 EASU 를 중간 RT 에 그리고, 아래에서 블릿 대신 RCAS 로 그린다(prepareUpscale 이 셋업에서 정했다).
                const bool bUpscale = executor._upscale.recordUpscaleEasu( context, *context._pView, sourceName );
                // 사각형이면 뷰포트로 그 안에만 그린다. 전체 화면 삼각형이 사각형을 채우고 원본 전체를 그 안에 늘인다.
                // 정수 업스케일이면 원본 크기 × 배율을 사각형 가운데에 놓는다 — 셰이더가 점 샘플(SW_PASS_FLAG_POINT_UPSCALE)이라 원본 픽셀이 배율 × 배율 칸이다.
                RHILogicalViewport viewport{ static_cast<float32>( outputWidth ), static_cast<float32>( outputHeight ) };
                if ( bFullRect == false )
                {
                    const float4& rect = activeView._settings._screenRect;
                    viewport._x        = rect._x * static_cast<float32>( outputWidth );
                    viewport._y        = rect._y * static_cast<float32>( outputHeight );
                    viewport._width    = rect._z * static_cast<float32>( outputWidth );
                    viewport._height   = rect._w * static_cast<float32>( outputHeight );
                    if ( upscaleZoom > 0 )
                    {
                        // Present 원본은 출력 공간이다(시간 업스케일이 없으면 렌더 공간과 같은 크기).
                        const TransientAttachmentPool& pool = context._pView->_transientPool;
                        viewport._x                         = static_cast<float32>( computeUpscaleOffset(
                            static_cast<uint32>( viewport._x ), static_cast<uint32>( viewport._width ), pool.getOutputWidth(), upscaleZoom ) );
                        viewport._y                         = static_cast<float32>( computeUpscaleOffset(
                            static_cast<uint32>( viewport._y ), static_cast<uint32>( viewport._height ), pool.getOutputHeight(), upscaleZoom ) );
                        viewport._width                     = static_cast<float32>( pool.getOutputWidth() * upscaleZoom );
                        viewport._height                    = static_cast<float32>( pool.getOutputHeight() * upscaleZoom );
                    }
                }
                // 대상 하나에 그린다. 미리 돌린 백버퍼면 렌더 영역은 실제 이미지 크기, 뷰포트는 돌린 자리이고 정점 단계가 클립 위치를 돌린다(fullscreen.hlsli).
                const auto drawTo = [&]( const FrameGraphExecutor::PresentTarget& to )
                {
                    const RHISurfaceRotation rotation = to.getRotation();
                    context.beginRenderPass( RHIRenderPassBeginInfo::color( to._texture, outputLoad, outputClear ).setExtent( rotation.getPhysicalExtent() ) );
                    if ( bFullRect == false )
                        context._pCmd->setViewport( rotation.mapLogicalViewport( viewport ) );
                    // PSO 는 대상의 실제 포맷으로 고른다. 렌더 타깃 포맷은 PSO 의 일부라 대상마다 PSO 가 다르다. 셋업에 없으면 findOutputPSO 가 멈춘다(복사로 대신하지 않는다).
                    if ( bUpscale )
                        executor._upscale.drawUpscaleRcas( context, *context._pView, to._format, rotation.getQuarterTurns() );
                    else
                        executor.drawFullscreen( context, executor._psoManager.findOutputPSO( "Present", to._format ), rotation.getQuarterTurns() );
                    context.endRenderPass();
                };
                drawTo( target );
                // 미리 돌린 화면은 같은 그리기를 화면에 한 번 더 한다(`shouldDrawCaptureOnScreen`). 돌리지 않은 화면은 `copyCaptureAndDrawDevOverlay` 이 복사한다.
                if ( executor.shouldDrawCaptureOnScreen( target ) )
                    drawTo( executor.resolveScreenTarget( target ) );
            }
            else
            {
                // 원본이 없으면 PSO 없이(백엔드 기본 파이프라인으로) 대신 그리지 않는다. 출력 대상의 상태는 옮기지 않는다 — 뒤의 복사 · 겹치기 · 렌더 스레드 UI 패스가 스스로 맞춘다
                // (렌더 패스 · 블릿이 대상 상태를 옮긴다). 패스 기록 면에는 텍스처 전이가 없다. 잃은 장치에서 못 만든 원본은 손실의 결과라 알리지 않는다(한 번 표시도 쓰지 않는다).
                if ( executor._pDevice->isDeviceLost() == false )
                    SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.PresentSourceColorNo", "Present source color has no transient (its allocation failed) - the output is not drawn" );
            }
            executor.copyCaptureAndDrawDevOverlay( context, passDesc, target ); // Canvas 패스가 없는 파이프라인은 Present 가 마지막 쓰기다
        }

        /** @brief 화면 2D 를 주 출력에 그립니다. 주 출력에 마지막으로 그리는 뷰의 계획에만 있습니다. */
        static void executeCanvasPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // 화면 2D 를 주 출력(Present 가 그린 것)에 기존 내용을 유지한 채(Load) 그린다. 주 출력에 마지막으로 그리는 뷰만 여기 온다
            // (`_pMainOutputCanvasView` — 화면 사각형 뷰가 있으면 그 마지막 것, 없으면 주 시점. 다른 뷰는 `applyRecordPassSelection` 이 뺐다). 그래야 PiP · 분할 화면이 UI 를 덮지 않는다.
            // 그릴 것이 없으면 렌더 패스를 열지 않는다. 대상 전체가 뷰포트다(화면 사각형 설정과 무관).
            FramePassContext&                       context = input._context;
            const FrameGraphExecutor::PresentTarget target  = executor.resolvePresentTarget( *context._pView, false );
            const CanvasFrameData&                  frame   = executor._state._canvasRenderer.getFrame();
            const bool                              bDraw   = frame.getMainOutput().isEmpty() == false && target._width > 0 && target._height > 0;
            if ( bDraw )
            {
                const CanvasDrawList& list     = frame.getMainOutput();
                const uint32          quadBase = executor._state._canvasRenderer.getMainQuadBase();
                executor.drawCanvasTo( context, target, list, quadBase, frame._colorVisionMode );
                // 미리 돌린 화면은 캡처를 복사로 옮길 수 없어 화면에 한 번 더 그린다(Present 가 화면에도 그렸다).
                if ( executor.shouldDrawCaptureOnScreen( target ) )
                    executor.drawCanvasTo( context, executor.resolveScreenTarget( target ), list, quadBase, frame._colorVisionMode );
            }
            executor.copyCaptureAndDrawDevOverlay( context, input._passDesc, target );
        }

        static inline const ViewPassExecutorRegistration s_tonemapExecutor{ "Tonemap", &PassExecutorBody<OutputPassExecutor>::executeTonemapPass };
        static inline const ViewPassExecutorRegistration s_presentExecutor{ "Present", &PassExecutorBody<OutputPassExecutor>::executePresentPass };
        static inline const ViewPassExecutorRegistration s_canvasExecutor{ "Canvas", &PassExecutorBody<OutputPassExecutor>::executeCanvasPass };
    };
} // namespace sw
