/**
 * @file AABB.h
 * @brief 축 정렬 경계 상자(3 차원 `AABB` · 2 차원 `AABB2D`)입니다. 물리 · 공간 분할 · 렌더 · 내비가 함께 쓰는 수학 타입입니다.
 * @details 충돌 레이어를 고려한 겹침 질의(`CollisionLayers::isOverlapping`)는 물리 쪽 `CollisionLayers.h` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

namespace sw
{
    /** @brief 헤더 전용 POD 입니다. SW_API 라 Engine.dll 이 인라인 메서드를 내보내고, 다른 모듈에서 인라인되지 않은 호출은 그것으로 링크된다. */
    struct SW_API AABB
    {
        float3 _min{ 0.0f, 0.0f, 0.0f };
        float3 _max{ 0.0f, 0.0f, 0.0f };

        static constexpr AABB empty() noexcept
        {
            return AABB{
                float3{MathUtil::kMaxFloat, MathUtil::kMaxFloat, MathUtil::kMaxFloat},
                float3{MathUtil::kMinFloat, MathUtil::kMinFloat, MathUtil::kMinFloat}
            };
        }

        static constexpr AABB infinite() noexcept
        {
            return AABB{
                float3{MathUtil::kMinFloat, MathUtil::kMinFloat, MathUtil::kMinFloat},
                float3{MathUtil::kMaxFloat, MathUtil::kMaxFloat, MathUtil::kMaxFloat}
            };
        }

        /** @brief 중심 @p center 에서 축마다 @p halfSize 만큼 뻗은 상자입니다(언리얼 `FBox::BuildAABB`). 볼륨 · 프로브처럼 전체 길이를 든 쪽은 반을 넘긴다. */
        static AABB fromCenterHalfSize( const float3& center, const float3& halfSize ) noexcept { return AABB{ center - halfSize, center + halfSize }; }
        /** @brief 점 목록(float3 범위)을 덮는 상자입니다. 목록이 비면 `empty()`(무효)다(언리얼 `FBox( const TArray<FVector>& )`). */
        template <typename TPointRange>
        static AABB fromPoints( const TPointRange& listPoint ) noexcept
        {
            AABB bounds = empty();
            for ( const float3& point : listPoint )
            {
                bounds = bounds.unionWith( point );
            }
            return bounds;
        }

        /** @brief min≤max 이면 유효합니다. */
        bool isValid() const noexcept { return _min._x <= _max._x && _min._y <= _max._y && _min._z <= _max._z; }
        /**
         * @brief 이 상자(로컬)를 행렬(행 벡터, `로컬 × 월드`)로 옮긴 것을 덮는 축 정렬 상자입니다.
         * @details 축마다 회전 · 스케일 성분의 절댓값으로 반 크기를 모은다(언리얼 `FBox::TransformBy`). 모서리 여덟 개를 옮기는 것과 같은 결과다.
         *          빈 상자(`empty()`)는 그대로 돌려준다 — 반 크기가 −무한대라 행렬의 0 성분과 곱하면 NaN 상자가 됐다.
         */
        AABB transformedBy( const float4x4& m ) const noexcept
        {
            if ( isValid() == false )
                return *this;
            const float3 center = float3::transform( float3{ ( _min._x + _max._x ) * 0.5f, ( _min._y + _max._y ) * 0.5f, ( _min._z + _max._z ) * 0.5f }, m );
            const float3 half{ ( _max._x - _min._x ) * 0.5f, ( _max._y - _min._y ) * 0.5f, ( _max._z - _min._z ) * 0.5f };
            const float3 extent{ MathUtil::abs( m._11 ) * half._x + MathUtil::abs( m._21 ) * half._y + MathUtil::abs( m._31 ) * half._z,
                                 MathUtil::abs( m._12 ) * half._x + MathUtil::abs( m._22 ) * half._y + MathUtil::abs( m._32 ) * half._z,
                                 MathUtil::abs( m._13 ) * half._x + MathUtil::abs( m._23 ) * half._y + MathUtil::abs( m._33 ) * half._z };
            return AABB{
                float3{center._x - extent._x, center._y - extent._y, center._z - extent._z},
                float3{center._x + extent._x, center._y + extent._y, center._z + extent._z}
            };
        }
        /** @brief 두 상자를 덮는 상자입니다. */
        AABB unionWith( const AABB& other ) const noexcept
        {
            return AABB{
                float3{MathUtil::min( _min._x, other._min._x ), MathUtil::min( _min._y, other._min._y ), MathUtil::min( _min._z, other._min._z )},
                float3{MathUtil::max( _max._x, other._max._x ), MathUtil::max( _max._y, other._max._y ), MathUtil::max( _max._z, other._max._z )}
            };
        }

        /** @brief 점 @p point 까지 덮도록 넓힌 상자입니다(언리얼 `FBox::operator+=( FVector )`). `empty()` 에 점을 차례로 더하면 점들의 경계 상자다. */
        AABB unionWith( const float3& point ) const noexcept
        {
            return AABB{
                float3{MathUtil::min( _min._x, point._x ), MathUtil::min( _min._y, point._y ), MathUtil::min( _min._z, point._z )},
                float3{MathUtil::max( _max._x, point._x ), MathUtil::max( _max._y, point._y ), MathUtil::max( _max._z, point._z )}
            };
        }
        /** @brief 사방으로 @p amount 만큼 넓힌 상자입니다(음수면 줄인다 — 언리얼 `FBox::ExpandBy`). */
        AABB expandBy( const float32 amount ) const noexcept
        {
            return AABB{
                float3{_min._x - amount, _min._y - amount, _min._z - amount},
                float3{_max._x + amount, _max._y + amount, _max._z + amount}
            };
        }
        /** @brief 축마다의 길이(max − min)입니다. 유효하지 않으면 0 입니다(언리얼 `FBox::GetSize`). */
        float3 getSize() const noexcept { return isValid() ? ( _max - _min ) : float3{ 0.0f, 0.0f, 0.0f }; }

        /** @brief 다른 AABB 와 겹치는지 반환합니다. */
        bool intersects( const AABB& other ) const noexcept
        {
            return _min._x <= other._max._x && other._min._x <= _max._x &&
                   _min._y <= other._max._y && other._min._y <= _max._y &&
                   _min._z <= other._max._z && other._min._z <= _max._z;
        }

        float3 getCenter() const noexcept { return isValid() ? ( _min + _max ) * 0.5f : float3{ 0.0f, 0.0f, 0.0f }; }
        float3 getExtents() const noexcept { return isValid() ? ( _max - _min ) * 0.5f : float3{ 0.0f, 0.0f, 0.0f }; }
        /** @brief 원점에서 가장 먼 모서리까지의 거리입니다. 로컬 바운드면 원점을 중심으로 돌거나 크기를 바꿔도 덮는 구의 반지름이다(인스턴스 · 입자 바운드). */
        float32 getOriginRadius() const noexcept
        {
            const float3 farCorner{ MathUtil::max( MathUtil::abs( _min._x ), MathUtil::abs( _max._x ) ), MathUtil::max( MathUtil::abs( _min._y ), MathUtil::abs( _max._y ) ),
                                    MathUtil::max( MathUtil::abs( _min._z ), MathUtil::abs( _max._z ) ) };
            return farCorner.getLength();
        }

    private:
        friend struct AABBTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 상자 안에서 @p point 에 가장 가까운 점입니다(안이면 그 점 — 언리얼 `FBox::GetClosestPointTo`). */
        float3 getClosestPoint( const float3& point ) const noexcept { return point.clamped( _min, _max ); }
    };

    /**
     * @struct AABB2D
     * @brief 2차원 축 정렬 경계 상자(Axis-Aligned Bounding Box)입니다.
     */
    struct AABB2D
    {
        /** @note 3차원 `AABB` 와 같은 모양입니다. 그쪽도 `float3 _min/_max` 를 듭니다. */
        float2 _min{ 0.0f, 0.0f };
        float2 _max{ 0.0f, 0.0f };

        static constexpr AABB2D empty() noexcept
        {
            return AABB2D{
                float2{MathUtil::kMaxFloat, MathUtil::kMaxFloat},
                float2{MathUtil::kMinFloat, MathUtil::kMinFloat}
            };
        }

        static constexpr AABB2D infinite() noexcept
        {
            return AABB2D{
                float2{MathUtil::kMinFloat, MathUtil::kMinFloat},
                float2{MathUtil::kMaxFloat, MathUtil::kMaxFloat}
            };
        }

        /** @brief 점 @p point 가 상자 안(경계 포함)이면 true 입니다. */
        bool contains( const float2& point ) const noexcept
        {
            return _min._x <= point._x && point._x <= _max._x && _min._y <= point._y && point._y <= _max._y;
        }

        /** @brief 비트까지 같은 상자면 true 입니다(배치 후보처럼 이 값으로 결과가 정해지는 캐시 판정에 쓴다, 근사 비교 아님). */
        bool operator==( const AABB2D& other ) const noexcept
        {
            return _min._x == other._min._x && _min._y == other._min._y && _max._x == other._max._x && _max._y == other._max._y;
        }
        bool operator!=( const AABB2D& other ) const noexcept { return ( *this == other ) == false; }

        bool intersects( const AABB2D& other ) const noexcept
        {
            return _min._x <= other._max._x && other._min._x <= _max._x &&
                   _min._y <= other._max._y && other._min._y <= _max._y;
        }
    };
} // namespace sw
