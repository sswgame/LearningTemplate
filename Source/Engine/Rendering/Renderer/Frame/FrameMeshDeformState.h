/**
 * @file FrameMeshDeformState.h
 * @brief 프레임 데이터(`FrameRenderState::_deform`)가 값 멤버로 가지는 정점 변형 상태입니다. 인스턴스 애니메이션, 모프, 스킨, 정점 애니메이션(VAT) 컴퓨트가 함께 쓰는 상수 버퍼, 풀, 스크래치를 묶습니다(시간은 `FrameRenderState::_frameClock`).
 * @details 이번 프레임 배치 메시에 맞춰 풀을 준비하는 일(업로드 앞)까지 여기 있고, 디스패치 순서(컬링보다 앞)와 기록은 프레임 패스(MeshDeformPassExecutor.cpp)가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUVertexAnimationPool.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FramePSOManager;
    class GPUScene;
    class IRHIDevice;
    class Mesh;
    class RHIUploadPhase;

    /**
     * @enum MeshMorphDiagMode
     * @brief GPU 메시 모프 진단 모드입니다(`-gv_meshMorphDebugMode=SkipDispatch`). 백엔드 능력 표와 상관없이 모프 경로를 돌려 보는 스위치입니다.
     * @details 리플렉션 enum 이라 명령줄이 이름으로 고르고 숫자는 받지 않는다(`GlobalVariableInfo::setValueFromCommandLine`).
     */
    ENUM()
    enum class MeshMorphDiagMode : uint8
    {
        Normal,       ///< 평소대로 — `RHICapabilities::_bGPUMeshMorph` 를 따른다
        ForceOn,      ///< 능력 표를 무시하고 모프를 켠다
        SkipDispatch, ///< 켜되 컴퓨트 디스패치를 건너뛰고 레스트를 결과 배치로 묶어 올린다(정답은 레스트 포즈와 같은 이미지). 스킨 메시는 그리지 않는다
    };

    /** @brief 한 프레임의 정점 변형 컴퓨트가 쓰는 상태입니다. 렌더 스레드만 만집니다. */
    struct FrameMeshDeformState
    {
        RHIConstantBuffer _instanceAnimationCb{}; ///< 인스턴스 애니메이션(instance_animation.hlsl) 상수 버퍼다.
        RHIConstantBuffer _meshMorphCb{};         ///< 모프 디스패치 상수 버퍼다.
        RHIConstantBuffer _skinPaletteCb{};       ///< 스킨 팔레트 디스패치(skin_palette.hlsl) 상수 버퍼다.
        RHIConstantBuffer _meshSkinCb{};          ///< 스키닝 디스패치(mesh_skin.hlsl) 상수 버퍼다.
        /// @brief GPU 가 변형한 정점 풀입니다. RT 가 소유합니다(GPUDeformPool 참고).
        GPUDeformPool _meshMorphPool{};
        /// @brief 정점 애니메이션(VAT) 테이블 풀입니다. RT 가 소유합니다(GPUVertexAnimationPool 참고).
        GPUVertexAnimationPool _vertexAnimationPool{};
        /// @brief 진단(`-gv_meshMorphDebugMode=SkipDispatch`)이 결과 버퍼에 올리는 레스트 결과입니다. 스크래치이므로 프레임 밖에서는 의미가 없습니다.
        vector<GPUDeformResult> _listScratchRestResult{};
        /// @brief 이번 프레임 모프 대상 메시입니다. 프레임마다 할당하지 않으려고 보관합니다.
        vector<Mesh*> _listScratchMorphMesh{};
        /// @brief 이번 프레임 스킨 인스턴스(칸)의 메시와 칸입니다(같은 순서). 모프 풀의 스킨 구간 순서이며 프레임마다 재사용합니다.
        vector<Mesh*>                      _listScratchSkinMesh{};
        vector<AnimationSkinAllocationKey> _listScratchSkinSlot{};     ///< 칸마다 번호 + 세대(`GPUSkinPalette::_skinSlot`)
        vector<uint32>                     _listScratchSkinLOD{};      ///< 칸마다 변형할 단계(`GPUSkinPalette::_lodIndex`)
        vector<uint8>                      _listScratchSkinOptional{}; ///< 칸마다 결과가 없어도 되는지(`GPUSkinPalette::_bOptional`)
        /// @brief 이번 프레임 인스턴스가 그리는 스킨 칸 표시입니다(칸 번호가 자리). 그리지 않는 칸(숨은 유닛)은 스키닝하지 않는다.
        vector<uint8> _listScratchDrawnSkinSlot{};
        /// @brief 이번 프레임 VAT 메시 목록입니다. 프레임마다 재사용합니다.
        vector<Mesh*> _listScratchVertexAnimationMesh{};
        /// @brief 이번 프레임에 이미 분류한 메시입니다. 배치마다 세 목록을 선형 탐색하지 않으려고 둡니다. clear 는 버킷을 남기므로 프레임마다 할당하지 않습니다.
        unordered_set<const Mesh*> _uniqueScratchSeenMesh{};
        /// @brief 진단(`-gv_meshMorphDebugMode=SkipDispatch`)으로 변형 컴퓨트를 건너뛰었는지 여부입니다 — 스킨 결과가 없어 칸 표를 걸지 않는다.
        uint8 _bDeformDispatchSkipped{ SW_FALSE };

        /** @brief 세 디스패치 상수 버퍼를 만듭니다. 만들지 못한 버퍼는 `isValid()` 가 걸러 그 디스패치만 꺼지고(그리기는 산다), 꺼진 이유는 여기서 한 번 알린다. */
        void createConstantBuffers( IRHIDevice* pDevice );
        /** @brief 세 디스패치 상수 버퍼를 놓습니다. 디바이스가 없으면 핸들만 잊는다. */
        void releaseConstantBuffers( IRHIDevice* pDevice );
        /** @brief @p mode(`-gv_meshMorphDebugMode` 의 사본)가 모드 열거자인지 봅니다. 에디터 · 콘솔이 숫자로 넣은 범위 밖 값이면 오류를 남기고 false 입니다(`FrameRenderer::initialize` 가 멈춘다). */
        [[nodiscard]] static bool isMeshMorphDiagValid( MeshMorphDiagMode mode );
        /** @brief 메시 변형(모프 · 스킨) 컴퓨트를 쓸 수 있는지입니다 — 백엔드 능력이 있거나 진단 모드가 켜졌다. */
        [[nodiscard]] static bool canRunGPUDeform( const IRHIDevice& device, MeshMorphDiagMode morphDiag );
        /**
         * @brief 변형 풀을 이번 프레임의 배치 메시에 맞추고 배치에 풀 오프셋을 기록합니다. GPUScene 을 올리기 전에 부릅니다.
         * @details 오프셋은 배치 테이블(g_SwBatches)에 실려 upload() 가 올리므로 테이블은 업로드 시점에 완성되어 있어야 한다. 디스패치는 프레임 그래프의 MeshMorph · SkinPalette · MeshSkin 패스다.
         *          파이프라인이 모프 · 스키닝 패스 중 하나도 선언하지 않으면 백엔드가 못 하는 때와 같이 풀을 만들지 않는다(결과 버퍼를 채울 쪽이 없다).
         */
        void prepareMorphPool( const RHIUploadPhase& phase, GPUScene& gpuScene, const FramePSOManager& psoManager, MeshMorphDiagMode morphDiag );

    private:
        /**
         * @brief 이번 프레임 스킨 인스턴스(칸 · 메시)를 팔레트에서 모읍니다 — 인스턴스가 그리는 칸만(숨은 유닛은 스키닝하지 않는다). 순서는 팔레트 순서 그대로다.
         * @details 스킨 결과는 메시가 아니라 칸마다라 배치의 메시로는 모을 수 없다(같은 메시를 캐릭터 여럿이 그린다). 팔레트가 메시 소유권을 싣는다.
         */
        void collectSkinInstances( const GPUScene& gpuScene );
        /** @brief 진단 SkipDispatch 의 결과 버퍼 채우기입니다 — 모프 메시의 레스트를 결과 배치로 올립니다. */
        void uploadRestAsMorphResult( const RHIUploadPhase& phase );
    };
} // namespace sw
