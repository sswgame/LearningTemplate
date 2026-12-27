/**
 * @file GeometryPassExecutor.cpp
 * @brief 씬 메시를 그리는 실행 원형입니다 — 일반 지오메트리(깊이 프리패스 · 메시 외곽선 색 · 깊이 · 화면 왜곡 누적 · 순서 무관 반투명 누적) · 포워드 불투명 · G버퍼 · 인스턴스 강조.
 * @details 모두 렌더 패스를 열고 `FrameRecorder::drawSceneMeshes` 로 배치를 그린다. 타깃 · 배치 목록 · 가닥 머리카락 깊이 · 도는 뷰가 종류의 줄(칸)만으로 정해지는 종류는
 *          일반 원형 `Geometry` 하나로 돈다 — 그런 종류는 패스 종류 표에 줄만 더한다. 줄의 칸으로 못 적는 일(깊이 프리패스 뒤의 슬롯 고르기 · 역할로 고르는 MRT · 강조 방식)이 있는 종류만 제 원형을 둔다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        struct GeometryPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 지오메트리 원형들의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<GeometryPassExecutor>
    {
        /**
         * @brief 선언한 컬러 출력에서 역할로 고르고, 그 역할을 받은 출력이 없으면 선언 순서(@p orderIndex)로 고릅니다.
         * @param pTaken 이미 다른 역할로 고른 출력(건너뛴다)입니다.
         */
        static const hashed_string* pickColorOutput( const vector<RenderGraphPassDesc::ResolvedAttachment>& listDeclaredColor, EngineTextureRole role,
                                                     size_t orderIndex, const hashed_string* pTaken )
        {
            const RenderGraphPassDesc::ResolvedAttachment* pByRole = VectorUtil::findBy<&RenderGraphPassDesc::ResolvedAttachment::_role>( listDeclaredColor, role );
            if ( pByRole != nullptr )
                return &pByRole->_attachment;
            if ( orderIndex >= listDeclaredColor.size() || &listDeclaredColor[orderIndex]._attachment == pTaken )
                return nullptr;
            return &listDeclaredColor[orderIndex]._attachment;
        }

        /**
         * @brief 일반 지오메트리 원형입니다 — 종류의 줄이 정한 타깃을 열고 씬 메시를 그립니다. 깊이 프리패스 · 메시 외곽선(색 · 깊이) · 화면 왜곡 누적 · 순서 무관 반투명 누적이 이 하나로 돈다.
         * @details 종류마다 다른 것은 모두 줄의 칸이다: 타깃(`DepthOnly` 면 깊이만, 아니면 선언한 컬러 출력 모두와 깊이), 배치 목록(`DrawsTransparentBatch`), 그릴 머티리얼(패스 거르기),
         *          가닥 머리카락 깊이(`DrawsStrandHair`), 도는 뷰(`_viewCondition` — 뷰 패스 고르기가 뺀 패스는 여기 오지 않는다).
         *          PSO 가 없어도 타깃은 연다 — 첫 쓰기의 지우기가 빠지면 출력을 읽는 패스(왜곡 적용 · 가중 합성)가 지난 프레임의 내용을 읽는다.
         */
        static void executeGeometryPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder&            recorder = input._recorder;
            FramePassContext&         context  = input._context;
            const RenderPassKindInfo& passKind = RenderPassKindInfo::find( input._passType );
            if ( passKind.isDepthOnly() )
                recorder.beginDepthOnlyPass( context, input._passDepth, recorder.getColorLoadFor( input._passDepth ) );
            else if ( recorder.beginDeclaredColorPass( input ) == false )
                return;
            recorder.drawSceneMeshes( context, recorder._psoManager.getPassPSO( input._passDesc ), input._bTransparentBatch );
            // 색 패스가 가닥을 그리는 주 시점만 깊이를 미리 적는다.
            if ( passKind.shouldDrawStrandHairDepth() && recorder._pActiveView == recorder._pMainView )
                (void)recorder.drawStrandHairDepth( context, 0.0f );
            context.endRenderPass();
        }

        /** @brief ForwardOpaque · ForwardOnlyOpaque 입니다. 그림자 맵 입력을 바인딩하고 선언한 첫 컬러 출력에 그립니다. */
        static void executeForwardOpaquePass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // ForwardOnlyOpaque 는 디퍼드의 G버퍼가 뺀 배치(MATERIAL_FORWARD_ONLY — 툰)만 조명 패스가 쓴 색과 장면 깊이 위에 그린다(거르기는 shouldDrawBatchInPass).
            // 첨부는 앞 패스가 이미 썼으므로 getColorLoadFor 가 Load 를 고른다.
            // 그림자 맵은 선언한 입력 중 ShadowMap · LocalShadowMap 역할이다(첨부의 `_role` 또는 원본 이름). 선언하지 않은 파이프라인(2D)은 그림자를 바인딩하지 않는다.
            // 접촉 그림자 마스크 · DBuffer 셋 · 구름 그림자 맵 · AO 는 그 패스가 이 뷰에서 돌았을 때만 걸린다(출력이 없으면 셰이더는 1 · "덮지 않음").
            FramePassContext& context = input._context;
            recorder.registerDeclaredInputs( context, input._passDesc );
            // 화면 속도를 선언했으면 [색, 속도] 두 타깃이다(검증 3-3, 셰이더 SV_TARGET0 · 1).
            if ( recorder.beginDeclaredColorPass( input ) == false )
                return;
            // 2 단계 가림의 뒤 단계가 더한 인스턴스는 프리패스에 없었다 — 깊이를 쓰지 않으면 뒤에 그리는 하늘 · 겹친 면이 덮는다.
            // 멀티샘플 깊이에 그리는 파이프라인의 프리패스는 단일 샘플 깊이(가림 · AO · 데칼이 읽는다)만 썼다 — 이 패스가 자기 깊이를 쓴다.
            // 프리패스가 돌았는지는 뷰 패스 고르기의 답이다 — 이 뷰에서 켜진 프리패스는 이 패스보다 앞서 깊이를 썼다(일반 원형은 켜진 패스의 타깃을 늘 연다).
            const RenderGraphPassDesc* const pPrepass          = recorder._pipelineResource.findUniquePass( "DepthPrepass" );
            const bool                       bSameDepth        = pPrepass != nullptr && pPrepass->_depthAttachment == input._passDepth;
            const bool                       bNoLateInstances  = recorder._pActiveView != recorder._pMainView || recorder._framePassRecorder.hasLatePhaseRun() == false;
            const bool                       bPrepassRan       = recorder.isPassEnabledInView( pPrepass ) && bSameDepth;
            const bool                       bPrepassCoversAll = bPrepassRan && bNoLateInstances;
            // 깊이를 쓰지 않는 슬롯은 종류 표가 고른다(이 종류를 대신 그리는 내부 슬롯 — `RenderPassKindInfo::getDepthPrimedSlot`). 슬롯이 없는 종류는 늘 자기 PSO 로 그린다.
            const RenderPassKindInfo&    passKind        = RenderPassKindInfo::find( input._passType );
            const bool                   bUsePrimedSlot  = passKind.getDepthPrimedSlot().empty() == false && bPrepassCoversAll;
            const RHIPipelineStateHandle psoNoDepthWrite = bUsePrimedSlot ? recorder._psoManager.getEnginePSO( passKind.getDepthPrimedSlot() ) : nullptr;
            const RHIPipelineStateHandle psoForward      = psoNoDepthWrite != nullptr ? psoNoDepthWrite : recorder._psoManager.getPassPSO( input._passDesc );
            recorder.drawSceneMeshes( context, psoForward, input._bTransparentBatch );
            if ( passKind.shouldDrawStrandHairColor() && recorder._pActiveView == recorder._pMainView )
                drawStrandHair( recorder, context );
            context.endRenderPass();
        }

        /** @brief 주 시점의 불투명 메시 뒤에 가닥 머리카락을 그립니다(`StrandHairRenderer`). PSO 나 그룸이 없으면 아무것도 하지 않습니다. */
        static void drawStrandHair( FrameRecorder& recorder, FramePassContext& context )
        {
            const RHIPipelineStateHandle pso       = recorder._state._strandHairRenderer.findPSO( recorder._psoManager );
            const bool                   bNoTarget = recorder._pDevice == nullptr || context._pCmd == nullptr;
            if ( bNoTarget || pso == nullptr )
                return;
            context.setPipeline( pso );
            if ( recorder.bindForDraw( context, pso, kInvalidDescriptorIndex ) )
                recorder._state._strandHairRenderer.draw( *context._pCmd );
        }

        /** @brief G버퍼(알베도 · 노멀 MRT)입니다. 노멀 출력이 없거나 PSO 가 없으면 그리지 않습니다. */
        static void executeGBufferPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 알베도 · 노멀 · 머티리얼 · 속도 · 사용자 칸 · 장면 색은 역할로 고른다(첨부의 `_role` 또는 원본 이름). 역할이 없으면 선언 순서(GBufferLayout 의 MRT 순서)다.
            // 한 MRT 패스로 여섯 다 쓴다(네 백엔드 모두 MRT 8 장을 보장한다). 컬러 출력 수가 표의 값이 아닌 G버퍼는 검증(3-2)이 거부한다. 장면 색에는 자체 발광을 미리 적는다.
            FramePassContext&    context         = input._context;
            const hashed_string& passDepth       = input._passDepth;
            const hashed_string* pAlbedoTarget   = pickColorOutput( input._listDeclaredColor, EngineTextureRole::GBufferAlbedo, 0, nullptr );
            const hashed_string* pNormalTarget   = pickColorOutput( input._listDeclaredColor, EngineTextureRole::GBufferNormal, 1, pAlbedoTarget );
            const hashed_string* pMaterialTarget = pickColorOutput( input._listDeclaredColor, EngineTextureRole::GBufferMaterial, 2, pNormalTarget );
            // 화면 속도는 명세의 넷째 슬롯이다(GBufferLayout::kVelocitySlot — 셰이더 SV_TARGET3). 사용자 칸 · 장면 색(자체 발광)이 뒤를 잇는다(SV_TARGET4 · 5).
            const hashed_string*         pVelocityTarget = pickColorOutput( input._listDeclaredColor, EngineTextureRole::Velocity, GBufferLayout::kVelocitySlot, pMaterialTarget );
            const hashed_string*         pCustomTarget   = pickColorOutput( input._listDeclaredColor, EngineTextureRole::GBufferCustomData, GBufferLayout::kVelocitySlot + 1, pVelocityTarget );
            const hashed_string*         pSceneTarget    = pickColorOutput( input._listDeclaredColor, EngineTextureRole::SourceColor, GBufferLayout::kVelocitySlot + 2, pCustomTarget );
            const bool                   bHasTargets     = pAlbedoTarget != nullptr && pNormalTarget != nullptr && recorder.findTransient( *pNormalTarget ) != nullptr &&
                                                           pMaterialTarget != nullptr && recorder.findTransient( *pMaterialTarget ) != nullptr && pVelocityTarget != nullptr && recorder.findTransient( *pVelocityTarget ) != nullptr &&
                                                           pCustomTarget != nullptr && recorder.findTransient( *pCustomTarget ) != nullptr && pSceneTarget != nullptr && recorder.findTransient( *pSceneTarget ) != nullptr;
            const RHIPipelineStateHandle psoGBuffer      = recorder._psoManager.getPassPSO( input._passDesc );
            if ( bHasTargets == false || psoGBuffer == nullptr )
                return;
            const hashed_string&      albedoTarget = *pAlbedoTarget;
            const hashed_string       arrName[]    = { albedoTarget, *pNormalTarget, *pMaterialTarget, *pVelocityTarget, *pCustomTarget, *pSceneTarget };
            const RHIRenderPassLoadOp arrLoad[]    = { recorder.getColorLoadFor( albedoTarget ), recorder.getColorLoadFor( *pNormalTarget ), recorder.getColorLoadFor( *pMaterialTarget ),
                                                       recorder.getColorLoadFor( *pVelocityTarget ), recorder.getColorLoadFor( *pCustomTarget ), recorder.getColorLoadFor( *pSceneTarget ) };
            static_assert( sizeof( arrName ) / sizeof( arrName[0] ) == GBufferLayout::kAttachmentCount, "G버퍼 패스의 MRT 는 GBufferLayout 의 첨부 수다" );
            // 선언 입력은 DBuffer 셋뿐이다(계약) — 이 뷰에 데칼이 없으면 출력이 없어 걸지 않고, 셰이더는 "덮지 않음" 을 읽는다.
            // 패스를 열기 전에 건다 — 입력을 셰이더 읽기로 옮기는 전이는 패스 밖의 일이라 열린 패스를 닫는다(데칼이 켜지면 G버퍼 드로우가 모두 빠져 하늘만 남았다).
            recorder.registerDeclaredInputs( context, input._passDesc );
            if ( recorder.beginColorPassMrt( context, arrName, arrLoad, GBufferLayout::kAttachmentCount, passDepth, recorder.getColorLoadFor( passDepth ) ) == false )
                return;
            recorder.drawSceneMeshes( context, psoGBuffer, input._bTransparentBatch );
            context.endRenderPass();
        }

        /** @brief 인스턴스 강조 패스(HighlightOutline · HighlightSense · 실루엣 HighlightOccludedMask · HighlightOccluded)를 실행합니다. 패스의 강조 방식이 있는 배치만 그리고, 그 안에서 그 방식의 인스턴스만 정점이 남습니다. */
        static void executeHighlightPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 인스턴스 강조 외곽선이다(highlight_outline.hlsl). 이 패스의 강조 방식이 있는 불투명 배치만 그리고(`shouldDrawHighlightBatch`), 그 안에서 그 방식의 인스턴스만 정점이 남는다.
            // 배치 키가 아니라 배치의 요약 비트로 거르므로 강조를 켜고 꺼도 배치가 다시 나뉘지 않는다.
            if ( recorder.usesSceneEffects() == false )
                return;
            // 이 패스의 방식인 배치가 하나도 없으면 렌더 패스도 열지 않는다.
            if ( ( recorder._state._gpuScene.getHighlightStyleMask() & RenderPassKindInfo::find( input._passType ).getHighlightStyleMask() ) == 0u )
                return;
            FramePassContext&            context     = input._context;
            const hashed_string&         passDepth   = input._passDepth;
            const hashed_string&         colorTarget = input._listDeclaredColor[0]._attachment;
            const RHIPipelineStateHandle pso         = recorder._psoManager.getPassPSO( input._passDesc );
            // 렌더 패스의 깊이 붙임은 PSO 의 깊이 형식을 따른다 — 깊이 테스트를 끈 감각 패스의 PSO 는 깊이가 없고, 둘이 다르면 Vulkan 은 그리지 않는다.
            const bool          bUsesDepth = recorder._psoManager.getCache().findDepthStencilFormat( pso ) != RHIFormat::Unknown;
            const hashed_string depthName  = bUsesDepth ? passDepth : hashed_string{};
            if ( recorder.beginColorPass( context, colorTarget, depthName, recorder.getColorLoadFor( colorTarget ), recorder.getColorLoadFor( passDepth ) ) == false )
                return;
            recorder.drawSceneMeshes( context, pso, false );
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_geometryExecutor{ "Geometry", &PassExecutorBody<GeometryPassExecutor>::executeGeometryPass };
        const ViewPassExecutorRegistration s_forwardOpaqueExecutor{ "ForwardOpaque", &PassExecutorBody<GeometryPassExecutor>::executeForwardOpaquePass };
        const ViewPassExecutorRegistration s_gbufferExecutor{ "GBuffer", &PassExecutorBody<GeometryPassExecutor>::executeGBufferPass };
        const ViewPassExecutorRegistration s_highlightExecutor{ "Highlight", &PassExecutorBody<GeometryPassExecutor>::executeHighlightPass };
    } // namespace
} // namespace sw
