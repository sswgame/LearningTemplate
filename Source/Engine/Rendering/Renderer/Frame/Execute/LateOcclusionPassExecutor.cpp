/**
 * @file LateOcclusionPassExecutor.cpp
 * @brief 2 단계 가림의 뒤 단계 실행 원형입니다 — 깊이 프리패스가 그린 깊이로 HZB 를 다시 짓고 앞 단계에서 가려졌던 것만 다시 컬링한다.
 * @details 컬링 슬롯 · HZB 를 프레임 패스 실행기가 가져 기록은 `FramePassRecorder::recordLateOcclusion` 이 한다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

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
        /** @brief 2 단계 가림의 뒤 단계입니다(`FramePassRecorder::recordLateOcclusion`). */
        static void executeLateOcclusionPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 깊이 프리패스가 그린 깊이로 HZB 를 다시 짓고 앞 단계에서 가려졌던 것만 다시 컬링해 이 뒤 불투명 패스가 함께 그린다.
            // 자원은 모두 이 패스의 선언이다. 돌지 않는 뷰 · 프레임에는 자원을 등록하지 않고(`FramePassRecorder::registerViewGraphResources`) 계획에서도 뺀다(`FrameViewResources::applyRecordPassSelection`).
            recorder._framePassRecorder.recordLateOcclusion( *input._context._pGraphPass, *recorder._pActiveView );
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_lateOcclusionExecutor{ "LateOcclusion", &PassExecutorBody<LateOcclusionPassExecutor>::executeLateOcclusionPass };
    } // namespace
} // namespace sw
