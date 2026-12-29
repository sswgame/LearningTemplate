/**
 * @file MeshletSet.h
 * @brief 메시의 그릴 인덱스 흐름을 메시렛(연속 삼각형 묶음)으로 나눈 목록입니다. 메시렛 컬링(meshlet_cull.hlsl)이 메시렛마다 간접 인자를 만듭니다.
 * @details 메시렛은 인덱스 버퍼의 연속 범위라 인덱스 · 정점 버퍼를 바꾸지 않는다(로드할 때 짓고 `.mesh` 형식은 그대로다). 삼각형 순서를 바꾸지 않으므로
 *          묶음의 공간 뭉침은 임포터가 맞춘 정점 캐시 순서를 따른다. 경계 · 법선 원뿔은 meshoptimizer(MIT) 의 `meshopt_computeClusterBounds` 가 구한다.
 *          https://github.com/zeux/meshoptimizer#mesh-shading
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"

#include "shared/scene/scene_compute_params.hlsli"

namespace sw
{
    class Mesh;
    struct MeshVertex;

    /**
     * @struct MeshletSet
     * @brief 메시 하나의 메시렛 목록입니다(`_firstIndex` 오름차순, 그릴 인덱스 흐름 = LOD 0 뒤에 낮은 단계).
     */
    struct SW_API MeshletSet
    {
        static constexpr uint32 kTrianglesPerMeshlet = 64;
        /** @brief LOD 0 삼각형이 이보다 적은 메시는 나누지 않는다 — 메시렛마다 드로우 하나를 더 내는 비용이 거르는 이득보다 크다. */
        static constexpr uint32 kMinMeshTriangles = 4096;

        vector<shadermath::GPUMeshlet> _listMeshlet;

        /** @brief 정점이 GPU 에서 바뀌지 않는 정지 메시이고 삼각형이 `kMinMeshTriangles` 이상이면 true 입니다(변형하면 메시렛 경계가 틀린다). */
        [[nodiscard]] static bool isEligible( const Mesh& mesh );
        /** @brief 메시렛이 넘지 못하는 그릴 인덱스 흐름의 위치(구간 · LOD · LOD 구간의 처음과 끝)를 오름차순으로 냅니다. */
        static void collectBoundaries( const Mesh& mesh, vector<uint32>& outListBoundary );

        /**
         * @brief 그릴 인덱스 흐름(@p listIndex 뒤에 @p listLODIndex)을 메시렛으로 나눠 다시 채웁니다.
         * @param listVertex LOD 0 정점, @p listLODVertex 낮은 단계 정점. @p listLODIndex 의 값은 LOD 0 정점 수를 더한 그릴 정점 번호입니다.
         * @param listBoundary 메시렛이 넘지 않는 흐름 위치(오름차순, 3 의 배수).
         */
        void build( span<const MeshVertex> listVertex, span<const MeshVertex> listLODVertex, span<const uint32> listIndex, span<const uint32> listLODIndex, span<const uint32> listBoundary );

        /** @brief 그릴 인덱스 흐름 [@p firstIndex, +@p indexCount) 를 빈틈없이 덮는 메시렛 구간입니다. 경계가 맞지 않으면 빈 구간입니다. */
        [[nodiscard]] span<const shadermath::GPUMeshlet> find( uint32 firstIndex, uint32 indexCount ) const;
    };
} // namespace sw
