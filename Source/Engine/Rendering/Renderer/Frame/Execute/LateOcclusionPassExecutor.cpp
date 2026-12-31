/**
 * @file LateOcclusionPassExecutor.cpp
 * @brief 2 단계 가림의 뒤 단계 실행 원형입니다 — 깊이 프리패스가 그린 깊이로 HZB 를 다시 짓고 앞 단계에서 가려졌던 것만 다시 컬링한다.
 * @details HZB 는 `FramePassExecutor::recordSceneDepthHZB` 가 짓고 컬링은 `FrameGPUCulling::recordLateOcclusion` 이 기록한다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGPUCulling.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    namespace
    {
        struct LateOcclusionPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 뒤 단계 가림 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<LateOcclusionPassExecutor>
    {
        /** @brief 2 단계 가림의 뒤 단계입니다(`FrameGPUCulling::recordLateOcclusion`). */
        static void executeLateOcclusionPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // 깊이 프리패스가 그린 깊이로 HZB 를 다시 짓고 앞 단계에서 가려졌던 것만 다시 컬링해 이 뒤 불투명 패스가 함께 그린다.
            // 자원은 모두 이 패스의 선언이다. 돌지 않는 뷰 · 프레임에는 자원을 등록하지 않고(`FramePassExecutor::registerViewGraphResources`) 계획에서도 뺀다(`FrameViewResources::applyRecordPassSelection`).
            const RenderGraphPassContext& graphContext = *input._context._pGraphPass;
            if ( graphContext.isRegistered( ViewGraphResource::getOccludedOrders() ) == false || graphContext.getCommandList() == nullptr )
                return;
            const FrameViewTarget&      view = *executor._pActiveView;
            const RenderGraphDepthWrite sceneDepth{ AttachmentNames::getBuiltin()._sceneDepth };
            // 못 지으면 판정 없이(발자국 0) 돌아 적힌 차례를 모두 그린다 — 빠뜨리는 것보다 더 그리는 쪽이다.
            // 장면 깊이는 이 패스가 깊이 쓰기로 선언했다 — 복사 동안만 셰이더 읽기로 옮기고 끝나면 되돌려 그래프가 아는 상태(깊이 쓰기)와 맞춘다. 뒤 단계가 돌지 않는 프레임에는 전이가 없다.
            graphContext.transition( sceneDepth, RenderGraphAccess::ShaderRead );
            const HZBPyramid pyramid = executor._framePassExecutor.recordSceneDepthHZB( graphContext, view );
            graphContext.transition( sceneDepth, RenderGraphAccess::DepthWrite );
            executor._gpuCulling.recordLateOcclusion( graphContext, view, pyramid );
        }

        static inline const ViewPassExecutorRegistration s_lateOcclusionExecutor{ "LateOcclusion", &PassExecutorBody<LateOcclusionPassExecutor>::executeLateOcclusionPass };
    };
} // namespace sw
