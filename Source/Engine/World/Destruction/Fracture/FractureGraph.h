/**
 * @file FractureGraph.h
 * @brief 파쇄 결과의 뼈대입니다. 조각(잎)과 묶음(클러스터) 계층, 조각 사이의 연결(맞닿은 면 넓이)을 담습니다. 2D 와 3D 가 같은 타입을 씁니다.
 * @details 노드 0..N-1 이 잎이고, 그 뒤가 묶음이며, 마지막이 루트다.
 *          잎 번호는 계층의 깊이 우선 순서이므로, 노드 하나에 속한 잎은 연속 구간 `[_firstLeaf, _firstLeaf + _leafCount)` 이다.
 *          연결은 잎끼리 맺고, 맞닿은 넓이(2D 는 길이)를 가진다. 구조 지지와 끊김 세기가 이 값을 쓴다.
 *          언리얼 Chaos 의 Geometry Collection 계층(클러스터 레벨)과 연결 그래프에 해당한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    class ValidationContext;
    /** @brief 계층의 노드 하나입니다. 잎은 조각 하나이고, 묶음은 자식 노드들입니다. */
    struct FractureNode
    {
        /** @brief 루트 노드의 부모 값입니다(파괴 에셋이 그대로 쓰고 읽는 칸이라 optional 로 두지 않는다 — 언리얼 `INDEX_NONE` 부모와 같다). */
        static constexpr int32 kRootParent = constant::invalid_index::kInt32;

        float3  _centroid{};            ///< 부피 중심이다(메시 공간).
        float32 _volume{ 0.0f };        ///< 부피다(2D 는 넓이).
        int32   _parent{ kRootParent }; ///< 부모 노드다(루트는 `kRootParent`).
        uint32  _firstChild{ 0 };       ///< `FractureGraph::_listChildNode` 안의 첫 자식 인덱스다.
        uint32  _childCount{ 0 };       ///< 자식 수(잎은 0)
        uint32  _firstLeaf{ 0 };        ///< 이 노드가 포함한 첫 잎이다.
        uint32  _leafCount{ 0 };        ///< 포함한 잎 수다(잎은 1).
        uint8   _depth{ 0 };            ///< 루트 0 부터 센 깊이다. 피해 임계값 테이블의 인덱스로 쓴다.

        /** @brief 잎이면 true 입니다. */
        bool isLeaf() const { return _childCount == 0; }
        /** @brief 포함한 잎 구간 `[_firstLeaf, getLeafEnd())` 의 끝입니다. */
        uint32 getLeafEnd() const { return _firstLeaf + _leafCount; }
    };
} // namespace sw

namespace sw
{
    /** @brief 맞닿은 두 잎입니다. 작은 번호가 A 입니다. */
    struct FractureLink
    {
        uint32  _leafA{ 0 };
        uint32  _leafB{ 0 };
        float32 _area{ 0.0f }; ///< 맞닿은 면 넓이(2D 는 맞닿은 변 길이)
    };
} // namespace sw

namespace sw
{
    /** @brief 노드 계층과 잎 연결입니다. 파일 머리말을 참고하세요. */
    struct SW_API FractureGraph
    {
        vector<FractureNode> _listNode;      ///< 잎이 앞쪽 `_leafCount` 개, 묶음이 그 뒤, 루트가 마지막이다.
        vector<uint32>       _listChildNode; ///< 노드마다 자식 번호 구간이다.
        vector<FractureLink> _listLink;      ///< 잎 연결이다(A < B, A 와 B 순으로 정렬).
        uint32               _leafCount{ 0 };

        /** @brief 루트 노드 번호입니다. 비었으면 0 입니다. */
        uint32 getRootNode() const { return _listNode.empty() ? 0u : static_cast<uint32>( _listNode.size() - 1 ); }
        /** @brief 노드의 자식 번호들입니다. */
        vector_reference<const uint32> getChildren( uint32 node ) const;
        /** @brief 가장 깊은 노드의 깊이 + 1 입니다. */
        uint32 getDepthCount() const;
        /** @brief 구조가 맞는지(잎 구간, 부모, 자식, 연결 범위) 검사합니다. 틀리면 그 까닭(문장이 틀린 곳)입니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 모두 비웁니다. */
        void clear();

        // 잎(조각)만 있는 그래프에 묶음 계층을 만드는 함수 모음입니다. 2D 와 3D 가 함께 씁니다.
        /**
         * @brief @p inoutGraph 의 잎(노드 = 잎, 묶음 없음)과 연결로 묶음 계층을 만들고 잎을 다시 매깁니다.
         * @param listLevelCount 레벨마다 묶음 수입니다(위에서 아래로). 비면 루트 하나가 모든 잎을 포함합니다.
         * @param outListLeafOrder 새 잎 번호에서 이전 잎 번호로 가는 매핑입니다. 잎 데이터(형상, 껍질)를 이 순서로 옮깁니다.
         */
        static void populateHierarchy( FractureGraph& inoutGraph, vector_reference<const uint32> listLevelCount, vector<uint32>& outListLeafOrder );
        /** @brief 연결 목록을 A < B, A 와 B 순으로 정렬하고 같은 쌍을 합칩니다(넓이를 더합니다). */
        static void normalizeLinks( vector<FractureLink>& inoutListLink );
    };

    /** @brief 쪼개기 도중 부피(2D 는 넓이)가 있는 조각의 번호표와 잎 그래프입니다. 3D 메시 쪼개기(에디터)와 2D 다각형 쪼개기가 함께 쓴다. */
    struct FracturePieceSet
    {
        vector<uint32> _listPieceOfSite; ///< 시드 → 조각 번호. 빈 셀 · 부피 0 은 0xFFFFFFFF 다
        vector<uint32> _listSiteOfPiece; ///< 조각 → 시드 번호
        FractureGraph  _graph;
    };
} // namespace sw
