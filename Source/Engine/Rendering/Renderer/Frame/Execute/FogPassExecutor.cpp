/**
 * @file FogPassExecutor.cpp
 * @brief 안개의 실행 원형입니다 — 안개(출력 위 블렌드)와 볼륨 안개의 froxel 주입. 안개 상수는 `FrameFog` 가 준다.
 * @details froxel 누적 단계는 일반 풀스크린 원형으로 돈다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        struct FogPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 안개 원형들의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<FogPassExecutor>
    {
        /** @brief 안개 패스(`Fog`)를 실행합니다. 안개도 공중 원근 LUT 도 없으면 그리지 않습니다. 안개 상수는 `FrameFog` 가, 볼륨은 선언한 FogVolume 입력이 준다. */
        static void executeFogPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // 안개다. 장면 깊이로 광학 두께를 구해 선언한 컬러 출력(앞 패스가 칠한 색) 위에 프리멀티플라이 블렌드한다(fog.hlsl).
            // 씬에 안개도 대기 모드도 없거나 장면 효과를 빼는 보기 모드인 뷰는 뷰 패스 고르기가 뺐다(`RenderPassViewCondition::Fog`). 후처리를 끈 뷰(CCTV)도 안개는 그린다(장면의 일이다).
            // 출력이 곧 입력의 위(블렌드)라 출력 위 그리기 길(`executeFullscreenOverOutput`)을 탄다.
            // 공중 원근(대기 LUT)만 있는 뷰도 그린다 — 안개 상수가 0 이면 안개 몫은 0 이고 공중 원근만 덮는다(fog.hlsl). 그 LUT 를 만들지 못한 뷰는 덮을 것이 없다.
            FramePassContext&                              context      = input._context;
            const TransientAttachmentPool&                 pool         = context._pView->_transientPool;
            const RHIPipelineStateHandle                   pso          = executor._psoManager.getPassPSO( input._passDesc );
            const RenderGraphPassDesc::ResolvedAttachment* pAerialInput = input._passDesc.findInputByRole( EngineTextureRole::SkyAerialPerspective );
            const bool                                     bAerial      = pAerialInput != nullptr && pool.findTexture( pAerialInput->_attachment ) != nullptr;
            const bool                                     bDraws       = ( executor._fog.hasFrameFog() || bAerial ) && pso != nullptr;
            if ( bDraws == false )
                return;

            // 볼륨은 이 뷰에서 froxel 패스가 돈 프레임에만 읽는다 — 선언한 FogVolume 입력이 걸렸는지가 그 판정이다(빠진 패스의 출력은 걸리지 않는다, `registerPassTexture`).
            // 추가 뷰는 볼륨을 계산하지 않는다(`prepareExtraView`). 상수는 이 패스의 복사본에만 쓴다.
            const RenderGraphPassDesc::ResolvedAttachment* pVolumeInput = input._passDesc.findInputByRole( EngineTextureRole::FogVolume );
            const bool                                     bVolume      = pVolumeInput != nullptr && executor.isPassEnabledInView( *context._pView, executor._pipelineResource.findUniquePass( "VolumetricFogIntegrate" ) ) && pool.findTexture( pVolumeInput->_attachment ) != nullptr;
            float4                                         volumeParams = executor._fog.getFrameFog()._volumeParams;
            volumeParams._x                                             = bVolume ? 1.0f : 0.0f;
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogVolumeParams ), volumeParams );
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogDebugParams ), FrameFog::makeDebugParams( bVolume, executor._state._settings._diagnostics ) );
            executor.executeFullscreenOverOutput( input, pso );
        }

        /** @brief 볼륨 안개의 froxel 주입입니다 — 기록 비율 · 그림자 표본 수를 상수로 걸고 지역 안개 볼륨 버퍼를 건다. 누적 단계는 일반 풀스크린 원형으로 돈다. */
        static void executeVolumetricFogPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // froxel 주입이다(누적은 일반 풀스크린 원형으로 돈다). 첨부가 격자 크기인지는 파이프라인 로드가 거절했다(`RenderPipelineAsset` validateFogVolumeExtents).
            FramePassContext&    context = input._context;
            const hashed_string& target  = input._listDeclaredColor[0]._attachment;
            executor.registerDeclaredInputs( context, input._passDesc );
            // 기록 칸 · 표본(지터)은 공통 단계가 걸었다(`bindOutputHistory`). 버리는 프레임(처음 · 컷 · 쉬던 패스)은 기록 비율 0 으로 이번 표본만 남긴다 — 볼륨 구름과 같은 규칙이다.
            const bool bReadable = executor.declarePassHistoryWeight( context, input._passDesc, executor._fog.getHistoryWeight() );
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogVolumeTemporal ), executor._fog.makeTemporalParams( bReadable ) );
            // 지역 안개 볼륨 — 셋업이 볼륨이 없는 프레임에도 원소 하나짜리를 두었다(수 0 이면 셰이더가 읽지 않는다). 버퍼를 못 만든 프레임은 수도 0 이다.
            const RHIStructuredBuffer& volumeBuffer = executor._fog.getLocalVolumeBuffer();
            if ( volumeBuffer._srv != kInvalidDescriptorIndex )
                context._resourceRegistry.registerBuffer( EngineStructuredBuffer::LocalFogVolumes, volumeBuffer );
            executor.executeFullscreenInto( context, executor._psoManager.getPassPSO( input._passDesc ), target );
        }

        static inline const ViewPassExecutorRegistration s_fogExecutor{ "Fog", &PassExecutorBody<FogPassExecutor>::executeFogPass };
        static inline const ViewPassExecutorRegistration s_volumetricFogExecutor{ "VolumetricFog", &PassExecutorBody<FogPassExecutor>::executeVolumetricFogPass };
    };
} // namespace sw
