/**
 * @file MeshDeformPassExecutor.cpp
 * @brief 인스턴스 · 정점 변형의 프레임 패스 실행 원형입니다 — 인스턴스 애니메이션, 메시 모프, 스킨 팔레트, 메시 스킨. 모두 컬링 앞이다(XML 의 `InstanceBuffer` · `DeformVertices` 쓰기 · 읽기).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

namespace sw
{
    namespace
    {
        /**
         * @brief GPU 인스턴스 회전의 기준 각속도와 편차 폭(라디안/초)입니다.
         * @details 편차가 기준보다 커야 인스턴스마다 속도가 확연히 갈린다. 폭이 기준보다 작으면 "다 같은 속도" 로 보인다.
         *          instance_animation.hlsl 이 시드 해시로 [기준, 기준+폭) 에서 속도를 고르고 방향도 정한다.
         */
        constexpr float32 kGPUSpinBaseSpeed  = 0.35f;
        constexpr float32 kGPUSpinSpeedRange = 1.75f;

        /**
         * @brief GPU 메시 모프의 변형 크기(로컬 단위)와 공간 주파수입니다.
         * @details 도형이 모두 단위 크기(반지름 0.5)라 진폭이 0.5 에 가까우면 원점을 지나 뒤집힌다. 주파수는 정점마다 위상을 어긋나게 한다 —
         *          0 이면 도형이 통째로 커졌다 작아질 뿐이라 모프가 적용됐는지 이미지로 가를 수 없다.
         */
        constexpr float32 kMeshMorphAmplitude = 0.12f;
        constexpr float32 kMeshMorphFrequency = 6.0f;

        struct MeshDeformPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 변형 원형들의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<MeshDeformPassExecutor>
    {
        /**
         * @brief 인스턴스 애니메이션 컴퓨트를 기록합니다(instance_animation.hlsl).
         * @details 컬링보다 먼저여야 한다 — XML 에서 둘 다 `InstanceBuffer` 를 쓰고(애니메이션) 읽어(컬링) 그래프가 순서를 정한다. 회전을 요청한 인스턴스가 없으면 통째로 건너뛴다.
         */
        static void dispatchInstanceAnimation( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 인스턴스 애니메이션이 컬링보다 먼저다(XML 의 `InstanceBuffer` 쓰기 · 읽기). 순서가 뒤집히면 컬링이
            // 이번 프레임에 회전하기 전의 바운드로 판정한다. 애니메이션이 회전만 바꾸므로 지금 씬에서는
            // 결과가 같지만, 이동을 넣는 순간 한 프레임 늦은 컬링이 된다.
            // 쓰기 앞 UAV · 읽는 쪽(컬링 · 정점 셰이더) 앞 셰이더 읽기는 그래프가 낸다(`beginFrame` 이 같은 판정 `shouldAnimateInstances` 로 등록했다).
            // 등록은 인스턴스 칸을 쓰는 패스(애니메이션 · 메시 입자) 어느 하나가 도는 프레임이다 — 이 패스의 판정은 그중 애니메이션 몫이다.
            if ( executor.shouldAnimateInstances() == false || graphContext.isRegistered( VFXGPUSimulation::getInstanceBufferUAV() ) == false )
                return;
            const uint32                   instanceCount = executor._state._gpuScene.getInstanceSlotCount();
            shadermath::GPUAnimationParams animationParams{};
            animationParams._time = executor._state.getAnimationTime();
            // 기준 각속도와 편차 폭(라디안/초). 편차가 기준보다 커야 "다 같은 속도" 로 보이지 않는다.
            animationParams._baseSpeed     = kGPUSpinBaseSpeed;
            animationParams._speedRange    = kGPUSpinSpeedRange;
            animationParams._instanceCount = instanceCount;
            executor._state._deform._instanceAnimationCb.update( cmd, &animationParams, sizeof( animationParams ) );
            ComputeShaderParameters<InstanceAnimationShader> parameters;
            parameters._animationParams = executor._state._deform._instanceAnimationCb._index;
            parameters._instances       = executor._state._gpuScene.getInstanceBuffer()._uav;
            if ( parameters.apply( cmd, executor._psoManager.getComputePSO( "InstanceAnimation" ) ) )
                cmd.dispatchThreads( instanceCount, 1, 1 );
        }

        /** @brief 모프를 요청한 메시들의 정점을 GPU 가 변형합니다(레스트에서 결과로). 컬링 앞이다(XML: `DeformVertices` 를 쓰고 컬링이 읽는다). 전이는 그래프가 낸다. */
        static void dispatchMeshMorph( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            const MeshMorphDiagMode       morphDiag    = executor._state._settings._meshMorphDebugMode;
            if ( executor._pDevice == nullptr || FrameMeshDeformState::canRunGPUDeform( *executor._pDevice, morphDiag ) == false )
                return;
            FrameMeshDeformState& deform = executor._state._deform;
            GPUDeformPool&        pool   = deform._meshMorphPool;
            if ( pool.isDispatchable() == false )
                return;

            // 진단 SkipDispatch: 컴퓨트를 돌리지 않는다 — 결과 버퍼는 준비 단계가 레스트로 채웠다(`uploadRestAsMorphResult`).
            if ( morphDiag == MeshMorphDiagMode::SkipDispatch )
                return;

            const ComputePipeline   morphPipeline = executor._psoManager.getComputePSO( "MeshMorph" );
            const RHIBufferSRVIndex programSRV    = pool.getDeformProgramBuffer()._srv;
            const RHIBufferSRVIndex positionSRV   = pool.getDynamicPositionBuffer()._srv;
            const bool              bNoPipeline   = morphPipeline.isValid() == false || deform._meshMorphCb.isValid() == false;
            const bool              bNoBuffer     = programSRV == kInvalidDescriptorIndex || positionSRV == kInvalidDescriptorIndex;
            if ( bNoPipeline || bNoBuffer )
                return;

            shadermath::GPUMorphParams morphParams{};
            morphParams._time        = executor._state.getAnimationTime();
            morphParams._amplitude   = kMeshMorphAmplitude;
            morphParams._frequency   = kMeshMorphFrequency;
            morphParams._vertexCount = pool.getMorphVertexCount();
            // 쓰기 앞 UAV · 드로우 앞 셰이더 읽기는 그래프가 낸다(`DeformVertices` — `beginFrame` 이 등록했다). 정점 셰이더가 이 버퍼를 읽으므로 전이가 빠지면
            // DX12 와 Vulkan 에서 조용히 예전 값이 나온다 — 선언 · 등록이 없으면 디스패치하지 않는다(오류는 문맥이 남겼다).
            if ( morphParams._vertexCount == 0 || graphContext.getBuffer( RenderGraphBufferUAV{ FrameGraphResource::deformVertices() } ) == nullptr )
                return;
            deform._meshMorphCb.update( cmd, &morphParams, sizeof( morphParams ) );
            ComputeShaderParameters<MeshMorphShader> parameters;
            parameters._morphParams      = deform._meshMorphCb._index;
            parameters._restVertices     = pool.getRestBuffer()._srv;
            parameters._deformPrograms   = programSRV; // 칸 표 + 변형 프로그램
            parameters._dynamicPositions = positionSRV;
            parameters._morphVertices    = pool.getMorphBuffer()._uav;
            if ( parameters.apply( cmd, morphPipeline ) )
                cmd.dispatchThreads( morphParams._vertexCount, 1, 1 );
        }

        /** @brief 이번 프레임에 스키닝할 수 있는지입니다. 팔레트 · 스키닝 두 패스가 같은 판정을 써 한쪽만 도는 프레임이 없다(지난 팔레트로 스키닝하지 않는다). */
        static bool canSkin( const FramePassExecutor& executor )
        {
            if ( executor._pDevice == nullptr )
                return false;
            const MeshMorphDiagMode morphDiag = executor._state._settings._meshMorphDebugMode;
            // 진단 SkipDispatch 는 "컴퓨트 없이" 를 본다. 스키닝도 돌리지 않는다(칸 표를 걸지 않아 스킨 메시는 그리지 않는다).
            const bool bSkipMorphSkinning = FrameMeshDeformState::canRunGPUDeform( *executor._pDevice, morphDiag ) == false || morphDiag == MeshMorphDiagMode::SkipDispatch;
            if ( bSkipMorphSkinning || executor._state._deform._meshMorphPool.isSkinDispatchable() == false )
                return false;
            const bool bHasPipelines = executor._psoManager.getComputePSO( "SkinPalette" ).isValid() && executor._psoManager.getComputePSO( "MeshSkin" ).isValid();
            return bHasPipelines && executor._state._deform._skinPaletteCb.isValid() && executor._state._deform._meshSkinCb.isValid();
        }

        /** @brief 두 스킨 디스패치의 상수입니다. 값은 같아도 올리는 버퍼는 패스마다 따로다 — 상수 버퍼는 한 프레임에 한 번만 쓰고, 쓴 값은 그 명령 목록에서만 보인다(`IRHICommandList::updateConstantBuffer`). */
        static shadermath::GPUSkinParams makeSkinParams( const GPUDeformPool& pool )
        {
            shadermath::GPUSkinParams skinParams{};
            skinParams._skinVertexBase           = pool.getSkinVertexBase() + pool.getSkinCurrentShift(); // 이번 벌
            skinParams._skinVertexCount          = pool.getSkinVertexCount();
            skinParams._skinBoneCount            = pool.getSkinBoneCount();
            skinParams._skinInstanceCount        = pool.getSkinInstanceCount();
            skinParams._skinFrameElementCount[0] = pool.getSkinFrameElementCount();
            return skinParams;
        }

        /** @brief 포즈의 모델 공간 행렬에 역 바인드를 곱해 스킨 팔레트를 짓습니다(skin_palette.hlsl). 디스패치 하나가 모든 인스턴스의 본을 처리한다. */
        static void dispatchSkinPalette( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&   executor = pass._executor;
            IRHIPassCommandList& cmd      = *pass._graph.getCommandList();
            if ( canSkin( executor ) == false || pass._graph.getBuffer( RenderGraphBufferUAV{ FrameGraphResource::skinPalette() } ) == nullptr )
                return;
            FrameMeshDeformState&           deform     = executor._state._deform;
            const GPUDeformPool&            pool       = deform._meshMorphPool;
            const shadermath::GPUSkinParams skinParams = makeSkinParams( pool );
            deform._skinPaletteCb.update( cmd, &skinParams, sizeof( skinParams ) );
            ComputeShaderParameters<SkinPaletteShader> parameters;
            parameters._skinParams    = deform._skinPaletteCb._index;
            parameters._skinPose      = pool.getSkinPoseBuffer()._srv;
            parameters._skinInstances = pool.getSkinInstanceBuffer()._srv;
            parameters._restVertices  = pool.getSkinRestBuffer()._srv; // 원본마다의 역 바인드
            parameters._skinPalette   = pool.getSkinPaletteBuffer()._uav;
            if ( parameters.apply( cmd, executor._psoManager.getComputePSO( "SkinPalette" ) ) )
                cmd.dispatchThreads( skinParams._skinBoneCount + skinParams._skinFrameElementCount[0], 1, 1 );
        }

        /** @brief 스킨드 메시들의 정점을 GPU 가 본 팔레트로 블렌딩합니다(바인드 포즈에서 모프 풀의 스킨 구간으로). 디스패치 하나가 모든 스킨드 메시를 처리한다. */
        static void dispatchMeshSkin( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            // 모프와 같은 결과 버퍼의 뒤 구간에 쓴다 — 전이와 모프 뒤 UAV 배리어(같은 이름의 UAV 연속)는 그래프가 낸다.
            if ( canSkin( executor ) == false || graphContext.getBuffer( RenderGraphBufferUAV{ FrameGraphResource::deformVertices() } ) == nullptr )
                return;
            FrameMeshDeformState&           deform     = executor._state._deform;
            GPUDeformPool&                  pool       = deform._meshMorphPool;
            const shadermath::GPUSkinParams skinParams = makeSkinParams( pool );
            deform._meshSkinCb.update( cmd, &skinParams, sizeof( skinParams ) );

            ComputeShaderParameters<MeshSkinShader> parameters;
            parameters._skinParams    = deform._meshSkinCb._index;
            parameters._restVertices  = pool.getSkinRestBuffer()._srv; // 원본 레스트
            parameters._skinWeights   = pool.getSkinWeightBuffer()._srv;
            parameters._skinPalette   = pool.getSkinPaletteBuffer()._srv;
            parameters._skinInstances = pool.getSkinInstanceBuffer()._srv;
            parameters._morphVertices = pool.getMorphBuffer()._uav;
            if ( parameters.apply( cmd, executor._psoManager.getComputePSO( "MeshSkin" ) ) == false )
                return;
            cmd.dispatchThreads( skinParams._skinVertexCount, 1, 1 );
            pool.markSkinDispatched();
        }

        static inline const FramePassExecutorRegistration s_instanceAnimationExecutor{ "InstanceAnimation", &PassExecutorBody<MeshDeformPassExecutor>::dispatchInstanceAnimation };
        static inline const FramePassExecutorRegistration s_meshMorphExecutor{ "MeshMorph", &PassExecutorBody<MeshDeformPassExecutor>::dispatchMeshMorph };
        static inline const FramePassExecutorRegistration s_skinPaletteExecutor{ "SkinPalette", &PassExecutorBody<MeshDeformPassExecutor>::dispatchSkinPalette };
        static inline const FramePassExecutorRegistration s_meshSkinExecutor{ "MeshSkin", &PassExecutorBody<MeshDeformPassExecutor>::dispatchMeshSkin };
    };
} // namespace sw
