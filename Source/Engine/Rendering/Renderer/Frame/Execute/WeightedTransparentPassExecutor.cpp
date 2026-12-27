/**
 * @file WeightedTransparentPassExecutor.cpp
 * @brief 순서 무관 반투명 누적의 실행 원형입니다 — `MATERIAL_ORDER_INDEPENDENT` 배치를 선언한 두 컬러 출력(가중 색 · 투과율, 무게)에 더한다.
 * @details 정렬이 없어 배치 목록 차례로 그린다. 그런 배치가 없는 뷰는 뷰 패스 고르기가 패스를 뺐다. 선언한 컬러 출력을 모두 열고 씬 메시를 그리는 가장 단순한 지오메트리 원형이다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FramePassContext.h"

namespace sw
{
    namespace
    {
        void recordWeightedTransparentPass( const ViewPassExecuteContext& pass )
        {
            const RHIPipelineStateHandle pso = pass.getPassPSO();
            if ( pso == nullptr || pass.beginDeclaredColorPass() == false )
                return;
            pass.drawSceneMeshes( pso );
            pass._context.endRenderPass();
        }

        const ViewPassExecutorRegistration s_weightedTransparentExecutor{ "WeightedTransparent", &recordWeightedTransparentPass };
    } // namespace
} // namespace sw
