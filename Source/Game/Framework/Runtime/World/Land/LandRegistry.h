/**
 * @file LandRegistry.h
 * @brief 공유 땅을 정의합니다.
 * @details 셀마다 그 셀을 쓰는 키트(주인)와 지나갈 수 있는지를 보관한다. 땅에 무언가 놓는 키트는 놓기 전에 차지하고(`claimRect`), 치우면 반납한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct AbsolutePosition;
    class Archive;

    /** @brief 차지한 셀을 다른 키트의 길찾기가 지나갈 수 있는지입니다. */
    ENUM()
    enum class LandTraversal : uint8
    {
        Walkable = 0, ///< 밭 · 집 바닥처럼 남도 걸어 지나간다
        Blocking,     ///< 건물 · 놀이기구처럼 남의 길찾기가 피한다
    };

    /**
     * @class LandRegistry
     * @brief 월드 XZ 평면의 셀 테이블입니다. 원점과 셀 크기를 가지며 `NavGrid` 와 같은 구조이고, 주인 0 은 빈 땅입니다.
     * @details "(x, y) 에 무엇이 있나"의 원본은 키트마다의 격자(밭 셀, 마을 오브젝트, 도시 셀)이고, 이 테이블은 "누가 그 셀을 쓰는가"만 보관한다.
     *          언리얼 World Partition 의 셀 소유와 내비 변경 알림에 해당한다.
     *          둘 이상의 격자 키트를 한 맵에 겹칠 때 남의 셀에 놓지 못하게 한다.
     *          - 주인 번호는 등록 순서이지만 상태 바이트에는 이름으로 싣는다. 다른 실행에서 등록 순서가 달라도 맞게 하려는 것이다.
     *          - 얻기는 사각 전체가 비었거나 내 것일 때만 된다. 반쯤 얻는 일은 없다.
     *          - 막힌 셀(`LandTraversal::Blocking`)은 다른 키트의 길찾기가 피한다. `getRevision` 이 바뀌면 다시 읽어야 한다.
     */
    class SW_GAME_API LandRegistry
    {
    public:
        static constexpr StateFormatDesc kStateFormat{ "LAND" };
        static constexpr uint16          kNoOwner = 0;
        /**
         * @brief 등록할 수 있는 주인 수의 상한입니다. 주인은 땅을 나눠 쓰는 키트라 한 자리 수다.
         * @details 세이브의 주인 수는 바이트 길이만 묶어서, 상한이 없으면 번호(uint16)가 0 · 앞 번호로 돌아 남의 칸을 쥐고, 이름 찾기(앞에서부터)가 개수의 제곱으로 분다.
         */
        static constexpr uint16 kMaxOwnerCount = 1024;

        LandRegistry();

        /** @brief 땅을 초기화합니다. 모든 셀이 빈 땅이 되고 주인 등록도 비웁니다. 셀 크기는 0 보다 커야 합니다(전제 조건이며 맞추지 않습니다. 판 상태는 `GameStateDesc::_landCellSize` 의 `Min` 으로 받을 때 거절합니다). */
        void initialize( int32 width, int32 height, float32 cellSize, const AbsolutePosition& origin );
        /** @brief 주인(키트) 하나를 등록하고 번호를 줍니다. 같은 이름이면 같은 번호이며, 빈 이름이거나 땅이 안 열렸거나 이미 `kMaxOwnerCount` 명이면 `kNoOwner` 입니다. */
        uint16 registerOwner( const hashed_string& ownerName );

        /** @brief 사각(양 끝 포함)을 모두 차지합니다. 밖이거나 다른 주인의 셀이 하나라도 있으면 아무것도 바꾸지 않고 false 입니다. 내 셀은 막힘만 새로 씁니다. */
        [[nodiscard]] bool claimRect( uint16 owner, int32 minX, int32 minY, int32 maxX, int32 maxY, LandTraversal claim );
        /** @brief 내 셀만 반납합니다. 다른 주인의 셀과 빈 셀은 그대로 두고, 밖은 잘라 냅니다. */
        void releaseRect( uint16 owner, int32 minX, int32 minY, int32 maxX, int32 maxY );
        /** @brief 월드 사각(가운데와 크기, XZ)을 덮는 셀을 차지합니다. 셀 격자가 없는 키트(공원 놀이기구)가 씁니다. */
        [[nodiscard]] bool claimWorldRect( uint16 owner, const AbsolutePosition& center, const float3& size, LandTraversal claim );
        /** @brief 월드 사각(가운데와 크기, XZ)을 덮는 내 셀을 반납합니다. */
        void releaseWorldRect( uint16 owner, const AbsolutePosition& center, const float3& size );

        bool   isInitialized() const { return _topology.getCellCount() > 0; }
        bool   isInside( int32 x, int32 y ) const { return _topology.isInside( x, y ); }
        uint16 getOwner( int32 x, int32 y ) const;
        /** @brief 셀 주인의 이름을 반환합니다. 빈 땅이거나 밖이면 빈 이름입니다. */
        hashed_string getOwnerName( int32 x, int32 y ) const;
        /** @brief @p owner 가 쓸 수 있는 셀이면 true 입니다. 빈 땅이거나 내 것이어야 하며, 밖이면 false 입니다. */
        bool isUsableBy( uint16 owner, int32 x, int32 y ) const;
        /** @brief 다른 주인이 막아 둔 셀이면 true 입니다. @p owner 의 셀은 막힘이 아니며, 밖이면 false 입니다. */
        bool                isBlockedFor( uint16 owner, int32 x, int32 y ) const;
        int2                computeCell( const AbsolutePosition& position ) const;
        uint32              getRevision() const { return _revision; }
        const GridTopology& getTopology() const { return _topology; }
        float32             getCellSize() const { return _cellSize; }

        /**
         * @brief 크기, 주인 이름 목록, 셀마다 (주인 번호, 막힘)을 씁니다.
         *        `writeState` 의 바이트로 상태를 바꿉니다. 저장된 이름은 지금 번호로 다시 매기며(없는 이름은 새로 등록), 크기가 지금과 다르거나 바이트가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        static constexpr uint32 kCellStateMinBytes = 3; ///< 셀 하나의 상태 바이트 — 주인(2) + 막음(1)
        /** @brief 한 셀입니다. 주인 번호와 막힘을 담습니다. */
        struct Cell
        {
            uint16 _owner{ kNoOwner };
            uint8  _bBlocking{ SW_FALSE };
        };

        /** @brief 월드 사각을 셀 사각(양 끝 포함)으로 바꿉니다. */
        void computeWorldRect( const AbsolutePosition& center, const float3& size, int2& outMin, int2& outMax ) const;

    private:
        vector<Cell>          _listCell;
        vector<hashed_string> _listOwnerName; ///< 인덱스 (번호 - 1) 에 둔 이름
        GridTopology          _topology;
        float3                _origin; ///< 절대 자리 — 월드 원점을 옮겨도 땅은 제자리다(시뮬레이션 · 세이브와 같은 공간)
        float32               _cellSize;
        uint32                _revision;
    };

    /**
     * @struct LandBinding
     * @brief 키트 하나가 빌린 땅입니다. 땅, 키트 셀 (0, 0) 이 놓인 땅 셀, 주인 번호를 담습니다.
     * @details 키트 셀 좌표로 차지하고 반납한다. 땅 셀은 원점에 키트 셀을 더한 값이다.
     *          바인딩하지 않았으면(`_pLand` 가 nullptr) 키트는 단독으로 동작한다. 차지는 늘 성공하고 막힌 셀은 없다.
     *          키트를 지울 때 땅을 놓지 않는다. 키트 값은 옮겨지고 복원되기 때문이며, 땅을 놓는 것은 키트의 명시적인 치우기와 `unbind…` 뿐이다.
     */
    struct LandBinding
    {
        LandRegistry* _pLand{ nullptr };
        int2          _origin{};
        uint16        _owner{ LandRegistry::kNoOwner };

        /** @brief 땅에 바인딩합니다. 이미 차지한 셀은 그대로 둡니다. 주인 이름은 키트 이름입니다(단독으로 돌 키트는 부르지 않는다). */
        void link( LandRegistry& land, const int2& origin, const hashed_string& ownerName )
        {
            _pLand  = &land;
            _origin = origin;
            _owner  = land.registerOwner( ownerName );
        }
        bool isBound() const { return _pLand != nullptr && _owner != LandRegistry::kNoOwner; }
        /** @brief 키트 셀 사각(양 끝 포함)을 차지합니다. 바인딩하지 않았으면 true 입니다. */
        [[nodiscard]] bool claimRect( int32 minX, int32 minY, int32 maxX, int32 maxY, LandTraversal claim ) const
        {
            return isBound() == false || _pLand->claimRect( _owner, _origin._x + minX, _origin._y + minY, _origin._x + maxX, _origin._y + maxY, claim );
        }
        /**
         * @brief @p land 에 바인딩하면서 키트 격자 전체(@p width x @p depth)를 차지합니다.
         * @return 그 위치에 남의 셀이 있으면 false 이고 이 바인딩은 바뀌지 않습니다(키트는 단독으로 동작한다).
         */
        [[nodiscard]] bool tryClaimAll( LandRegistry& land, const int2& origin, const hashed_string& ownerName, int32 width, int32 depth, LandTraversal claim )
        {
            LandBinding binding;
            binding.link( land, origin, ownerName );
            const bool bHasCells = width > 0 && depth > 0;
            if ( bHasCells && binding.claimRect( 0, 0, width - 1, depth - 1, claim ) == false )
                return false;
            *this = binding;
            return true;
        }
        void releaseRect( int32 minX, int32 minY, int32 maxX, int32 maxY ) const
        {
            if ( isBound() )
                _pLand->releaseRect( _owner, _origin._x + minX, _origin._y + minY, _origin._x + maxX, _origin._y + maxY );
        }
        /** @brief 키트 셀을 이 키트가 쓸 수 있으면 true 입니다. 빈 땅이거나 내 것이어야 하며, 바인딩하지 않았으면 true 입니다. */
        bool isUsable( int32 x, int32 y ) const { return isBound() == false || _pLand->isUsableBy( _owner, _origin._x + x, _origin._y + y ); }
        /** @brief 키트 셀을 다른 키트가 막아 두었으면 true 입니다. 바인딩하지 않았으면 false 입니다. */
        bool   isBlocked( int32 x, int32 y ) const { return isBound() && _pLand->isBlockedFor( _owner, _origin._x + x, _origin._y + y ); }
        uint32 getRevision() const { return _pLand != nullptr ? _pLand->getRevision() : 0u; }
    };
} // namespace sw
