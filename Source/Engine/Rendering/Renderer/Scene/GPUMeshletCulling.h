/**
 * @file GPUMeshletCulling.h
 * @brief meshlet 컬링이 맡는 배치 목록과 그 간접 인자 구간의 배치입니다. `GPUScene` 이 배치 표와 함께 다시 정합니다.
 * @details 언리얼 Nanite 의 클러스터 컬링 · 유니티 GPU Resident Drawer 의 meshlet 자리다. 배치 컬링(gpu_cull.hlsl)이 낸 보이는 인스턴스 수를 받아
 *          살아남은 (인스턴스, meshlet) 쌍마다 간접 드로우 하나를 쌍 차례로 모아 쓴다(meshlet_cull.hlsl). 메시 셰이더 · 가시 인덱스 압축을 쓰지 않아 정점
 *          셰이더와 그리는 순서가 그대로이고, 개수 버퍼 간접 드로우가 있는 백엔드만 켠다. 인자 구간은 컬링 뷰(주 시점 · 태양 캐스케이드)마다 한 벌이다.
 *          태양 뷰는 캐스케이드 컬링 슬롯이고, 캐스케이드 컬링이 꺼져 있으면 합친 그림자 칸 하나다.
 *          shortcut: 점 · 스팟 그림자 타일 · 가상 그림자 페이지는 배치 인자로 그린다(뷰마다 인자 한 벌이라 수십 뷰는 메모리가 는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "shared/binding/binding_slots.hlsli"
#include "shared/scene/scene_compute_params.hlsli"

namespace sw
{
    /**
     * @class GPUMeshletCulling
     * @brief meshlet 컬링의 일 목록 · 모은 meshlet · 인자 구간입니다(CPU 만).
     */
    class SW_API GPUMeshletCulling
    {
    public:
        /** @brief meshlet 컬링이 맡는 배치 하나입니다. */
        struct DrawJob
        {
            uint32 _batchIndex{ 0 };
            uint32 _meshletBase{ 0 }; ///< 모은 meshlet 버퍼의 첫 원소
            uint32 _meshletCount{ 0 };
            uint32 _capacity{ 0 };   ///< 배치의 가시 칸 — 보이는 인스턴스 수의 상한
            uint32 _argsOffset{ 0 }; ///< 한 뷰의 meshlet 인자 구간 안에서 이 일의 개수 원소(드로우 인자는 다음 원소부터)
            uint32 _sectionFirstIndex{ 0 };

            /** @brief 간접 드로우 인자 칸 수(개수 버퍼 드로우의 상한)입니다. */
            uint32 getMaxDrawCount() const { return _capacity * _meshletCount; }
            /** @brief 보임 마스크 낱말 수입니다(meshlet_cull.hlsl `getMaskWordCount` 와 같은 식). */
            uint32 getMaskWordCount() const { return ( getMaxDrawCount() + SW_MESHLET_MASK_BITS - 1u ) / SW_MESHLET_MASK_BITS; }
            /** @brief 이 일이 인자 구간에서 쓰는 원소 수 — 개수 1 + 드로우 상한 + 그 뒤의 스크래치(마스크 낱말 · 시작 자리 낱말)입니다. */
            uint32 getArgsElementCount() const;
        };

        /** @brief 배치 하나의 드로우 상한입니다. Vulkan 이 `multiDrawIndirect` 장치에 보장하는 `maxDrawIndirectCount` 최솟값(2^16-1, 명세 "Required Limits")입니다. */
        static constexpr uint32 kMaxDrawsPerBatch = 65535u;
        /** @brief 모든 배치의 인자 원소 합 상한입니다(인자 버퍼 20 바이트 × 이 값 = 뷰마다 약 5 MiB). */
        static constexpr uint32 kMaxArgsElements = 1u << 18;
        /** @brief 인자 구간을 갖는 컬링 뷰 수 — 0 은 주 시점, 1.. 은 태양 캐스케이드입니다. */
        static constexpr uint32 kViewCount = 1u + SW_SHADOW_CASCADE_MAX;

        /**
         * @brief 컬링 슬롯 @p cullSlot 의 meshlet 뷰 번호입니다. 주 시점 슬롯도 태양 슬롯도 아니면 비었습니다.
         * @param sunSlotBase 태양 그림자의 첫 컬링 슬롯(캐스케이드 슬롯, 캐스케이드 컬링이 꺼졌으면 합친 칸), @p sunSlotCount 그 수
         */
        [[nodiscard]] static optional<uint32> findViewIndex( uint32 cullSlot, uint32 mainSlot, uint32 sunSlotBase, uint32 sunSlotCount );
        /**
         * @brief 원뿔 판정의 눈입니다(`GPUMeshletCullParams::_coneView`). 원근 투영은 눈 위치(w 1), 직교 투영은 깊이가 늘어나는 방향(w 2)입니다.
         * @param viewProj 행 벡터 규약의 뷰 × 투영. 클립 w 를 만드는 열(_14 _24 _34)이 0 이면 직교다.
         */
        [[nodiscard]] static float4 makeConeView( const float4x4& viewProj, const float3& eye );

        void clear();
        /**
         * @brief 배치를 일로 더합니다. 상한을 넘거나 그릴 것이 없으면 false 이고, 그 배치는 배치 단위 간접 인자로 그립니다.
         * @param capacity 배치의 가시 칸(`GPUMeshBatch::_visibleCapacity`)
         * @param listMeshlet 배치 인덱스 범위의 meshlet. 같은 범위를 쓰는 배치는 한 벌을 나눠 쓴다.
         */
        bool tryAddJob( uint32 batchIndex, uint32 capacity, uint32 sectionFirstIndex, span<const shadermath::GPUMeshlet> listMeshlet );

        const vector<DrawJob>&                getJobs() const { return _listJob; }
        const vector<shadermath::GPUMeshlet>& getMeshlets() const { return _listMeshlet; }
        /** @brief 한 뷰의 meshlet 인자 구간 원소 수(일마다 `getArgsElementCount`)입니다. */
        uint32 getArgsCount() const { return _argsCount; }

    private:
        /** @brief 모은 버퍼에 담은 원본 범위 하나의 자리입니다. */
        struct MeshletRange
        {
            uint32 _base{ 0 };
            uint32 _count{ 0 };
        };

        vector<DrawJob>                _listJob;
        vector<shadermath::GPUMeshlet> _listMeshlet;
        /** @brief 원본 meshlet 범위의 시작 주소에서 모은 버퍼 자리입니다. `clear` 마다 비운다. */
        unordered_map<const shadermath::GPUMeshlet*, MeshletRange> _mapMeshletRange;
        uint32                                                     _argsCount{ 0 };
    };
} // namespace sw
