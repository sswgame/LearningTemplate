/**
 * @file MaterialProjection.h
 * @brief 머티리얼이 텍스처 · 무늬를 표면에 찍는 법의 CPU 식입니다 — 3 축 투영 가중치와 면 UV.
 * @details 셰이더 함수 묶음 `material_functions.hlsli` 의 `SurfaceFunction::computeTriplanarWeights` · `computeTriplanarFaceUV` 와 같은 식이다. GPU 는 단위 테스트에서 돌지 않으므로
 *          이 식을 CPU 에 두고 값을 테스트로 박는다(`MaterialProjectionTest`) — 셰이더를 바꾸면 이 파일과 테스트를 함께 바꾼다.
 *          타일 반복 깨기(타일마다 해시로 고른 오프셋 · 회전 · 밝기)는 셰이더와 C++ 가 같은 글을 컴파일하는 `hash.hlsli` 의 `HashMix::computeTileVariation` 한 벌이다.
 *          CPU 가 같은 타일 변형을 알아야 하는 쪽(같은 타일의 데칼 회전)은 그 함수를 `sw::shadermath` 로 부른다.
 *          언리얼 WorldAlignedTexture(3 축) · TextureVariation(타일 해시 오프셋), 유니티 HDRP 의 Triplanar · Stochastic 샘플링 노드와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /**
     * @struct MaterialProjection
     * @brief 3 축 투영 가중치를 계산하는 static 함수 묶음입니다.
     */
    struct MaterialProjection
    {
        /// @brief 3 축 날카로움의 아래 한계 — 1 보다 무디면 축 사이가 지나치게 섞인다(0 은 세 축이 같다).
        static constexpr float32 kMinTriplanarSharpness = SW_TRIPLANAR_MIN_SHARPNESS;
        /// @brief 축 성분의 아래 한계 — pow( 0, s ) 의 log( 0 ) 을 피한다(셰이더와 같은 정의).
        static constexpr float32 kMinTriplanarAxis = SW_TRIPLANAR_MIN_AXIS;

        /**
         * @brief 노멀 @p normal 의 3 축 투영 가중치(x 면 · y 면 · z 면, 합 1)입니다. 가중치 = |n|^@p sharpness 를 합으로 나눈 것이다.
         * @details 날카로움이 클수록 축 사이 섞이는 띠가 좁다(지형은 4). 1 보다 작으면 1 로 둔다 — 0 은 세 축이 언제나 같아 투영이 아니다.
         */
        static float3 computeTriplanarWeights( const float3& normal, float32 sharpness )
        {
            const float32 exponent = MathUtil::max( sharpness, kMinTriplanarSharpness );
            const float32 weightX  = MathUtil::pow( MathUtil::max( MathUtil::abs( normal._x ), kMinTriplanarAxis ), exponent );
            const float32 weightY  = MathUtil::pow( MathUtil::max( MathUtil::abs( normal._y ), kMinTriplanarAxis ), exponent );
            const float32 weightZ  = MathUtil::pow( MathUtil::max( MathUtil::abs( normal._z ), kMinTriplanarAxis ), exponent );
            const float32 inverse  = 1.0f / ( weightX + weightY + weightZ );
            return float3{ weightX * inverse, weightY * inverse, weightZ * inverse };
        }

        /**
         * @brief 축 @p axis(0 x 면 · 1 y 면 · 2 z 면)의 면에 위치를 투영한 UV 입니다 — 셰이더 `SurfaceFunction::computeTriplanarFaceUV` 와 같은 식이다.
         * @details 여섯 면 모두 바깥에서 볼 때 거울상이 아니다 — u 는 그 면을 보는 화면의 오른쪽(왼손: 위 × 시선, 시선 = -N), v 는 화면 아래(벽 -y, 바닥 · 천장 -z).
         */
        static float2 computeTriplanarFaceUV( const float3& position, const float3& normal, uint32 axis )
        {
            const float32 signX = normal._x >= 0.0f ? 1.0f : -1.0f;
            const float32 signY = normal._y >= 0.0f ? 1.0f : -1.0f;
            const float32 signZ = normal._z >= 0.0f ? 1.0f : -1.0f;
            if ( axis == 0 )
                return float2{ position._z * signX, -position._y };
            if ( axis == 1 )
                return float2{ position._x * signY, -position._z };
            return float2{ -position._x * signZ, -position._y };
        }
    };
} // namespace sw
