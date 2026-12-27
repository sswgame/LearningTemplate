/**
 * @file SkyPassExecutor.cpp
 * @brief 하늘 · 구름의 실행 원형입니다 — 하늘(깊이 1 의 풀스크린), 볼륨 구름(고정 기록 비율), 먼 구름 맵 굽기(열 묶음 가위).
 * @details 셋 다 CPU 의 하늘 상태(`FrameRenderState::_frameSky` · HDRI · 열 묶음 번호)를 읽어 일반 풀스크린 원형으로 돌 수 없다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct SkyPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 하늘 · 구름 원형들의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<SkyPassExecutor>
    {
        /** @brief 하늘입니다. 씬에 하늘이 없거나 뎁스 · 컬러 출력이 없으면 그리지 않습니다. */
        static void executeSkyPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 하늘이다. 깊이 1 의 풀스크린 삼각형을 깊이 테스트(LessEqual, 쓰기 없음)로 그려 아무것도 그리지 않은 곳만 칠한다(sky.hlsl).
            // 씬에 하늘이 없거나 장면 효과를 빼는 보기 모드면 그리지 않는다. 배경은 컬러 첨부의 클리어 색이다.
            // 뎁스나 선언한 컬러 출력이 없으면 그리지 않는다(장면을 통째로 덮거나 백버퍼에 그린다 — 그런 파이프라인은 검증이 거부한다).
            // 앞의 불투명 패스가 색과 깊이를 이미 썼으므로 둘 다 불러온다(지우지 않는다).
            const RHIPipelineStateHandle skyPSO      = recorder._psoManager.getPassPSO( input._passDesc );
            const bool                   bShowsSky   = recorder.usesSceneEffects();
            const bool                   bHasTargets = input._passDepth.empty() == false;
            const bool                   bDrawsSky   = recorder._state._bHasFrameSky == SW_TRUE && bHasTargets && skyPSO != nullptr && bShowsSky;
            if ( bDrawsSky == false )
                return;
            FramePassContext&    context     = input._context;
            const hashed_string& colorTarget = input._listDeclaredColor[0]._attachment;
            // 볼륨 구름은 그 패스가 이 뷰에서 돌았을 때만 걸린다(없으면 셰이더는 구름을 얹지 않는다).
            // 대기 LUT(하늘 보기 · 전달률)도 그 패스가 돈 뷰에서만 걸린다 — 대기 모드인데 LUT 가 없으면 셰이더는 하늘을 검게 칠한다(폴백 식이 없다).
            recorder.registerDeclaredInputs( context, input._passDesc );
            // HDRI 하늘은 텍스처를 원본(SourceColor) 역할로 건다 — 쿠키 블릿과 같은 길이라 네 백엔드에 칸을 더하지 않는다. 다 읽기 전이면 걸지 않고 셰이더가 검게 칠한다.
            const Texture2D* pHdri = recorder._state._skyHdriLoad.isReady() ? recorder._state._skyHdriLoad.getOperation()->getTexture() : nullptr;
            if ( pHdri != nullptr && pHdri->isRHIValid() )
                context._resourceRegistry.registerTexture( EngineTextureRole::SourceColor, pHdri->getHandle(), pHdri->getSRV() );
            if ( recorder.beginColorPass( context, colorTarget, input._passDepth, RHIRenderPassLoadOp::Load, RHIRenderPassLoadOp::Load ) == false )
                return;
            recorder.drawFullscreen( context, skyPSO );
            context.endRenderPass();
        }

        /** @brief 볼륨 구름입니다 — 뷰의 기록을 걸고 저해상도 출력에 걸은 뒤 출력을 기록에 복사합니다. 종류의 줄이 이 원형을 고른다(`executor( "VolumetricClouds" )`). */
        static void executeVolumetricCloudsPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder&       recorder = input._recorder;
            FramePassContext&    context  = input._context;
            const hashed_string& target   = input._listDeclaredColor[0]._attachment;
            recorder.registerDeclaredInputs( context, input._passDesc );
            // 기록 칸 · 표본은 공통 단계가 걸었다(`bindOutputHistory`). 버리는 프레임(처음 · 컷 · 지난 프레임에 구름이 없음)은 기록 비율을 0 으로 둬 새로 채우기만 한다.
            float4     volume    = recorder._state._frameSky._cloudVolume;
            const bool bReadable = recorder.declarePassHistoryWeight( context, input._passDesc, volume._z );
            volume._z            = bReadable ? volume._z : 0.0f;
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudVolume ), volume );
            recorder.executeFullscreenInto( context, recorder._psoManager.getPassPSO( input._passDesc ), target );
            // 기록 복사는 패스 끝의 공통 단계다(`copyOutputHistories`).
        }

        /** @brief 먼 구름 맵 굽기입니다. 일반 풀스크린과 같고, 맵이 이미 있는 프레임은 이번 열 묶음만 가위로 칠합니다(`executeFullscreenColumnSlice`). */
        static void executeCloudFarBakePass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            if ( recorder.prepareGenericFullscreenPass( input ) == false )
                return;
            const hashed_string&         target = input._listDeclaredColor[0]._attachment;
            const RHIPipelineStateHandle pso    = recorder._psoManager.getPassPSO( input._passDesc );
            // 먼 구름 맵은 이번 프레임의 열 묶음만 가위로 칠한다(첨부가 Load 라 나머지 열은 남는다). 통째로 굽는 프레임은 아래 길이다.
            if ( recorder._pActiveView->_cloudFarDrawSlice < CloudFarInputs::kColumnSliceCount )
            {
                executeFullscreenColumnSlice( recorder, input._context, pso, target, recorder._pActiveView->_cloudFarDrawSlice, CloudFarInputs::kColumnSliceCount );
                return;
            }
            recorder.executeFullscreenInto( input._context, pso, target );
        }

        /** @brief @p targetName 의 열 묶음 @p slice(폭을 @p sliceCount 로 나눈 것) 하나에만 풀스크린 삼각형을 그립니다. 첨부는 Load 라 나머지 열은 남습니다. */
        static void executeFullscreenColumnSlice( FrameRecorder& recorder, FramePassContext& context, RHIPipelineStateHandle pso, const hashed_string& targetName, uint32 slice, uint32 sliceCount )
        {
            const TransientAttachmentPool::Attachment& target     = recorder.findTransientAttachment( targetName );
            const uint32                               sliceWidth = ( target._width + sliceCount - 1 ) / sliceCount;
            const uint32                               height     = target._height;
            if ( recorder.beginColorPass( context, targetName, hashed_string{}, recorder.getColorLoadFor( targetName ), RHIRenderPassLoadOp::Load ) == false )
                return;
            context._pCmd->setScissorRect( RHIScissorRect{ slice * sliceWidth, 0, sliceWidth, height } );
            recorder.drawFullscreen( context, pso, 0 );
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_skyExecutor{ "Sky", &PassExecutorBody<SkyPassExecutor>::executeSkyPass };
        const ViewPassExecutorRegistration s_volumetricCloudsExecutor{ "VolumetricClouds", &PassExecutorBody<SkyPassExecutor>::executeVolumetricCloudsPass };
        const ViewPassExecutorRegistration s_cloudFarBakeExecutor{ "CloudFarBake", &PassExecutorBody<SkyPassExecutor>::executeCloudFarBakePass };
    } // namespace
} // namespace sw
