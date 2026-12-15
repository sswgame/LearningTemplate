#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB2D.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @brief 많은 2D/2.5D 객체를 위한 O(1) 공간 분할 해시 그리드입니다.
     */
    class SW_API SpatialHashGrid2D
    {
    public:
        static constexpr uint32 kCellKeyShift = 32;

        /**
         * @brief 핸들 하나를 그리드에 흩뿌릴 수 있는 최대 셀 수입니다.
         * @details 셀 범위는 입력 좌표에서 나옵니다. 큰 AABB 하나가 수천만 개의 셀을 요구할 수
         *          있고, 이 모듈이 스스로 제공하는 `AABB2D::infinite()` 가 바로 그런 값입니다. 상한을
         *          넘는 핸들은 셀에 흩뿌리는 대신 목록 하나에 모아 두고, 그리드를 보는 질의가 그
         *          목록을 항상 함께 봅니다. 그런 핸들은 수가 적고 어차피 거의 모든 질의에 걸리므로
         *          셀에 흩어 두는 것이 이득이 되지 않습니다.
         * @note 옛 겹침 월드의 바디 셀 상한과 값이 같았지만 다른 질문입니다(그쪽은 물리 바디,
         *       이쪽은 범용 질의 색인). 한쪽 사정으로 값을 바꿀 수 있어야 하므로 별칭을 두지 않습니다.
         */
        static constexpr int64 kMaxHandleCellCount = 1024;

        /**
         * @brief 질의 하나가 훑을 수 있는 최대 셀 수입니다.
         * @details 넘으면 셀을 도는 대신 등록된 핸들 전부를 훑습니다. 셀 수가 핸들 수보다 많아지는
         *          순간부터 그리드를 도는 것은 순수한 손해입니다. `queryRay` 도 걸음 수가 이 상한에 닿으면 전부 훑기로 바꿉니다.
         */
        static constexpr int64 kMaxQueryCellCount = 4096;

        /** @brief 기본 공간 분할 셀 크기입니다(이 형식만 쓰는 기본값이라 형식 안에 둔다). */
        static constexpr float32 kDefaultCellSize = 64.0f;

        explicit SpatialHashGrid2D( float32 cellSize = kDefaultCellSize );
        ~SpatialHashGrid2D()                                         = default;
        SpatialHashGrid2D( const SpatialHashGrid2D& )                = default;
        SpatialHashGrid2D& operator=( const SpatialHashGrid2D& )     = default;
        SpatialHashGrid2D( SpatialHashGrid2D&& ) noexcept            = default;
        SpatialHashGrid2D& operator=( SpatialHashGrid2D&& ) noexcept = default;

        void insert( SlotHandle handle, float32 minX, float32 minY, float32 maxX, float32 maxY );
        /**
         * @brief 핸들의 경계를 바꿉니다. 없던 핸들이면 넣습니다.
         * @details 새 경계가 덮는 셀 범위가 지금과 같으면 셀 목록의 자리는 그대로 두고 경계와 칸 안 사본만 바꿉니다(옛 겹침 월드의 상자 갱신과 같은
         *          지름길) — 틱마다 조금씩 움직이는 점 씬 오브젝트는 거의 늘 이 길입니다. 좁힘 판정은 언제나 새 경계로 합니다.
         */
        void update( SlotHandle handle, float32 minX, float32 minY, float32 maxX, float32 maxY );
        void remove( SlotHandle handle );
        void clear();

        void queryAABB( float32 minX, float32 minY, float32 maxX, float32 maxY, vector<SlotHandle>& outListHandle ) const;
        /**
         * @brief 상자에 걸친 핸들마다 @p func( SlotHandle ) 를 부릅니다(min ≤ max). 차례는 정해져 있지 않고 같은 핸들이 여러 번 올 수 있습니다.
         * @details `queryAABB` 의 좁힘까지만 한다 — 결과를 자기 버퍼(`small_vector` 등)에 모아 정렬 · 유일화하는 쪽이 쓴다. 읽기만 하므로 여러 스레드가 함께 불러도 된다.
         */
        template <typename Func>
        void visitAABB( const AABB2D& bounds, Func&& func ) const
        {
            forEachCandidateHandle( CellRange::fromBounds( bounds._min._x, bounds._min._y, bounds._max._x, bounds._max._y, _cellSize ), [&bounds, &func]( SlotHandle handle, const AABB2D& handleBounds )
            {
                if ( bounds.intersects( handleBounds ) )
                    func( handle );
            } );
        }
        void queryCircle( float32 centerX, float32 centerY, float32 radius, vector<SlotHandle>& outListHandle ) const;
        void queryRay( float32 startX, float32 startY, float32 dirX, float32 dirY, float32 maxDist, vector<SlotHandle>& outListHandle ) const;

        float32 getCellSize() const { return _cellSize; }
        size_t  getHandleCount() const { return _mapHandleBound.size(); }
        size_t  getActiveBucketCount() const { return _mapBucket.size(); }

    private:
        /**
         * @struct CellEntry
         * @brief 칸 목록 · 넘친 목록의 원소입니다. 경계 사본을 함께 들어 후보마다 `_mapHandleBound` 를 다시 찾지 않는다.
         * @details 사본은 경계를 바꾸는 모든 길(`insert` · `update` 의 같은 범위 지름길)이 함께 고친다.
         */
        struct CellEntry
        {
            SlotHandle _handle{};
            AABB2D     _bounds{};
        };

        /**
         * @struct CellRange
         * @brief 경계 상자 하나가 덮는 셀 범위입니다. 삽입 · 제거 · 질의가 같은 집합을 보게 하는 자리입니다.
         * @details 삽입 · 제거 · `queryAABB` · `queryCircle` 이 이 계산 하나를 씁니다.
         *          삽입이 덜 훑으면 그 핸들을 질의가 찾지 못하고, 제거가 덜 훑으면 죽은 핸들이 셀에
         *          남아 표가 끝없이 자랍니다. 둘 다 그 자리에서 터지지 않습니다.
         */
        struct CellRange
        {
            int32 _minX{ 0 };
            int32 _minY{ 0 };
            int32 _maxX{ -1 }; /**< 기본값은 비어 있는 범위입니다(max < min). */
            int32 _maxY{ -1 };

            /** @brief 경계 상자가 덮는 셀 범위입니다. 뒤집힌 상자도 정규화해서 받습니다. */
            static CellRange fromBounds( float32 minX, float32 minY, float32 maxX, float32 maxY, float32 cellSize );

            bool operator==( const CellRange& other ) const noexcept
            {
                return _minX == other._minX && _maxX == other._maxX && _minY == other._minY && _maxY == other._maxY;
            }

            /** @brief 이 범위가 덮는 셀 수입니다. 비어 있으면 0 입니다. */
            int64 getCellCount() const noexcept;

            /** @brief 범위의 셀마다 콜백을 부릅니다. 비어 있으면 한 번도 부르지 않습니다. */
            template <typename Func>
            void forEachCell( Func&& func ) const
            {
                // int64 로 돈다. 셀 번호가 int32 끝이면 `++` 가 넘쳐 끝나지 않았다(옛 겹침 월드의 셀 범위와 같은 이유).
                for ( int64 cellY = _minY; cellY <= _maxY; ++cellY )
                {
                    for ( int64 cellX = _minX; cellX <= _maxX; ++cellX )
                    {
                        func( static_cast<int32>( cellX ), static_cast<int32>( cellY ) );
                    }
                }
            }
        };

        /** @brief 셀을 훑기보다 등록된 핸들 전부를 도는 편이 나은지 반환합니다. 범위가 비었거나 너무 넓으면 true 입니다. */
        bool shouldScanAllHandles( const CellRange& range ) const;

        /** @brief 범위 @p range 의 칸(넘친 핸들이면 넘친 목록)에 든 @p handle 의 경계 사본을 @p bounds 로 바꿉니다. 덮는 칸이 그대로인 `update` 가 부른다. */
        void refreshCellCopies( SlotHandle handle, const CellRange& range, const AABB2D& bounds );

        /**
         * @brief 범위에 걸린 후보마다 @p func( SlotHandle, const AABB2D& ) 를 부릅니다. 중복은 걸러지지 않습니다.
         * @details 세 질의가 함께 쓰는 자리입니다. "어디를 보는가" 는 여기 하나에만 적혀 있고, 각 질의는
         *          "무엇을 남기는가"(좁은 판정)만 스스로 합니다. 결과의 중복은 부르는 쪽이 마지막에
         *          정렬 · 유일화로 지웁니다.
         */
        template <typename Func>
        void forEachCandidateHandle( const CellRange& range, Func&& func ) const
        {
            if ( shouldScanAllHandles( range ) )
            {
                // 전부 도는 길에는 넘친 핸들도 이미 들어 있다(`_mapHandleBound` 는 모두를 든다).
                for ( const auto& pair : _mapHandleBound )
                {
                    func( pair.first, pair.second );
                }
                return;
            }

            // 그리드에 흩뿌리기에는 너무 큰 핸들은 어느 셀에도 없다. 항상 함께 본다.
            for ( const CellEntry& entry : _listOversizedHandle )
            {
                func( entry._handle, entry._bounds );
            }

            range.forEachCell( [this, &func]( int32 cellX, int32 cellY )
            {
                const auto bucketIt = _mapBucket.find( getCellKey( cellX, cellY ) );
                if ( bucketIt == _mapBucket.end() )
                    return;
                for ( const CellEntry& entry : bucketIt->second )
                {
                    func( entry._handle, entry._bounds );
                }
            } );
        }

        uint64 getCellKey( int32 cellX, int32 cellY ) const
        {
            return ( static_cast<uint64>( static_cast<uint32>( cellX ) ) << kCellKeyShift ) |
                   ( static_cast<uint64>( static_cast<uint32>( cellY ) ) );
        }

    private:
        float32                                  _cellSize;
        unordered_map<uint64, vector<CellEntry>> _mapBucket;
        unordered_map<SlotHandle, AABB2D>        _mapHandleBound;
        /** @brief 그리드에 흩뿌리기에는 너무 큰 핸들들입니다. 그리드를 보는 질의가 항상 함께 봅니다. */
        vector<CellEntry> _listOversizedHandle;
    };
} // namespace sw
