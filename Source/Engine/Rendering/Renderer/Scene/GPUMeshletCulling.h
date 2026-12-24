/**
 * @file GPUMeshletCulling.h
 * @brief 주 시점 meshlet 컬링이 맡는 배치 목록과 그 간접 인자 구간의 배치입니다. `GPUScene` 이 배치 표와 함께 다시 정합니다.
 * @details 언리얼 Nanite 의 클러스터 컬링 · 유니티 GPU Resident Drawer 의 meshlet 자리다. 배치 컬링(gpu_cull.hlsl)이 낸 보이는 인스턴스 수를 받아
 *          (보이는 인스턴스, meshlet) 쌍마다 간접 드로우 하나를 쓴다(meshlet_cull.hlsl). 메시 셰이더 · 가시 인덱스 압축을 쓰지 않아 정점 셰이더와
 *          그리는 순서가 그대로이고, 개수 버퍼 간접 드로우가 있는 백엔드만 켠다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "scene/scene_compute_params.hlsli"

namespace sw
{
    /** @brief meshlet 컬링이 맡는 배치 하나입니다. */
    struct GPUMeshletDrawJob
    {
        uint32 _batchIndex{ 0 };
        uint32 _meshletBase{ 0 }; ///< 모은 meshlet 버퍼의 첫 원소
        uint32 _meshletCount{ 0 };
        uint32 _capacity{ 0 };   ///< 배치의 가시 칸 — 보이는 인스턴스 수의 상한
        uint32 _argsOffset{ 0 }; ///< meshlet 인자 구간 안에서 이 일의 개수 원소(드로우 인자는 다음 원소부터)
        uint32 _sectionFirstIndex{ 0 };

        /** @brief 간접 드로우 인자 칸 수(개수 버퍼 드로우의 상한)입니다. */
        uint32 getMaxDrawCount() const { return _capacity * _meshletCount; }
    };

    /**
     * @class GPUMeshletCulling
     * @brief meshlet 컬링의 일 목록 · 모은 meshlet · 인자 구간입니다(CPU 만).
     */
    class SW_API GPUMeshletCulling
    {
    public:
        /** @brief 배치 하나의 드로우 상한입니다. Vulkan 이 `multiDrawIndirect` 장치에 보장하는 `maxDrawIndirectCount` 최솟값(2^16-1, 명세 "Required Limits")입니다. */
        static constexpr uint32 kMaxDrawsPerBatch = 65535u;
        /** @brief 모든 배치의 드로우 상한 합입니다(인자 버퍼 20 바이트 × 이 값 = 약 5 MiB). */
        static constexpr uint32 kMaxDraws = 1u << 18;

        void clear();
        /**
         * @brief 배치를 일로 더합니다. 상한을 넘거나 그릴 것이 없으면 false 이고, 그 배치는 배치 단위 간접 인자로 그립니다.
         * @param capacity 배치의 가시 칸(`GPUMeshBatch::_visibleCapacity`)
         * @param listMeshlet 배치 인덱스 범위의 meshlet. 같은 범위를 쓰는 배치는 한 벌을 나눠 쓴다.
         */
        bool tryAddJob( uint32 batchIndex, uint32 capacity, uint32 sectionFirstIndex, span<const shadermath::GPUMeshlet> listMeshlet );

        const vector<GPUMeshletDrawJob>&      getJobs() const { return _listJob; }
        const vector<shadermath::GPUMeshlet>& getMeshlets() const { return _listMeshlet; }
        /** @brief meshlet 인자 구간의 원소 수(일마다 개수 1 + 드로우 상한)입니다. */
        uint32 getArgsCount() const { return _argsCount; }

    private:
        /** @brief 모은 버퍼에 담은 원본 범위 하나의 자리입니다. */
        struct MeshletRange
        {
            uint32 _base{ 0 };
            uint32 _count{ 0 };
        };

        vector<GPUMeshletDrawJob>      _listJob;
        vector<shadermath::GPUMeshlet> _listMeshlet;
        /** @brief 원본 meshlet 범위의 시작 주소에서 모은 버퍼 자리입니다. `clear` 마다 비운다. */
        unordered_map<const shadermath::GPUMeshlet*, MeshletRange> _mapMeshletRange;
        uint32                                                     _argsCount{ 0 };
    };
} // namespace sw
