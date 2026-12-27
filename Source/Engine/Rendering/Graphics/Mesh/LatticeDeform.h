/**
 * @file LatticeDeform.h
 * @brief Sederberg-Parry 자유 형태 변형(FFD) 수학과 GPU 입력 — 에디터 모디파이어(`LatticeModifier`)와 런타임 컴포넌트(`LatticeDeformComponent`)가 한 벌을 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"

namespace sw
{
    /**
     * @struct LatticeDeform
     * @brief 격자 상자 안의 정규 좌표 [0,1]^3 를 제어점의 3중 베른슈타인 다항식(차수 = 해상도 - 1)으로 옮깁니다. 제어점은 정규 좌표, X 가 가장 빨리 돈다.
     */
    struct SW_API LatticeDeform
    {
        static constexpr int32 kMinResolution = 2;
        static constexpr int32 kMaxResolution = 8;

        /** @brief 축 하나의 해상도를 [`kMinResolution`, `kMaxResolution`] 로 자릅니다. */
        static constexpr int32 clampResolution( int32 count ) { return count < kMinResolution ? kMinResolution : ( count > kMaxResolution ? kMaxResolution : count ); }
        /** @brief 차수 @p degree 의 베른슈타인 기저 값 @p degree + 1 개를 @p pOutWeight 에 채웁니다(매개변수 @p t, 드 카스텔조 방식). 버퍼는 `kMaxResolution` 칸이면 넉넉하다. */
        static void computeBernstein( int32 degree, float32 t, float32* pOutWeight );
        /** @brief 항등 격자의 제어점(정규 좌표) 목록을 만듭니다. */
        static void populateIdentity( int32 countX, int32 countY, int32 countZ, vector<float3>& outListPoint );
        /** @brief 정규 좌표 하나를 변형합니다(상자 밖도 다항식 그대로 이어집니다). @p listPoint 는 `countX * countY * countZ` 개입니다. */
        static float3 evaluate( const float3& normalizedPoint, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint );
        /** @brief 상자 @p box 에 놓은 격자로 점 하나를 변형합니다. 두께 0 인 축은 원래 좌표를 지닙니다(셰이더와 같은 식). */
        static float3 deformPoint( const float3& position, const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint );
        /** @brief 셰이더 입력 블록(해상도 · 상자 최소 · 최대 · 제어점)을 @p outListValue 뒤에 붙입니다. */
        static void packInputs( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint, vector<float4>& outListValue );
    };
} // namespace sw
