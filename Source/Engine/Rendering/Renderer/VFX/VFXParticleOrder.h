/**
 * @file VFXParticleOrder.h
 * @brief 방출기 안 입자의 그리는 순서(`VFXSortMode`) 구간과, 그 구간을 채우는 GPU 정렬 일입니다.
 * @details 입자 데이터는 옮기지 않고 순서(입자 번호의 `uint32`)만 만든다 — 뷰들이 입자 버퍼 하나를 함께 쓰고, 셰이더는 순서 구간으로 입자를 고른다.
 *          `ViewDepth` 는 (방출기, 뷰)마다 구간 하나, 나이 순서는 방출기마다 하나다. 깊이 규칙은 메시 투명 정렬(`GPUTransparentSorter::makeTransparentSortKey`)과 같다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/VFX/GPUParticle.h"

namespace sw
{
    /**
     * @struct VFXParticleOrder
     * @brief GPU 순서 버퍼(`VFXGPUSimulation` 소유) 안에서 방출기 하나(뷰 깊이면 방출기 × 뷰 하나)의 구간입니다.
     * @details 구간이 없으면(정렬하지 않는 방출기) `_first` 가 무효 값이고 셰이더는 인스턴스 번호를 그대로 쓴다.
     */
    struct VFXParticleOrder
    {
        uint32 _first{ constant::InvalidIndex::kUint32 };
        uint32 _count{ 0 };
    };

    /**
     * @struct VFXGPUParticleSortJob
     * @brief 방출기 하나(ViewDepth 는 방출기 × 뷰 하나)의 정렬 일입니다. 게임 스레드가 자리에 구간을 주며 싣고, 렌더 스레드가 워크그룹 하나로 정렬한다(vfx_particle_sort.hlsl).
     */
    struct VFXGPUParticleSortJob
    {
        uint32      _batchIndex{ 0 }; ///< `GPUSceneSnapshot::Particles::_listBatch` 의 번호
        uint32      _orderFirst{ 0 }; ///< GPU 순서 버퍼 안 구간의 첫 칸(풀 크기 칸)
        VFXSortMode _sortMode{ VFXSortMode::None };
        float3      _eye{};  ///< ViewDepth: 그 뷰의 눈(월드)
        float3      _axis{}; ///< ViewDepth: 깊이 축(영벡터면 눈까지의 거리)
    };
} // namespace sw
