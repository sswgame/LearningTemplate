/**
 * @file DestructionRandom.h
 * @brief 파쇄 시드 점과 파편 흩기가 쓰는 결정적 난수와 시드 점 놓기입니다 — 수열은 Core `DeterministicRandom64`(splitmix64)이고 여기는 파괴 도우미만 둡니다.
 * @details 표준 분포(`std::uniform_real_distribution`)는 구현마다 수열이 달라 쓰지 않는다.
 *          파괴를 네트워크로 맞출 때 시드와 피해 사건만 보내므로, 같은 시드가 모든 기계에서 같은 조각과 같은 흩기를 내야 한다.
 *          시드 점(Voronoi 사이트) 놓기(`FractureSiteUtil`)는 `MeshFractureUtil`(3D) · `PolygonFractureUtil`(2D)이 함께 쓴다 — 점 종류(`float3` · `float2`)와 안쪽 판정만 다르다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief splitmix64 수열에 단위 구 점 · 시드 섞기를 더한 것입니다. 시드 0 도 쓸 수 있습니다(고정점이 없습니다). */
    struct DestructionRandom : DeterministicRandom64
    {
        explicit DestructionRandom( uint64 seed )
            : DeterministicRandom64{ seed }
        {
        }

        /** @brief 단위 구 안의 균일한 점을 반환합니다. 거절 표집이고 반복 횟수도 시드가 정하므로 결정적입니다. */
        float3 nextPointInUnitSphere()
        {
            for ( ;; )
            {
                const float3 point{ nextRange( -1.0f, 1.0f ), nextRange( -1.0f, 1.0f ), nextRange( -1.0f, 1.0f ) };
                if ( point.getLengthSquared() <= 1.0f )
                    return point;
            }
        }

        /** @brief 두 값을 섞은 시드를 반환합니다. 오브젝트 시드와 사건 번호로 그 사건의 흩기 시드를 만듭니다. */
        static uint64 combineSeed( uint64 seed, uint64 value )
        {
            constexpr uint64  kValueMultiplier = 0xD6E8FEB86659FD93ull; // 값을 낱말 전체에 퍼뜨리는 홀수 곱수 — 바꾸면 같은 시드의 흩기가 달라진다
            DestructionRandom random{ seed ^ ( value * kValueMultiplier ) };
            return random.nextUint64();
        }
    };

    /** @struct FractureSiteUtil @brief 시드 점 놓기의 공용 상수와 점 더하기 — 이미 놓인 점과 겹치면 버리고, 안이 아니면 버리고, 아니면 더한다. */
    struct FractureSiteUtil
    {
        /** @brief 점 하나를 놓을 때 시도하는 횟수 상한의 배율입니다(목표 점 수 × 이 값). 안쪽 판정에 실패하는 점이 많은 모양에서도 끝나게 한다. */
        static constexpr uint32 kAttemptFactor = 200;
        /** @brief 이 거리(제곱) 안의 점은 이미 있는 점과 같은 점으로 봅니다. */
        static constexpr float32 kMergeDistanceSquared = 1.0e-10f;

        /**
         * @brief @p point 가 이미 놓인 점과 겹치지 않고 @p isInside 가 참이면 @p inoutListSite 에 더합니다. 겹치거나 밖이면 아무것도 하지 않습니다.
         * @tparam TPoint `getDistanceSquared( a, b )` 를 가진 점 종류(`float3` · `float2`)
         * @param isInside `bool( const TPoint& )` 로 부를 수 있는 안쪽 판정
         */
        template <typename TPoint, typename TIsInside>
        static void addIfInside( vector<TPoint>& inoutListSite, const TPoint& point, const TIsInside& isInside )
        {
            for ( const TPoint& existing : inoutListSite )
            {
                if ( TPoint::getDistanceSquared( existing, point ) < kMergeDistanceSquared )
                    return;
            }
            if ( isInside( point ) )
                inoutListSite.push_back( point );
        }
    };
} // namespace sw
