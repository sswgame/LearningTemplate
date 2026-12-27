/**
 * @file LensFlarePassExecutor.cpp
 * @brief 렌즈 플레어의 실행 원형입니다 — 주 시점의 스프라이트 구간마다 그리기 하나를 선언한 컬러 출력 위에 더한다. 스프라이트는 `LensFlareSpriteBuffer` 가 기록 전에 올렸다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct LensFlarePassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 렌즈 플레어 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<LensFlarePassExecutor>
    {
        /** @brief 렌즈 플레어 패스(`LensFlare`)를 실행합니다. 주 시점이 아니거나 스프라이트가 없으면 그리지 않습니다. 스프라이트는 `LensFlareSpriteBuffer` 가 기록 전에 올렸다. */
        static void executeLensFlarePass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 스프라이트는 주 시점의 투영으로 펼쳤다. 추가 뷰와 장면 효과를 빼는 보기 모드에서는 그리지 않는다. 출력 위에 더하므로 "그리지 않음" 은 아무것도 하지 않는 것이다.
            const RHIPipelineStateHandle pso     = recorder._psoManager.getPassPSO( input._passDesc );
            const LensFlareSpriteBuffer& sprites = recorder._state._lensFlare;
            const bool                   bDraws  = pso != nullptr && sprites.getSpriteCount() > 0 && recorder.isRenderingExtraView() == false &&
                                                   recorder.usesSceneEffects();
            if ( bDraws == false )
                return;

            FramePassContext&    context = input._context;
            const hashed_string& target  = input._listDeclaredColor[0]._attachment;
            recorder.registerDeclaredInputs( context, input._passDesc );
            if ( recorder.beginColorPass( context, target, hashed_string{}, recorder.getColorLoadFor( target ), RHIRenderPassLoadOp::Load ) == false )
                return;
            // drawFullscreen 과 같은 순서다. 스프라이트 버퍼는 PSO 와 공통 바인딩(bindForDraw) 뒤에 건다 — setPipelineState 가 슬롯 상태를 비운다(안개 패스와 같다).
            // 구간마다 그리기 하나 — Image 구간은 텍스처를 머티리얼 칸 0 으로 빌려 건다(데칼과 같다). 아직 읽는 중인 텍스처의 구간은 이번 프레임에 뺀다(흰 사각형으로 대신하지 않는다).
            for ( const LensFlareDrawRange& range : sprites.getDrawRanges() )
            {
                RHITextureSRVIndex arrTextureSRV[shaderslot::kMaterialTextureCount]{}; // 기본값이 무효 번호다
                uint32             textureIndex = kInvalidDescriptorIndex;
                if ( range._pTexturePath != nullptr )
                {
                    const Texture2D* pTexture = recorder._state._pathTextures.findReady( *range._pTexturePath ); // 청하기는 기록 전 셋업(`FrameRenderer`)이 했다
                    if ( pTexture == nullptr )
                        continue;
                    arrTextureSRV[0] = pTexture->getSRV();
                    textureIndex     = Texture2D::getMaterialTextureIndex( *recorder._pDevice, pTexture->getSRV(), 0, pTexture );
                }
                context._drawRoot._texture = textureIndex; // lens_flare.hlsl g_SwDrawTexture · g_SwDrawFirst
                context._drawRoot._first   = range._firstSprite;
                context.setPipeline( pso );
                if ( recorder.bindForDraw( context, pso, kInvalidDescriptorIndex, arrTextureSRV ) )
                {
                    context._pCmd->bindStructuredBuffer( sprites.getBuffer()._srv, shaderslot::kPassBuffer );
                    // 스프라이트 하나 = 모서리 여섯(정점 버퍼 없이 SV_VertexID 로 만든다 — lens_flare.hlsl). 구간의 시작은 루트 상수 g_SwDrawFirst 로 넘긴다(데칼과 같은 까닭).
                    context._pCmd->draw( range._spriteCount * 6u, 0 );
                }
            }
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_lensFlareExecutor{ "LensFlare", &PassExecutorBody<LensFlarePassExecutor>::executeLensFlarePass };
    } // namespace
} // namespace sw
