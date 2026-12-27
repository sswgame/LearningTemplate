/**
 * @file FrameMeshDeformState.h
 * @brief 프레임 데이터(`FrameRenderState::_deform`)가 값 멤버로 가지는 정점 변형 상태입니다. 인스턴스 애니메이션, 모프, 스킨, 정점 애니메이션(VAT) 컴퓨트가 함께 쓰는 상수 버퍼, 풀, 스크래치를 묶습니다(시간은 `FrameRenderState::_frameClock`).
 * @details 데이터만 담는 비가상 부품입니다. 디스패치 순서(컬링보다 앞)와 기록은 패스 실행(`FrameRecorder`)이 정합니다.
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
    class Mesh;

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
        RHIConstantBuffer _meshSkinCb{};          ///< 스킨 디스패치 상수 버퍼다.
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
    };
} // namespace sw
