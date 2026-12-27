/**
 * @file GridReachability.h
 * @brief 셀 이동 범위입니다. 이동력 안에서 갈 수 있는 셀, 그 셀까지의 경로, 공격 사거리 셀을 구합니다.
 * @details 지형 비용과 막힘을 보고, 아군 셀은 지나가되 서지는 못합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"

#include <algorithm>

namespace sw
{
    /**
     * @class GridReachability
     * @brief SRPG(파이어 엠블렘, G 제네레이션, 택틱스) 의 "파란 칸" 입니다. 유닛 종류(지상, 공중, 수중)마다 지형 값이 달라서 이동 비용은 부르는 쪽이 함수로 줍니다.
     * @code
     *     reach.compute( width, height, unitCell, movePoints,
     *         [&]( const int2& from, const int2& to ) { return isEnemyAt( to ) ? -1 : terrainCost( to, moveType ); },
     *         [&]( const int2& cell ) { return isOccupied( cell ) == false; } );
     * @endcode
     * @details 다익스트라입니다(비용은 작은 정수). 결과는 다음 `compute` 까지 남습니다.
     */
    class SW_GAME_API GridReachability
    {
    public:
        static constexpr int32 kUnreached = constant::invalid_index::kInt32;

        /**
         * @param stepCost `int32( const int2& from, const int2& to )` 는 들어가는 비용이다. 음수면 들어가지 못한다
         * @param canStop  `bool( const int2& cell )` 는 설 수 있는가이다. 아군 셀은 지나가기만 한다
         */
        template <typename TStepCost, typename TCanStop>
        void compute( int32 width, int32 height, const int2& start, int32 movePoints, TStepCost&& stepCost, TCanStop&& canStop, bool bDiagonal = false )
        {
            _topology              = GridTopology( width, height );
            const size_t cellCount = static_cast<size_t>( _topology.getCellCount() );
            _listCost.assign( cellCount, kUnreached );
            _listParent.assign( cellCount, int32{ constant::invalid_index::kInt32 } );
            _listStoppable.assign( cellCount, SW_FALSE );
            _listOpen.clear();
            const optional<int32> foundStart = _topology.findIndex( start );
            if ( foundStart.has_value() == false )
                return;
            const int32 startIndex                            = *foundStart;
            _listCost[static_cast<size_t>( startIndex )]      = 0;
            _listStoppable[static_cast<size_t>( startIndex )] = SW_TRUE; // 제자리는 늘 선다
            pushOpen( 0, startIndex );
            const int32 directionCount = bDiagonal ? GridTopology::kNeighborCount : GridTopology::kOrthogonalCount;
            while ( _listOpen.empty() == false )
            {
                std::pop_heap( _listOpen.begin(), _listOpen.end(), &OpenEntry::isWorse );
                const OpenEntry entry = _listOpen.back();
                _listOpen.pop_back();
                if ( entry._cost != _listCost[static_cast<size_t>( entry._index )] )
                    continue; // 더 싼 길로 이미 펼쳤다
                const int2 cell = _topology.toCell( entry._index );
                for ( int32 direction = 0; direction < directionCount; ++direction )
                {
                    const int2            next      = GridTopology::getNeighbor( cell, direction );
                    const optional<int32> foundNext = _topology.findIndex( next );
                    if ( foundNext.has_value() == false )
                        continue;
                    // NOLINTNEXTLINE(readability-suspicious-call-argument): ( 지금 칸, 이웃 칸 ) 차례가 맞다 — 부르는 쪽 람다의 인자 이름과 견줘진 것이다
                    const int32 step = stepCost( cell, next );
                    if ( step < 0 || step > movePoints - entry._cost ) // 남은 이동력보다 비싸면 더하기 전에 거른다 — 큰 비용(막힘을 최대 정수로 적은 지형)을 더하면 int32 가 넘쳐 음수 비용으로 받아들였다
                        continue;
                    const int32 newCost      = entry._cost + step;
                    const int32 nextIndex    = *foundNext;
                    const int32 oldCost      = _listCost[static_cast<size_t>( nextIndex )];
                    const bool  bNoLowerCost = oldCost != kUnreached && oldCost <= newCost;
                    if ( bNoLowerCost )
                        continue;
                    _listCost[static_cast<size_t>( nextIndex )]      = newCost;
                    _listParent[static_cast<size_t>( nextIndex )]    = entry._index;
                    _listStoppable[static_cast<size_t>( nextIndex )] = canStop( next ) ? SW_TRUE : SW_FALSE;
                    pushOpen( newCost, nextIndex );
                }
            }
        }

        /** @brief 이동해서 설 수 있는 셀인가입니다. */
        bool isReachable( const int2& cell ) const;
        /** @brief 그 셀까지의 비용입니다(지나갈 수만 있는 셀 포함). 못 가면 `kUnreached` 입니다. */
        int32 getCost( const int2& cell ) const;
        /** @brief 설 수 있는 셀들입니다(시작 셀 포함). */
        void collectReachable( vector<int2>& outListCell ) const;
        /** @brief 시작 → @p cell 의 셀 목록(시작 포함)입니다. 갈 수 없으면 false 입니다. */
        [[nodiscard]] bool tryMakePath( const int2& cell, vector<int2>& outListCell ) const;
        /** @brief 설 수 있는 셀에서 사거리(맨해튼 @p minRange..@p maxRange) 안에 드는 셀입니다. SRPG 의 "빨간 칸" 이며, 서는 셀과 겹쳐도 넣습니다. */
        void collectAttackCells( int32 minRange, int32 maxRange, vector<int2>& outListCell ) const;
        /** @brief 한 셀에서 사거리 안의 셀들입니다(격자 밖은 뺀다). */
        static void collectRangeCells( const int2& center, int32 minRange, int32 maxRange, const GridTopology& topology, vector<int2>& outListCell );

    private:
        using OpenEntry = GridOpenEntry<int32>;

        void pushOpen( int32 cost, int32 index )
        {
            _listOpen.push_back( OpenEntry{ cost, index } );
            std::push_heap( _listOpen.begin(), _listOpen.end(), &OpenEntry::isWorse );
        }

    private:
        vector<int32>             _listCost{};
        vector<int32>             _listParent{};
        vector<uint8>             _listStoppable{};
        vector<OpenEntry>         _listOpen{};
        mutable GridSearchScratch _cellMarks{}; ///< `collectAttackCells` 의 "한 셀 한 번" 표시
        GridTopology              _topology{};  ///< 너비, 높이, 셀 번호
    };
} // namespace sw
