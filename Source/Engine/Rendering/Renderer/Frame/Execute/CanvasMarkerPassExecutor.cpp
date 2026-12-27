/**
 * @file CanvasMarkerPassExecutor.cpp
 * @brief 화면 마커 투영의 프레임 패스 실행 원형입니다 — 캔버스 업로드가 올린 앵커 원소를 GPU 가 덮어쓴다(`CanvasRenderer::recordMarkerProjection`).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    namespace
    {
        struct CanvasMarkerPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 화면 마커 원형의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<CanvasMarkerPassExecutor>
    {
        /** @brief 화면 마커 투영을 기록합니다. 마커가 있는 프레임에만 버퍼를 등록했다(`beginFrame`). */
        static void dispatchCanvasMarkers( const FramePassExecuteContext& pass )
        {
            FramePassRecorder&            recorder     = pass._recorder;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 캔버스 업로드(기록 전)가 올린 앵커 원소를 GPU 가 덮어쓴다. 주 출력 캔버스를 그리는 패스(뷰 그래프)보다 앞이다. 전이는 그래프가 낸다(`CanvasMarkers`).
            // 마커가 있는 프레임에만 등록했다(`beginFrame`). 판정을 다시 하지 않는다.
            if ( graphContext.isRegistered( RenderGraphBufferUAV{ FrameGraphResource::canvasMarkers() } ) == false )
                return;
            recorder._state._canvasRenderer.recordMarkerProjection( cmd, recorder._psoManager.getComputePSO( "CanvasMarker" ), recorder._state._gpuScene.getInstanceBuffer()._buffer,
                                                                    recorder._state._gpuScene.getInstanceBuffer()._srv, recorder._instancePlaceholder._srv,
                                                                    recorder._state.getMainView()._settings._viewMode == RenderViewMode::MarkerSlots );
        }
    };

    namespace
    {
        const FramePassExecutorRegistration s_canvasMarkerExecutor{ "CanvasMarker", &PassExecutorBody<CanvasMarkerPassExecutor>::dispatchCanvasMarkers };
    } // namespace
} // namespace sw
