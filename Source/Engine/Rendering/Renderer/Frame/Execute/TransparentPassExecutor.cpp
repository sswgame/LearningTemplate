/**
 * @file TransparentPassExecutor.cpp
 * @brief 정렬 반투명의 실행 원형입니다 — 메시 투명 배치와 입자를 그 뷰의 한 순서로 섞어 선언한 컬러 출력에 그린다(`FrameRecorder::drawTransparentQueue`).
 * @details 원본 색 입력(SourceColor 역할)을 다른 첨부로 선언했으면 그 위에 섞도록 먼저 복사한다.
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
        struct TransparentPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 정렬 반투명 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<TransparentPassExecutor>
    {
        /** @brief 투명 큐(메시 투명 배치와 입자)입니다. */
        static void executeTransparentPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 타깃은 선언한 컬러 출력이다. 원본 색 입력(SourceColor 역할)을 다른 첨부로 선언했으면 그 위에 섞도록 먼저 복사한다
            // — 옛 코드는 타깃 이름이 TransparentColor 일 때 LitColor · SceneColor 이름으로 원본을 짐작했다.
            FramePassContext&    context     = input._context;
            const hashed_string& colorTarget = input._listDeclaredColor[0]._attachment;
            for ( const RenderGraphPassDesc::ResolvedAttachment& sourceInput : input._passDesc._listResolvedInput )
            {
                const bool bSeparateSource = sourceInput._role == EngineTextureRole::SourceColor && sourceInput._attachment != colorTarget;
                if ( bSeparateSource == false )
                    continue;
                (void)recorder.copyAttachment( context, sourceInput._attachment, colorTarget );
                break;
            }

            // 장면 색 사본(SceneColorCopy 패스가 반투명 앞에 떠 둔 것)을 선언했으면 역할로 건다 — 물의 굴절이 읽는다. 선언하지 않은 파이프라인은 걸지 않고 셰이더는 kInvalidIndex 로 안다.
            // 장면 깊이 사본(SceneDepthCopy 패스 출력)도 같다 — 물의 화면 공간 두께가 읽는다. 반투명은 장면 깊이를 깊이 붙임으로 쥐고 있어 그 깊이를 샘플할 수 없다.
            recorder.registerDeclaredInputs( context, input._passDesc );

            // 깊이는 보통 앞 패스가 썼다(Load). 불투명을 멀티샘플 깊이에 그리는 파이프라인의 와이어프레임 보기는 프리패스가 빠져 아무도 쓰지 않았다 — 그때는 지운다.
            if ( recorder.beginColorPass( context, colorTarget, input._passDepth, RHIRenderPassLoadOp::Load, recorder.getColorLoadFor( input._passDepth ) ) == false )
                return;
            // 메시 투명 배치와 입자(방출기 하나 = 후보 하나)를 그 뷰의 한 순서로 섞어 그린다(GPUSceneBuilder::populateParticleBatches · computeViewTransparentOrders).
            SW_ASSERT( input._bTransparentBatch );
            recorder.drawTransparentQueue( context, recorder._psoManager.getPassPSO( input._passDesc ) );
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_transparentExecutor{ "Transparent", &PassExecutorBody<TransparentPassExecutor>::executeTransparentPass };
    } // namespace
} // namespace sw
