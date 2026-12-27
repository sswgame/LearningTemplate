/**
 * @file PostProcessMaterialPassExecutor.cpp
 * @brief 후처리 머티리얼의 실행 원형입니다 — 지금 뷰의 그 자리 블렌더블을 목록 차례로 원본 위에 무게만큼 그린다(머티리얼마다 풀스크린 하나).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct PostProcessMaterialPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 후처리 머티리얼 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<PostProcessMaterialPassExecutor>
    {
        /**
         * @brief 후처리 머티리얼 패스입니다 — 지금 뷰의 그 자리 블렌더블을 목록 차례로 원본 위에 무게만큼 그립니다(머티리얼마다 풀스크린 하나, 원소 버퍼를 g_SwMaterials 로).
         * @details 톤맵 앞 · 뒤 자리는 원본을 출력에 복사한 뒤 그리고(그릴 것이 없는 뷰는 셋업이 출력을 원본에 이어 기록하지 않는다), 톤맵 대신 자리는 톤맵 출력 위에 바로 그린다.
         *          같은 자리의 둘째 머티리얼부터는 앞 결과의 사본을 원본으로 읽는다(언리얼처럼 이어 읽는다 — `FramePostProcessMaterials::prepareChain`).
         */
        static void executePostProcessMaterialPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 후처리 머티리얼이다(언리얼 Post Process Material). 셋업(`FramePostProcessMaterials::prepareView`)이 뷰마다 PSO · 원소 버퍼를 정해 두었다 — 여기서는 그리기만 한다.
            const PostProcessBlendableLocation location  = input._passDesc._blendableLocation;
            const bool                         bReplaces = location == PostProcessBlendableLocation::ReplacingTonemap;
            const hashed_string&               target    = input._listDeclaredColor[0]._attachment;
            // 톤맵 앞 · 뒤 자리에 그릴 것이 없는 뷰는 셋업이 출력 이름을 원본에 이었다(`applyViewPassSelection`) — 기록하지 않는다.
            if ( bReplaces == false && recorder.getActivePool().isForwarded( target ) )
                return;
            const vector<FrameViewTarget::PostProcessMaterialPass>& listDraw = recorder._pActiveView->_listPostProcessMaterialPass;
            if ( bReplaces && recorder.hasPostProcessMaterialDraw( *recorder._pActiveView, location ) == false )
                return; // 톤맵 출력이 이미 맞다
            FramePassContext&                              context      = input._context;
            const RenderGraphPassDesc::ResolvedAttachment* pSourceInput = input._passDesc.findInputByRole( EngineTextureRole::SourceColor );
            SW_ASSERT( pSourceInput != nullptr ); // 입력 계약의 필수 역할이다(로드가 검사했다)
            if ( pSourceInput == nullptr )
                return;
            if ( bReplaces == false )
            {
                // 출력을 원본으로 채운다 — 머티리얼은 그 위에 무게만큼 섞는다(무게 0.5 면 반만 바뀐다). 둘은 형식 · 크기가 같다(검증 3-6).
                if ( recorder.copyAttachment( context, pSourceInput->_attachment, target ) == false )
                    return;
            }
            recorder.registerDeclaredInputs( context, input._passDesc );
            if ( recorder.beginColorPass( context, target, hashed_string{}, RHIRenderPassLoadOp::Load, RHIRenderPassLoadOp::Load ) == false )
                return;
            const RHITextureHandle targetTexture = recorder.findTransient( target );
            for ( const FrameViewTarget::PostProcessMaterialPass& draw : listDraw )
            {
                const bool bNotDrawable = draw._pso == nullptr || draw._buffer == nullptr || draw._srv == kInvalidDescriptorIndex;
                if ( draw._location != location || bNotDrawable )
                    continue;
                // 둘째부터는 앞 결과를 읽는다 — 출력을 뷰의 사본으로 옮기고 원본 역할을 그 사본으로 바꾼다(그리는 동안 같은 텍스처를 읽을 수 없다).
                // 원본 번호는 루트 상수(g_SwDrawSource)라 다시 등록해도 PassCB 칸은 그대로다.
                const bool bChained = draw._pChainSource != nullptr && draw._pChainSource->isValid() && targetTexture != nullptr;
                if ( bChained )
                {
                    context.endRenderPass();
                    context._pCmd->blitTexture( targetTexture, draw._pChainSource->_texture );
                    // 사본은 이 패스가 복사 대상으로 선언했다(`ViewGraphResource`, 이어 그리는 머티리얼이 있는 뷰만 등록). 다음 머티리얼이 읽도록 셰이더 읽기로 옮긴다.
                    context._pGraphPass->transition( location == PostProcessBlendableLocation::BeforeTonemap ? ViewGraphResource::getPostProcessChainBeforeTonemap()
                                                                                                             : ViewGraphResource::getPostProcessChainAfterTonemap(),
                                                     RenderGraphAccess::ShaderRead );
                    context._resourceRegistry.registerTexture( EngineTextureRole::SourceColor, draw._pChainSource->_texture, draw._pChainSource->_srv );
                    if ( recorder.beginColorPass( context, target, hashed_string{}, RHIRenderPassLoadOp::Load, RHIRenderPassLoadOp::Load ) == false )
                        return;
                }
                // 무게는 그리기마다의 루트 상수다(post_process_material_main.hlsli 의 g_SwDrawWeight). 머티리얼은 원소 하나짜리 버퍼의 0 번이다.
                context._drawRoot._weight = draw._weight;
                context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Materials, draw._buffer, draw._srv );
                context._drawRoot._materialCount = 1u;
                context.setPipeline( draw._pso );
                if ( recorder.bindForDraw( context, draw._pso, kInvalidDescriptorIndex, draw._pTextureSRV ) )
                    context._pCmd->draw( 3, 0 );
            }
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_postProcessMaterialExecutor{ "PostProcessMaterial", &PassExecutorBody<PostProcessMaterialPassExecutor>::executePostProcessMaterialPass };
    } // namespace
} // namespace sw
