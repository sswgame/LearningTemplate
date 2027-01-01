/**
 * @file FrameGraphResource.h
 * @brief 프레임 그래프에만 있는 자원의 이름입니다 — 프레임 시작의 등록(`FramePassExecutor::beginFrame`)과 프레임 패스 실행 원형(`<원형>PassExecutor.cpp`)이 같은 이름을 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

namespace sw
{
    /**
     * @struct FrameGraphResource
     * @brief 프레임 그래프에만 있는 자원 이름(파이프라인 XML `frame_compute.renderfeature.xml` 의 `_listResource`)입니다. 한 번만 intern 한다(전역 문자열 표의 뮤텍스를 프레임마다 잡지 않는다).
     * @details 뷰 그래프도 쓰는 이름(컬링 버퍼 · 차례 표시 · 깊이 사본 · HZB · 가림 타일)은 `ViewGraphResource` 한 곳에 있다 — 두 그래프가 같은 이름으로 같은 버퍼를 가리킨다.
     *          컬링 버퍼는 등록 접근(프레임 시작이자 끝)이 달라 이름을 나눈다 — 인자는 간접 인자, 가시 목록은 셰이더 읽기, 전환 상태 · 차례 표시는 UAV.
     */
    struct FrameGraphResource
    {
        /// @brief 뷰 그래프 `OccludedOrders` 의 칸 1 — 뒤 단계 간접 디스패치 인자(`_lateCullDispatchArgs`). 칸 0 은 차례 목록이다.
        static constexpr uint32 kLateDispatchArgsSlot = 1;

        static const hashed_string& deformVertices() { return names()._deformVertices; }
        static const hashed_string& skinPalette() { return names()._skinPalette; }
        static const hashed_string& lightGrid() { return names()._lightGrid; }
        static const hashed_string& sceneVoxelBuffer() { return names()._sceneVoxelBuffer; }
        static const hashed_string& probeIrradiance() { return names()._probeIrradiance; }
        static const hashed_string& probeHistory() { return names()._probeHistory; }
        static const hashed_string& canvasMarkers() { return names()._canvasMarkers; }
        /** @brief 뷰마다 지난 프레임 장면 깊이(첨부) — 깊이 히스토리 패스가 셰이더 읽기로 읽는다. */
        static const RenderGraphTextureSRV& getPreviousSceneDepth() { return names()._previousSceneDepth; }
        /** @brief 지난 프레임의 비 가림 맵 깊이 — 깊이 히스토리 패스가 셰이더 읽기로 읽는다. 셰이더 읽기에서 시작해 장면 깊이(깊이 쓰기)와 이름을 나눈다(그래프는 이름마다 상태 하나). */
        static const RenderGraphTextureSRV& getRainOcclusionDepth() { return names()._rainOcclusionDepth; }
        /** @brief 메시 드로우가 선언 없이 읽는 버퍼(인스턴스 · 변형 정점)입니다. */
        static const vector<hashed_string>& getMeshInput() { return names()._listMeshInput; }
        /** @brief 메시 입력에 라이트 버퍼를 더한 것입니다(입자 라이트를 쓰는 프레임). */
        static const vector<hashed_string>& getMeshInputAndLights() { return names()._listMeshInputAndLight; }

    private:
        /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(초기화 가드는 `names()` 하나). */
        struct Names
        {
            hashed_string         _deformVertices{ "DeformVertices" };
            hashed_string         _skinPalette{ "SkinPalette" };
            hashed_string         _lightGrid{ "LightGrid" };
            hashed_string         _sceneVoxelBuffer{ "SceneVoxels" };
            hashed_string         _probeIrradiance{ "ProbeIrradiance" };
            hashed_string         _probeHistory{ "ProbeHistory" };
            hashed_string         _canvasMarkers{ "CanvasMarkers" };
            RenderGraphTextureSRV _previousSceneDepth{ hashed_string( "PreviousSceneDepth" ) };
            RenderGraphTextureSRV _rainOcclusionDepth{ hashed_string( "RainOcclusionDepth" ) };
            vector<hashed_string> _listMeshInput{ VFXGPUSimulation::getInstanceBufferUAV()._name, _deformVertices };
            vector<hashed_string> _listMeshInputAndLight{ VFXGPUSimulation::getInstanceBufferUAV()._name, _deformVertices, VFXGPUSimulation::getLightBufferUAV()._name };
        };

        static const Names& names()
        {
            static const Names s_names{};
            return s_names;
        }
    };
} // namespace sw
