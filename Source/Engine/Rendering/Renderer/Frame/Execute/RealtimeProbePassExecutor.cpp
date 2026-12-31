/**
 * @file RealtimeProbePassExecutor.cpp
 * @brief 실시간 프로브의 프레임 패스 실행 원형입니다 — 점유 복셀 칠하기(`SceneVoxelize`)와 프로브 갱신(`ProbeUpdate`), 하늘 · 실시간 반사 프로브의 거칠기 거르기(`ReflectionFilter`). 기록은 `RealtimeProbeUpdater` · `GPULightBuffer` 가 한다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        struct RealtimeProbePassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 실시간 프로브 원형들의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<RealtimeProbePassExecutor>
    {
        /** @brief 장면 복셀 칠하기를 기록합니다. 칠하는 프레임에만 버퍼를 등록했다(`beginFrame`). */
        static void dispatchSceneVoxelize( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 칠하는 프레임에만 등록했다(`beginFrame` — 등록 조건이 곧 실행 조건).
            if ( graphContext.isRegistered( RenderGraphBufferUAV{ FrameGraphResource::sceneVoxelBuffer() } ) == false )
                return;
            SW_PROFILE_SCOPE( "RT.Probe.Voxelize" );
            const ComputePipeline voxelizePipeline = executor._psoManager.getComputePSO( "SceneVoxelize" );
            for ( uint32 dispatchIndex = 0; dispatchIndex < RealtimeProbeUpdater::kVoxelDispatchCount; ++dispatchIndex )
            {
                if ( executor._state._probeUpdater.hasVoxelDispatch( dispatchIndex ) == false )
                    continue;
                if ( dispatchIndex > 0 )
                    graphContext.uavBarrier( RenderGraphBufferUAV{ FrameGraphResource::sceneVoxelBuffer() } ); // 앞 디스패치가 쓴 칸 위에 칠한다
                executor._state._probeUpdater.dispatchVoxelPass( cmd, voxelizePipeline, dispatchIndex );
            }
            executor._state._probeUpdater.finishVoxelize();
        }

        /** @brief 실시간 프로브 갱신 컴퓨트를 기록합니다. `prepareRealtimeProbes` 가 켠 프레임에만 돕니다. */
        static void dispatchRealtimeProbes( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 두 쓰기 버퍼는 도는 프레임에만 등록했다(`beginFrame` 의 `shouldUpdateRealtimeProbes` — 등록 조건이 곧 실행 조건). 등록이 없으면(2D 씬 · 프로브 없는 씬) 기록하지 않는다.
            const bool bRegistered = graphContext.isRegistered( RenderGraphBufferUAV{ FrameGraphResource::probeIrradiance() } ) &&
                                     graphContext.isRegistered( RenderGraphBufferUAV{ FrameGraphResource::probeHistory() } );
            if ( bRegistered == false )
                return;
            SW_PROFILE_SCOPE( "RT.Probe.Update" );
            executor._state._probeUpdater.dispatch( cmd, executor._psoManager.getComputePSO( "ProbeUpdate" ), executor._state._lightBuffer, executor._instancePlaceholder._srv );
        }

        /** @brief 거칠기 거르기 컴퓨트를 기록합니다. 하늘이나 실시간 반사 프로브가 바뀐 프레임에만 돈다(`GPULightBuffer::hasPendingReflectionFilter`). */
        static void dispatchReflectionFilter( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            if ( graphContext.isRegistered( RenderGraphBufferUAV{ FrameGraphResource::probeIrradiance() } ) == false )
                return;
            SW_PROFILE_SCOPE( "RT.Probe.ReflectionFilter" );
            executor._state._lightBuffer.dispatchReflectionFilter( *graphContext.getCommandList(), executor._psoManager.getComputePSO( "ReflectionFilter" ) );
        }

        static inline const FramePassExecutorRegistration s_sceneVoxelizeExecutor{ "SceneVoxelize", &PassExecutorBody<RealtimeProbePassExecutor>::dispatchSceneVoxelize };
        static inline const FramePassExecutorRegistration s_probeUpdateExecutor{ "ProbeUpdate", &PassExecutorBody<RealtimeProbePassExecutor>::dispatchRealtimeProbes };
        static inline const FramePassExecutorRegistration s_reflectionFilterExecutor{ "ReflectionFilter", &PassExecutorBody<RealtimeProbePassExecutor>::dispatchReflectionFilter };
    };
} // namespace sw
