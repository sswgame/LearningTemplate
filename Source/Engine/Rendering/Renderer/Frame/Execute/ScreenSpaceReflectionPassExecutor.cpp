/**
 * @file ScreenSpaceReflectionPassExecutor.cpp
 * @brief 화면 공간 반사의 실행 원형입니다 — 이번 장면 깊이로 HZB 를 짓고(`FramePassExecutor::recordSceneDepthHZB`) 장면 색 위에 반사를 블렌드한다.
 */
#include "pch.h"

#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct ScreenSpaceReflectionPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 화면 공간 반사 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<ScreenSpaceReflectionPassExecutor>
    {
        /** @brief 화면 공간 반사 패스입니다 — 세기가 있는 후처리 뷰에서만 장면 색 위에 반사를 블렌드합니다. */
        static void executeScreenSpaceReflectionPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // 화면 공간 반사다. 맞은 자리의 장면 색 사본을 선언한 컬러 출력(장면 색) 위에 프리멀티플라이 블렌드한다(screen_space_reflection.hlsl).
            // 세기 0 · 후처리를 끈 뷰(CCTV) · 표면 값 보기(usesPostProcess 가 거른다)에서는 그리지 않는다. 출력이 입력의 위(블렌드)라 안개와 같은 출력 위 그리기 길이다.
            const RHIPipelineStateHandle pso = executor._psoManager.getPassPSO( input._passDesc );
            if ( pso == nullptr )
                return;

            FramePassContext& context = input._context;
            // hi-z trace 가 읽는 HZB 를 이번 장면 깊이(불투명을 다 그린 것)로 짓는다 — 렌더 패스를 열기 전이다. 못 지으면 그리지 않는다(선형 탐색으로 대신하지 않는다).
            FrameViewTarget& view = *executor._pActiveView;
            if ( executor._framePassExecutor.recordSceneDepthHZB( *context._pGraphPass, view ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.SSRWithoutHZB", "Screen space reflection is on but this view has no HZB (depth history, HZBBuild PSO or buffer missing) - reflections are not drawn" );
                return;
            }
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ReflectionHZBParams ), float4{ static_cast<float32>( view._depthHistory._hzbLayout._depthWidth ), static_cast<float32>( view._depthHistory._hzbLayout._depthHeight ),
                                                                                                                                 static_cast<float32>( view._depthHistory._hzbLayout._mipCount ), 0.0f } );
            executor.executeFullscreenOverOutput( input, pso, view._depthHistory._hzb._srv );
        }

        static inline const ViewPassExecutorRegistration s_screenSpaceReflectionExecutor{ "ScreenSpaceReflection", &PassExecutorBody<ScreenSpaceReflectionPassExecutor>::executeScreenSpaceReflectionPass };
    };
} // namespace sw
