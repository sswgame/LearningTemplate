/**
 * @file GPUCullPassExecutor.cpp
 * @brief GPU 컬링의 프레임 패스 실행 원형입니다 — 이번 프레임 차례 수로 슬롯마다 컬링 · 정렬을 돌린다.
 * @details 컬링 일감 · 2 단계 가림의 상태는 프레임 시작(`beginFrame`)과 뷰 그래프의 뒤 단계(`recordLateOcclusion`)가 함께 써 디스패치는 `FramePassRecorder::dispatchCullAndSort` 에 있다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    namespace
    {
        struct GPUCullPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief GPU 컬링 원형의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<GPUCullPassExecutor>
    {
        /** @brief 프레임 패스 `GPUCull` 입니다. 이번 프레임 차례 수로 `dispatchCullAndSort` 를 부른다. */
        static void dispatchGPUCull( const FramePassExecuteContext& pass )
        {
            FramePassRecorder&            recorder     = pass._recorder;
            const RenderGraphPassContext& graphContext = pass._graph;
            recorder.dispatchCullAndSort( graphContext, recorder._state._gpuScene.getInstanceOrderCount() ); // 차례마다 스레드 하나(인스턴스 버퍼는 칸 순 — 차례 → 칸 목록으로 찾는다)
        }
    };

    namespace
    {
        const FramePassExecutorRegistration s_gpuCullExecutor{ "GPUCull", &PassExecutorBody<GPUCullPassExecutor>::dispatchGPUCull };
    } // namespace
} // namespace sw
