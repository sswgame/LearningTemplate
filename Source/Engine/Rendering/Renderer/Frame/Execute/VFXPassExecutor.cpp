/**
 * @file VFXPassExecutor.cpp
 * @brief GPU 입자의 프레임 패스 실행 원형 셋입니다(시뮬레이션 · 정렬 · 메시 인스턴스 쓰기). 기록은 `VFXGPUSimulation` 이 하고 여기는 종류의 PSO 를 골라 넘긴다.
 * @details 실행기(`FramePassExecutor`)의 멤버를 쓰지 않는다 — 프레임 데이터와 PSO 만으로 기록한다. 순서는 프레임 그래프가 자원의 읽기 · 쓰기 선언으로 정한다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

namespace sw
{
    namespace
    {
        struct VFXPassExecutorInternal
        {
            static void recordSimulation( const FramePassExecuteContext& pass )
            {
                // 빌보드 · 띠는 투명 패스가 렌더 입력과 간접 인자를 읽는다(그 상태는 그래프 끝에 그래프가 되돌린다 — `RenderGraph::importResources`).
                pass._state._particleRenderer.getGPUSimulation().recordSimulation( pass._graph, pass._psoManager.getComputePSO( "VFXSimulation" ) );
            }

            static void recordParticleSort( const FramePassExecuteContext& pass )
            {
                pass._state._particleRenderer.getGPUSimulation().recordSort( pass._graph, pass._psoManager.getComputePSO( "VFXParticleSort" ) );
            }

            static void recordMeshInstances( const FramePassExecuteContext& pass )
            {
                // 메시 입자가 인스턴스 칸에 행렬 · 바운드를 쓴다 — 인스턴스 애니메이션 · 컬링 앞(XML 의 `InstanceBuffer` 쓰기 순서).
                pass._state._particleRenderer.getGPUSimulation().recordMeshInstances( pass._graph, pass._psoManager.getComputePSO( "VFXMeshInstance" ) );
            }
        };

        const FramePassExecutorRegistration s_vfxSimulationExecutor{ "VFXSimulation", &VFXPassExecutorInternal::recordSimulation };
        const FramePassExecutorRegistration s_vfxParticleSortExecutor{ "VFXParticleSort", &VFXPassExecutorInternal::recordParticleSort };
        const FramePassExecutorRegistration s_vfxMeshInstanceExecutor{ "VFXMeshInstance", &VFXPassExecutorInternal::recordMeshInstances };
    } // namespace
} // namespace sw
