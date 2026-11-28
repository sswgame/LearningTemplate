/**
 * @file UnionFind.h
 * @brief 원소 수로 만드는 유니온 파인드(서로소 집합)입니다. 부모 배열을 형식이 소유해 "스스로가 루트" 로 채우는 시작 조건을 부르는 쪽이 지키지 않아도 된다.
 * @details 합칠 때 작은 번호를 루트로 삼아 결과가 합치는 순서에 좌우되지 않습니다(결정적). 찾기는 경로 압축을 한다.
 *          언리얼 `FDisjointSet` · Godot `DisjointSet` 처럼 배열을 형식 안에 둔다(예전 `UnionFindUtil` 은 바깥 배열 위의 정적 함수였다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief [0, 원소 수) 번호의 서로소 집합입니다. */
    class UnionFind
    {
    public:
        /** @brief 원소 @p elementCount 개를 저마다 따로인 집합으로 둡니다. */
        explicit UnionFind( uint32 elementCount )
            : _listParent( elementCount )
        {
            for ( uint32 index = 0; index < elementCount; ++index )
            {
                _listParent[index] = index;
            }
        }

        /** @brief 원소 수입니다. */
        [[nodiscard]] uint32 getElementCount() const { return static_cast<uint32>( _listParent.size() ); }

        /** @brief @p element 의 루트를 찾고, 가는 경로의 원소를 루트에 바로 잇습니다(경로 압축). 범위 밖이면 단언합니다. */
        [[nodiscard]] uint32 findRoot( uint32 element )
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
        vector<uint32> _listParent; ///< 원소 → 부모(루트는 자기 자신)
    };
} // namespace sw
