/**
 * @file WeightedTransparentPassExecutor.cpp
 * @brief 순서 무관 반투명 누적의 실행 원형입니다 — `MATERIAL_ORDER_INDEPENDENT` 배치를 선언한 두 컬러 출력(가중 색 · 투과율, 무게)에 더한다.
 * @details 정렬이 없어 배치 목록 차례로 그린다. 그런 배치가 없는 뷰는 뷰 패스 고르기가 패스를 뺐다. 선언한 컬러 출력을 모두 열고 씬 메시를 그리는 가장 단순한 지오메트리 원형이다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct WeightedTransparentPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 순서 무관 반투명 누적 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<WeightedTransparentPassExecutor>
    {
        static void executeWeightedTransparentPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder&               recorder = input._recorder;
            const RHIPipelineStateHandle pso      = recorder._psoManager.getPassPSO( input._passDesc );
            if ( pso == nullptr || recorder.beginDeclaredColorPass( input ) == false )
                return;
            recorder.drawSceneMeshes( input._context, pso, input._bTransparentBatch );
            input._context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_weightedTransparentExecutor{ "WeightedTransparent", &PassExecutorBody<WeightedTransparentPassExecutor>::executeWeightedTransparentPass };
    } // namespace
} // namespace sw
