/**
 * @file GridTopology.h
 * @brief 2D 셀 격자의 모양(셀 번호, 경계, 이웃 순서)과, 너비 우선 탐색과 표시에 쓰는 재사용 스크래치, A* · 다익스트라의 열린 목록 항목(`GridOpenEntry`)을 정의합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    /**
     * @struct GridTopology
     * @brief 너비 × 높이 셀 격자의 셀 번호(`y × 너비 + x`), 경계, 이웃 순서를 담습니다.
     * @details 이웃 순서는 하나로 고정이다. 앞 네 개가 직교(+x, -x, +y, -y)이고, 뒤 네 개가 대각선(+x+y, +x-y, -x+y, -x-y)이다.
     *          탐색 결과(경로, 흐름장, 번짐 알림 순서)가 이 순서에 매이므로, 바꾸면 결정적 시뮬레이션의 결과가 바뀐다.
     *          내비, 장치, 키트가 같은 표를 쓴다.
     *          셀 격자를 든 클래스는 `_width` 와 `_height` 를 따로 두지 않고 이것 하나를 멤버로 들며, `y × 너비 + x` 를 손으로 적지 않는다.
     * @note 셀 번호는 int32 이다. 셀 수가 int32 를 넘는 격자는 저장소부터 만들 수 없다. 타일맵은 `TileMapXMLData::kMaxTileCount` 로 막는다.
     */
    struct GridTopology
    {
        static constexpr int32 kOrthogonalCount = 4;
        static constexpr int32 kNeighborCount   = 8;
        static constexpr int32 kArrOffsetX[kNeighborCount]{ 1, -1, 0, 0, 1, 1, -1, -1 };
        static constexpr int32 kArrOffsetY[kNeighborCount]{ 0, 0, 1, -1, 1, -1, 1, -1 };

        int32 _width{ 0 };
        int32 _height{ 0 };

        constexpr GridTopology() = default;
        constexpr GridTopology( int32 width, int32 height )
            : _width{ width > 0 ? width : 0 }
            , _height{ height > 0 ? height : 0 }
        {
        }

        /** @brief @p cell 의 @p direction 번째 이웃을 반환합니다. 경계는 보지 않습니다. */
        static constexpr int2 getNeighbor( const int2& cell, int32 direction ) { return int2{ cell._x + kArrOffsetX[direction], cell._y + kArrOffsetY[direction] }; }

        constexpr bool isInside( int32 x, int32 y ) const { return 0 <= x && x < _width && 0 <= y && y < _height; }
        constexpr bool isInside( const int2& cell ) const { return isInside( cell._x, cell._y ); }
        /** @brief @p origin(왼쪽 아래)에서 @p size 셀 사각형(발자국)이 모두 격자 안이면 true 입니다. 크기는 1 이상을 넘겨야 합니다. */
        constexpr bool isRectInside( const int2& origin, const int2& size ) const
        {
            return 0 <= origin._x && 0 <= origin._y && origin._x + size._x <= _width && origin._y + size._y <= _height;
        }
        constexpr int32 toIndex( int32 x, int32 y ) const { return y * _width + x; }
        constexpr int32 toIndex( const int2& cell ) const { return toIndex( cell._x, cell._y ); }
        constexpr int2  toCell( int32 index ) const { return int2{ index % _width, index / _width }; }
        constexpr int32 getCellCount() const { return _width * _height; }

        /**
         * @brief 격자 크기(너비 · 높이)를 쓰고 읽습니다. 읽으면 저장된 크기를 돌려주고(음수는 거절), 쓰면 이 크기를 돌려줍니다. 셀은 `serializeCells` 가 그 크기로 읽는다.
         * @details 격자 크기는 설정(땅 · 밭 크기)이 정한다 — `expect` 로 같은 크기만 받지 않고 저장된 크기를 읽어 맞춘다(감사 A-6). 바이트는 예전 `expect` 두 칸과 같다.
         */
        GridTopology serializeSize( StateIO& io ) const
        {
            int32 savedWidth  = _width;
            int32 savedHeight = _height;
            io.value( savedWidth );
            io.value( savedHeight );
            io.check( 0 <= savedWidth && 0 <= savedHeight );
            GridTopology saved;
            saved._width  = savedWidth;
            saved._height = savedHeight;
            return saved;
        }

        /**
         * @brief 이 격자의 셀 상태 @p inoutListCell(셀 번호 순, 셀 수만큼)을 행 우선으로 쓰고 읽습니다. 셀마다 @p cell( io, 셀 ) 을 부릅니다. 읽을 때 셀은 저장된 크기 @p saved(`serializeSize`)다.
         * @details 같은 좌표에 옮긴다 — 커졌으면 새 셀은 지금 값 그대로이고, 줄어 밖에 남은 셀에 내용이 있으면(@p isEmpty 가 거짓) 거절한다(그 내용을 조용히 버리지 않는다).
         *          셀마다 적어도 @p minBytesPerCell 바이트라 남은 바이트로 담을 수 없는 크기를 거절한다.
         */
        template <typename TCell, typename TCellFunc, typename TEmptyFunc>
        void serializeCells( StateIO& io, const GridTopology& saved, vector<TCell>& inoutListCell, uint32 minBytesPerCell, TCellFunc&& cell, TEmptyFunc&& isEmpty ) const
        {
            if ( io.isOk() == false )
                return;
            const int32 savedWidth  = saved._width;
            const int32 savedHeight = saved._height;
            if ( io.isWriting() )
            {
                for ( TCell& entry : inoutListCell )
                {
                    cell( io, entry );
                }
                return;
            }
            const uint64 savedCount = static_cast<uint64>( savedWidth > 0 ? savedWidth : 0 ) * static_cast<uint64>( savedHeight > 0 ? savedHeight : 0 );
            if ( io.check( savedCount * minBytesPerCell <= io.getArchive().getRemainingBytes() ) == false )
                return;
            vector<TCell> listFitted = inoutListCell; // 저장에 없는(늘어난) 셀은 지금 값(설정이 막 만든 셀 — 지형 같은 지도 값) 그대로다
            for ( int32 y = 0; y < savedHeight; ++y )
            {
                for ( int32 x = 0; x < savedWidth; ++x )
                {
                    TCell saved{};
                    cell( io, saved );
                    if ( io.isOk() == false )
                        return;
                    if ( isInside( x, y ) )
                        listFitted[static_cast<size_t>( toIndex( x, y ) )] = std::move( saved );
                    else if ( io.check( isEmpty( saved ) ) == false )
                        return; // 줄어든 격자 밖에 내용이 남았다
                }
            }
            inoutListCell = std::move( listFitted );
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class GridSearchScratch
     * @brief 셀 번호 위의 너비 우선 탐색과 "한 번만" 표시에 쓰는 스크래치입니다. 호출마다 W × H 를 새로 잡거나 지우지 않습니다.
     * @details `begin` 은 세대 번호만 올려서 지난 표시를 한 번에 무효로 만든다. 용량이 모자랄 때만 늘리고, 세대가 한 바퀴 돌면 그때 한 번 지운다.
     *          큐는 머리 위치가 앞으로만 가는 배열이라 꺼낸 셀도 남는다. `getVisitOrder` 가 방문 순서를 그대로 돌려준다.
     * @code
     *     _search.begin( topology.getCellCount() );
     *     _search.visit( topology.toIndex( start ), constant::invalid_index::kInt32 );
     *     while ( _search.hasNext() )
     *     {
     *         const int32 index = _search.popNext();
     *         for ( int32 direction = 0; direction < GridTopology::kOrthogonalCount; ++direction )
     *             ... if ( 지나갈 수 있으면 ) _search.visit( topology.toIndex( next ), index );
     *     }
     * @endcode
     */
    class GridSearchScratch
    {
    public:
        /** @brief 새 탐색을 시작합니다. 표시와 큐를 비우고 @p cellCount 셀을 담을 수 있게 합니다. */
        void begin( int32 cellCount )
        {
            const size_t count = static_cast<size_t>( cellCount > 0 ? cellCount : 0 );
            if ( _listGeneration.size() < count )
            {
                _listGeneration.resize( count, 0u );
                _listParent.resize( count, constant::invalid_index::kInt32 );
            }
            ++_generation;
            if ( _generation == 0u )
            {
                // 세대가 한 바퀴 돌았으므로, 옛 표시가 새 세대와 겹치지 않게 지운다.
                for ( uint32& cellGeneration : _listGeneration )
                {
                    cellGeneration = 0u;
                }
                _generation = 1u;
            }
            _listQueue.clear();
            _head = 0;
        }

        /** @brief 처음 보는 셀이면 표시와 부모를 적고 큐에 넣은 뒤 true 를 반환합니다. 이미 봤으면 false 입니다. */
        bool visit( int32 index, int32 parentIndex )
        {
            uint32& cellGeneration = _listGeneration[static_cast<size_t>( index )];
            if ( cellGeneration == _generation )
                return false;
            cellGeneration                            = _generation;
            _listParent[static_cast<size_t>( index )] = parentIndex;
            _listQueue.push_back( index );
            return true;
        }

        bool isVisited( int32 index ) const { return _listGeneration[static_cast<size_t>( index )] == _generation; }
        /** @brief 이번 탐색에서 @p index 를 연 셀을 반환합니다. 시작 셀은 -1 입니다. 보지 않은 셀을 넘기면 안 됩니다. */
        int32 getParent( int32 index ) const { return _listParent[static_cast<size_t>( index )]; }
        bool  hasNext() const { return _head < _listQueue.size(); }
        int32 popNext() { return _listQueue[_head++]; }
        /** @brief 이번 탐색에서 본 셀을 본 순서대로 반환합니다. */
        const vector<int32>& getVisitOrder() const { return _listQueue; }

    private:
        vector<uint32> _listGeneration; ///< 셀마다 마지막으로 본 세대
        vector<int32>  _listParent;     ///< 셀마다 연 셀(이번 세대일 때만 뜻이 있다)
        vector<int32>  _listQueue;      ///< 본 순서. `_head` 앞은 이미 꺼냈다
        size_t         _head{ 0 };
        uint32         _generation{ 0u };
    };

    /**
     * @struct GridOpenEntry
     * @brief 열린 목록 항목입니다. 비용이 작은 것이 위에 오는 최소 힙으로 쓴다(`std::push_heap` · `std::pop_heap` 에 `isWorse` 를 넘긴다).
     * @tparam TCost 비용 형식(경로 찾기와 흐름장은 float32, 이동 범위는 int32)
     */
    template <typename TCost>
    struct GridOpenEntry
    {
        TCost _cost;
        int32 _index;

        /** @brief @p lhs 가 @p rhs 보다 비싸면 true 입니다(최소 힙 비교자). */
        static bool isWorse( const GridOpenEntry& lhs, const GridOpenEntry& rhs ) { return lhs._cost > rhs._cost; }
    };
} // namespace sw
