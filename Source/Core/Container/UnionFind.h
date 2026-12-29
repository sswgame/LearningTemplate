/**
 * @file UnionFind.h
 * @brief 원소 수로 만드는 유니온 파인드(서로소 집합)입니다. 부모 배열을 형식이 소유해 "스스로가 루트" 로 채우는 시작 조건을 부르는 쪽이 지키지 않아도 된다.
 * @details 합칠 때 작은 번호를 루트로 삼아 결과가 합치는 순서에 좌우되지 않습니다(결정적). 찾기는 경로 압축을 한다.
 *          언리얼 `FDisjointSet` · Godot `DisjointSet` 처럼 배열을 형식 안에 둔다. 파괴 · 애니메이션 성분 · 렌더 그래프 별칭 · 내비 클러스터가 이 한 벌을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief [0, 원소 수) 번호의 서로소 집합입니다. */
    class UnionFind
    {
    public:
        /** @brief 원소 @p elementCount 개를 저마다 따로인 집합으로 둡니다. */
        explicit UnionFind( uint32 elementCount = 0 ) { reset( elementCount ); }

        /** @brief 원소 @p elementCount 개를 저마다 따로인 집합으로 다시 둡니다. 배열 할당은 재사용한다(다시 지을 때마다 부르는 쪽 · 애니메이션 성분 묶기). */
        void reset( uint32 elementCount )
        {
            _listParent.resize( elementCount );
            for ( uint32 index = 0; index < elementCount; ++index )
            {
                _listParent[index] = index;
            }
        }

        /** @brief 원소 수입니다. */
        [[nodiscard]] uint32 getElementCount() const { return static_cast<uint32>( _listParent.size() ); }

        /** @brief @p element 의 루트를 찾고, 가는 경로의 원소를 루트에 바로 잇습니다(경로 압축). 범위 밖이면 단언합니다. */
        [[nodiscard]] uint32 findRoot( uint32 element ) const
        {
            SW_ASSERT( element < getElementCount() && "UnionFind element out of range" );
            uint32 root = element;
            while ( _listParent[root] != root )
            {
                root = _listParent[root];
            }
            while ( _listParent[element] != root )
            {
                const uint32 next    = _listParent[element];
                _listParent[element] = root;
                element              = next;
            }
            return root;
        }

        /** @brief 두 원소의 집합을 합칩니다. 작은 번호의 루트가 합친 집합의 루트가 됩니다. */
        void unite( uint32 lhs, uint32 rhs )
        {
            const uint32 rootLhs = findRoot( lhs );
            const uint32 rootRhs = findRoot( rhs );
            if ( rootLhs == rootRhs )
                return;
            if ( rootLhs < rootRhs )
                _listParent[rootRhs] = rootLhs;
            else
                _listParent[rootLhs] = rootRhs;
        }

    private:
        mutable vector<uint32> _listParent; ///< 원소 → 부모(루트는 자기 자신). 찾기가 경로를 압축해 const 조회도 쓴다 — 여러 스레드가 함께 부르지 않는다
    };
} // namespace sw
