/**
 * @file LightGridPassExecutor.cpp
 * @brief 라이트 그리드의 프레임 패스 실행 원형입니다 — GPU 생산자로 뷰마다의 그리드를 채운다(light_grid.hlsl, 그룹 하나 = 뷰 하나).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    namespace
    {
        struct LightGridPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 라이트 그리드 원형의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<LightGridPassExecutor>
    {
        /** @brief GPU 생산자로 뷰마다의 라이트 그리드를 채웁니다(light_grid.hlsl, 그룹 하나 = 뷰 하나). 생산자가 GPU 가 아니면 아무것도 하지 않습니다. */
        static void dispatchLightGrid( const FramePassExecuteContext& pass )
        {
            FramePassRecorder&            recorder     = pass._recorder;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 생산자가 GPU 인 프레임에만 뷰 수가 0 보다 크다(GPULightBuffer::updateGPUGrid). 그때 PSO 와 버퍼는 이미 확인됐다(selectLightGridProducer, updateGPUGrid) —
            // 여기서 건너뛰면 채우지 않은 그리드를 셰이더가 읽으므로 더 거르지 않는다.
            // 쓰기 앞 UAV · 읽는 쪽(조명 패스 t12 · 볼륨 안개 · 프로브) 앞 셰이더 읽기는 그래프가 낸다(`LightGrid` — `beginFrame` 이 같은 판정으로 등록했다).
            const uint32 viewCount        = recorder._state._lightBuffer.getGPUGridViewCount();
            const bool   bNothingToRecord = viewCount == 0;
            if ( bNothingToRecord || graphContext.getBuffer( RenderGraphBufferUAV{ FrameGraphResource::lightGrid() } ) == nullptr )
                return;
            const RHIStructuredBuffer& gridBuffer = recorder._state._lightBuffer.getGPUGridBuffer();
            // 상수 버퍼는 없다(뷰마다의 값은 뷰 버퍼).
            ComputeShaderParameters<LightGridShader> parameters;
            parameters.set( LightGridShader::Lights, recorder._state._lightBuffer.getBuffer()._srv );
            parameters.set( LightGridShader::Views, recorder._state._lightBuffer.getGPUGridViewBuffer()._srv );
            parameters.set( LightGridShader::Grid, gridBuffer._uav );
            // 그룹 하나 = 뷰 하나. 그룹 안에서 세기 · 접두사 합 · 채우기를 그룹 동기화로 잇는다.
            if ( parameters.apply( cmd, recorder._psoManager.getComputePSO( "LightGrid" ) ) )
                cmd.dispatchCompute( viewCount, 1, 1 );
        }
    };

    namespace
    {
        const FramePassExecutorRegistration s_lightGridExecutor{ "LightGrid", &PassExecutorBody<LightGridPassExecutor>::dispatchLightGrid };
    } // namespace
} // namespace sw
