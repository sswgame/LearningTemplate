/**
 * @file GridTopology.h
 * @brief 2D 셀 격자의 모양(셀 번호, 경계, 이웃 순서)과, 너비 우선 탐색과 표시에 쓰는 재사용 스크래치, A* · 다익스트라의 열린 목록 항목(`GridOpenEntry`)을 정의합니다.
 * @details 크기의 상태 코덱은 `GridTopology::serializeState`(형식 인자로 받는다 — Core 는 Engine 을 모른다)이고, 저장된 크기로 셀을 옮기는 일은 Engine 의 `GridTopologyIO.h` 가 맡는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

namespace sw
{
    /**
     * @struct GridTopology
     * @brief 너비 × 높이 셀 격자의 셀 번호(`y × 너비 + x`), 경계, 이웃 순서를 담습니다.
     * @details 이웃 순서는 하나로 고정이다. 앞 네 개가 직교(+x, -x, +y, -y)이고, 뒤 네 개가 대각선(+x+y, +x-y, -x+y, -x-y)이다.
     *          탐색 결과(경로, 흐름장, 번짐 알림 순서)가 이 순서에 매이므로, 바꾸면 결정적 시뮬레이션의 결과가 바뀐다.
     *          내비, 장치, 키트, 엔진 타일맵 · 표면 변형이 같은 표를 쓴다.
     *          셀 격자를 든 클래스는 `_width` 와 `_height` 를 따로 두지 않고 이것 하나를 멤버로 들며, `y × 너비 + x` 를 손으로 적지 않는다.
     *          `toIndex` 는 격자 밖 좌표를 단언으로 막는다. x 가 너비를 넘으면 다음 행의 셀이 되어 배열 범위 검사로는 잡히지 않는다.
     *          밖일 수 있는 좌표 · 번호는 `findIndex` · `findOffset` · `findCell` 이 없음으로 돌려준다(`isInside` 와 `toIndex` 를 따로 부르지 않는다).
     * @note 셀 번호는 int32 이다. 셀 수(너비 × 높이)가 int32 를 넘는 격자는 생성자가 단언으로 막는다(넘치면 `getCellCount` 가 음수가 된다).
     */
    struct GridTopology
    {
        static constexpr int32 kOrthogonalCount = 4;
        static constexpr int32 kNeighborCount   = 8;
        static constexpr int2  kArrOffset[kNeighborCount]{
            int2{ 1,  0},
            int2{-1,  0},
            int2{ 0,  1},
            int2{ 0, -1},
            int2{ 1,  1},
            int2{ 1, -1},
            int2{-1,  1},
            int2{-1, -1}
        };

        int32 _width{ 0 };
        int32 _height{ 0 };

        constexpr GridTopology() = default;
        constexpr GridTopology( int32 width, int32 height )
            : _width{ width > 0 ? width : 0 }
            , _height{ height > 0 ? height : 0 }
        {
            SW_ASSERT( isValidSize( _width, _height ) );
        }

        /** @brief 음수가 아니고 셀 수가 int32 를 넘지 않는 크기이면 true 입니다. 바깥에서 받은 크기(데이터 · 저장 · 호출 인자)는 생성자 앞에서 이것으로 거절한다. */
        static constexpr bool isValidSize( int32 width, int32 height )
        {
            return 0 <= width && 0 <= height && static_cast<int64>( width ) * static_cast<int64>( height ) <= static_cast<int64>( MathUtil::kMaxInt32 );
        }

        /** @brief 셀 좌표가 닿는 끝(±2^30)입니다. int32 끝보다 안쪽이라 좌표 범위를 도는 `++x` 가 넘치지 않는다. */
        static constexpr int32 kMaxCoordinate = 1 << 30;

        /**
         * @brief 셀 단위 위치(월드 거리 ÷ 셀 크기)를 내림한 셀 좌표입니다. ±`kMaxCoordinate` 에서 멈추고 NaN 은 아래 끝으로 간다.
         * @details 범위 밖 float → int32 변환은 정의되지 않은 동작이라, 월드 위치에서 셀을 셀 때는 캐스트를 손으로 적지 않고 이것을 부른다.
         */
        static int32 floorToCoordinate( float32 cellUnits ) { return MathUtil::floorToIntClamped( cellUnits, -kMaxCoordinate, kMaxCoordinate ); }

        /** @brief @p cell 의 @p direction 번째 이웃을 반환합니다. 경계는 보지 않습니다. */
        static constexpr int2 getNeighbor( const int2& cell, int32 direction )
        {
            SW_CHECK_INDEX( direction, kNeighborCount );
            const uint32 safeDirection = static_cast<uint32>( direction ) % kNeighborCount; // 배포에서 단언이 사라져도 표 밖을 읽지 않는다
            return int2{ cell._x + kArrOffset[safeDirection]._x, cell._y + kArrOffset[safeDirection]._y };
        }

        constexpr bool isInside( int32 x, int32 y ) const { return 0 <= x && x < _width && 0 <= y && y < _height; }
        constexpr bool isInside( const int2& cell ) const { return isInside( cell._x, cell._y ); }
        /** @brief @p origin(왼쪽 아래)에서 @p size 셀 사각형(발자국)이 모두 격자 안이면 true 입니다. 크기는 1 이상을 넘겨야 합니다. */
        constexpr bool isRectInside( const int2& origin, const int2& size ) const
        {
            // 뺄셈으로 견준다. `origin + size` 는 바깥에서 받은 큰 좌표에서 int32 가 넘친다(원점이 0 이상이라 `_width - origin` 은 넘치지 않는다).
            return 0 <= origin._x && 0 <= origin._y && size._x <= _width - origin._x && size._y <= _height - origin._y;
        }
        /** @brief 두 셀의 맨해튼 거리(가로 칸 수 + 세로 칸 수)입니다. 직교 이동만 하는 격자의 걸음 수다. */
        static int32 getManhattanDistance( const int2& from, const int2& to )
        {
            return MathUtil::abs( from._x - to._x ) + MathUtil::abs( from._y - to._y );
        }
        /** @brief @p origin(왼쪽 아래)에서 @p size 셀 사각형(발자국)의 셀마다 행 순서로 @p visit( x, y ) 를 부릅니다. 경계는 보지 않습니다. */
        template <typename TVisit>
        static void forEachCellInRect( const int2& origin, const int2& size, TVisit&& visit )
        {
            for ( int32 y = origin._y; y < origin._y + size._y; ++y )
            {
                for ( int32 x = origin._x; x < origin._x + size._x; ++x )
                {
                    visit( x, y );
                }
            }
        }
        /** @brief 사각형의 모든 셀에서 @p predicate( x, y ) 가 참이면 true 입니다. 거짓인 셀을 만나면 거기서 멈춥니다. 경계는 보지 않습니다. */
        template <typename TPredicate>
        [[nodiscard]] static bool isEveryCellInRect( const int2& origin, const int2& size, TPredicate&& predicate )
        {
            for ( int32 y = origin._y; y < origin._y + size._y; ++y )
            {
                for ( int32 x = origin._x; x < origin._x + size._x; ++x )
                {
                    if ( predicate( x, y ) == false )
                        return false;
                }
            }
            return true;
        }
        /**
         * @brief (@p x, @p y) 의 셀 번호입니다. 격자 안 좌표여야 한다(격자를 도는 반복, 이미 격자 안으로 본 셀). 밖이면 단언한다.
         * @details 밖일 수 있는 좌표(입력 · 이웃 · 저장)는 `findIndex` 로 묻는다. 배포에서는 단언이 사라지므로 밖 좌표가 다른 셀이나 배열 밖을 가리킨다(`vector::operator[]` 와 같은 약속).
         */
        constexpr int32 toIndex( int32 x, int32 y ) const
        {
            SW_ASSERT( isInside( x, y ) );
            return y * _width + x;
        }
        constexpr int32 toIndex( const int2& cell ) const { return toIndex( cell._x, cell._y ); }
        /** @brief `toIndex` 를 배열 첨자로 반환합니다. */
        constexpr size_t toOffset( int32 x, int32 y ) const { return static_cast<size_t>( toIndex( x, y ) ); }
        /** @brief (@p x, @p y) 의 셀 번호입니다. 격자 밖이면 없음입니다. */
        optional<int32> findIndex( int32 x, int32 y ) const
        {
            if ( isInside( x, y ) == false )
                return nullopt;
            return toIndex( x, y );
        }
        optional<int32> findIndex( const int2& cell ) const { return findIndex( cell._x, cell._y ); }
        /** @brief `findIndex` 를 배열 첨자로 반환합니다. */
        optional<size_t> findOffset( int32 x, int32 y ) const
        {
            if ( isInside( x, y ) == false )
                return nullopt;
            return toOffset( x, y );
        }
        optional<size_t> findOffset( const int2& cell ) const { return findOffset( cell._x, cell._y ); }
        /** @brief 셀 번호 @p index 의 좌표입니다. 격자 안 번호여야 한다(셀 배열을 도는 반복, 탐색이 꺼낸 번호). 밖이면 단언한다. */
        constexpr int2 toCell( int32 index ) const
        {
            SW_ASSERT( 0 <= index && index < getCellCount() ); // 셀이 하나라도 있으면 너비가 0 보다 커서 아래 나눗셈이 0 으로 나누지 않는다
            return int2{ index % _width, index / _width };
        }
        constexpr int32 getCellCount() const { return _width * _height; }

        /**
         * @brief 상태 코덱입니다. 너비 · 높이 두 칸(int32)을 놓는다(`GridTopologyIO::serializeSize` 와 같은 바이트). 음수와 셀 수가 int32 를 넘는 크기는 거절한다(생성자의 단언까지 가지 않게).
         * @details Core 는 StateIO 아래 층이라 형식 인자로 받는다(`StateIO::findStateValue` 가 `serializeState` 로 찾는다 — `IDAllocator` 와 같다).
         *          크기에 맞춰 셀을 다시 세우는 일은 격자를 든 쪽의 몫이다. 격자를 상태 칸으로 든 쪽은 읽은 뒤 처리(`SW_SERIALIZE_POST_READ`)나 손 본문에서 셀을 맞춘다.
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            int32 width  = _width;
            int32 height = _height;
            io.value( width );
            io.value( height );
            if ( io.isReading() && io.validate( isValidSize( width, height ) ) )
            {
                _width  = width;
                _height = height;
            }
        }
    };

    /**
     * @class GridSearchScratch
     * @brief 셀 번호 위의 너비 우선 탐색과 "한 번만" 표시에 쓰는 스크래치입니다. 호출마다 W × H 를 새로 잡거나 지우지 않습니다.
     * @details `begin` 은 세대 번호만 올려서 지난 표시를 한 번에 무효로 만든다. 용량이 모자랄 때만 늘리고, 세대가 한 바퀴 돌면 그때 한 번 지운다.
     *          큐는 머리 위치가 앞으로만 가는 배열이라 꺼낸 셀도 남는다. `getVisitOrder` 가 방문 순서를 그대로 돌려준다.
     * @code
     *     _search.begin( topology.getCellCount() );
     *     _search.visit( topology.toIndex( start ), constant::InvalidIndex::kInt32 );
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
                _listParent.resize( count, constant::InvalidIndex::kInt32 );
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
     * @brief 열린 목록 항목입니다. 목록은 비용이 작은 것이 맨 앞에 오는 최소 힙이고, `push` · `pop` 으로만 넣고 꺼냅니다.
     * @details 힙 계산은 원시 포인터로 돈다 — 검사 구성의 `vector` 반복자는 역참조마다 세대를 견주는데, 힙은 넣고 꺼낼 때마다 로그 단계만큼 역참조한다.
     * @tparam TCost 비용 형식(경로 찾기와 흐름장은 float32, 이동 범위는 int32)
     */
    template <typename TCost>
    struct GridOpenEntry
    {
        TCost _cost;
        int32 _index;

        /** @brief 셀 @p index 를 비용 @p cost 로 열린 목록에 넣습니다. */
        static void push( vector<GridOpenEntry>& inoutListOpen, TCost cost, int32 index )
        {
            inoutListOpen.push_back( GridOpenEntry{ cost, index } );
            GridOpenEntry* const pFirst = inoutListOpen.data();
            std::push_heap( pFirst, pFirst + inoutListOpen.size(), &isWorse );
        }
        /** @brief 가장 싼 항목을 꺼냅니다. 빈 목록을 넘기면 안 됩니다. */
        [[nodiscard]] static GridOpenEntry pop( vector<GridOpenEntry>& inoutListOpen )
        {
            GridOpenEntry* const pFirst = inoutListOpen.data();
            std::pop_heap( pFirst, pFirst + inoutListOpen.size(), &isWorse );
            const GridOpenEntry best = inoutListOpen.back();
            inoutListOpen.pop_back();
            return best;
        }

    private:
        /** @brief @p lhs 가 @p rhs 보다 비싸면 true 입니다(최소 힙 비교자). */
        static bool isWorse( const GridOpenEntry& lhs, const GridOpenEntry& rhs ) { return lhs._cost > rhs._cost; }
    };
} // namespace sw
