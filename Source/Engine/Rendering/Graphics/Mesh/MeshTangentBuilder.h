/**
 * @file MeshTangentBuilder.h
 * @brief 메시 정점의 탄젠트 · 이음매 표시와 삼각형 목록 용접입니다. 메시를 모르고 정점 · 인덱스 목록만 읽고 쓴다(상태 없음 — 어느 스레드에서 불러도 된다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

namespace sw
{
    /**
     * @struct MeshTangentBuilder
     * @brief 정점의 탄젠트(`MeshVertex::_arrTangent`)를 구하는 기준 한 곳입니다(런타임 메시 · 임포트 · `.mesh` 쓰기가 같은 값을 낸다). 같은 정점 묶기(용접)를 함께 갖는다.
     */
    struct SW_API MeshTangentBuilder
    {
        /** @brief 묶는 키(위치 · 노멀 · UV)의 바이트 수입니다. 세 멤버가 정점 앞쪽에 붙어 있어 키는 정점의 앞 바이트 그대로다. */
        static constexpr size_t kWeldKeyBytes = sizeof( float32 ) * 8;

        /** @brief 정렬 한 칸 — 묶는 키 사본과 정점 번호입니다. 키를 옆에 두어 비교가 정점 배열을 다시 읽지 않는다(캐시 미스가 정렬 비용의 대부분이다). */
        struct WeldItem
        {
            uint8  _arrKey[kWeldKeyBytes];
            uint32 _vertexIndex;
        };

        /** @brief 탄젠트 계산이 쓰는 목록들입니다. 되풀이해 고치는 메시는 하나를 들고 그대로 다시 넘겨, 갱신마다 할당하지 않는다. 한 번에 한 계산만 쓴다. */
        struct Scratch
        {
            vector<uint32>   _listVertexOrder{}; ///< 앞 `computeTangentsAndReuseOrder` 가 정렬해 세운 정점 순서. 이것만 다음 호출이 읽는다
            vector<WeldItem> _listWeldItem{};    ///< 이번 정점을 묶는 키 순서로 세운 것
            vector<uint64>   _listRunHash{};
            vector<float3>   _listTangent{};
            vector<float3>   _listBitangent{};
            vector<uint8>    _listSide{}; ///< 정렬 순서 칸마다 손잡이
        };

        /**
         * @brief 인덱스 삼각형의 탄젠트를 위치 · 노멀 · UV 로 구합니다.
         * @details MikkTSpace 와 같은 규약이다 — 면마다 UV 기울기에서 탄젠트 · 바이탄젠트를 구해 모서리 각도로 가중하고, 위치 · 노멀 · UV 가 비트까지 같은 정점끼리
         *          (손잡이가 같은 면끼리만) 모아 더한 뒤 노멀에 직교화한다. W 는 바이탄젠트 부호(cross( N, T ) 와 면의 바이탄젠트가 같은 쪽이면 +1)다.
         *          UV 가 퇴화해(면적 0) 기울기가 없는 정점은 노멀에 수직이고 +X 에 가장 가까운 방향을 받는다(노멀이 X 축이면 +Z). 셰이더의 노멀 맵은 평평한 맵에서 노멀을 그대로 낸다.
         */
        static void computeTangents( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /** @brief 삼각형 목록 정점(인덱스 0..n-1)의 탄젠트를 구합니다. */
        static void computeTangents( vector<MeshVertex>& inoutListVertex );
        /**
         * @brief 되풀이해 고치는 메시(동적 메시)의 탄젠트를 구합니다. 값은 `computeTangents` 와 비트까지 같고, 어느 정점끼리 묶이는지가 앞 호출과 같으면 정렬하지 않습니다.
         * @param inoutScratch 앞 호출의 정점 순서와 작업 목록입니다. 부르는 쪽이 메시마다 들고 있다가 그대로 다시 넘긴다(처음은 빈 것). 정점 수가 그대로면 다음 호출부터 할당이 없다.
         */
        static void computeTangentsAndReuseOrder( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, Scratch& inoutScratch );
        /**
         * @brief `computeTangents` 가 표시한 이음매 정점에 변 묶음을 적어 이음매 변과 안쪽 변을 두 끝점만으로 가르게 합니다(`MeshVertex::getSeamEdgeMask`).
         * @details 헐 셰이더는 이웃 삼각형을 모른다 — 변을 가르려면 두 끝점의 값뿐이다. 이음매 변마다 두 끝이 비트 하나를 나눠 갖고, 이음매가 아닌 변으로 이어진 정점과는 비트를 나누지 않는다
         *          (그래프 색칠, 비트 6 개). 끝점 하나만 갈린 이음매 변(다트의 끝)의 다른 끝도 이음매 정점이 된다. 정렬이 들어 임포트(`.mesh` 쓰기) · 내장 도형만 부른다 — 런타임에 짓는 메시는
         *          모든 비트(두 끝이 이음매면 이음매 변)로 둔다.
         */
        static void refineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /** @brief `computeTangents` 뒤 `refineSeamEdges` 를 정점 정렬 한 번으로 합니다(`.mesh` 쓰기). */
        static void computeTangentsAndRefineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /** @brief 삼각형 목록(정점 셋이 삼각형 하나)의 인덱스 0..@p vertexCount-1 입니다. */
        static vector<uint32> makeTriangleListIndices( uint32 vertexCount );
        /**
         * @brief 삼각형 목록에서 모든 칸(위치 · 노멀 · UV · 색 · 탄젠트)이 비트까지 같은 정점을 하나로 합쳐 고유 정점과 인덱스로 만듭니다. 마지막 덜 찬 삼각형은 버립니다.
         * @details 그림은 비트까지 같다 — 합치는 정점은 셰이더가 받는 값이 같다. 고유 정점은 처음 쓰인 순서다(정점 읽기가 삼각형 순서를 따른다).
         *          탄젠트를 먼저 구한 정점을 넘긴다(구하기 전에 합치면 이웃 면의 탄젠트가 합쳐진 정점 하나에 모여 값이 달라진다 — 결과는 같지만 순서를 고정한다).
         */
        static void weldTriangleList( const vector<MeshVertex>& listTriangleVertex, vector<MeshVertex>& outListVertex, vector<uint32>& outListIndex );
    };
} // namespace sw
