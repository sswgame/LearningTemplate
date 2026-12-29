/**
 * @file Core/Math/Noise.h
 * @brief 시드 고정 노이즈(1D · 2D · 3D 값 노이즈와 1D 펄린)입니다. 지형 높이, 바이옴, 구름, 바람, 카메라 흔들림, 메시 변형처럼 부드럽게 변하는 절차 값을 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/RandomMix.h"

namespace sw
{
    struct float3;

    /**
     * @struct Noise
     * @brief 격자 꼭짓점에 정수 해시로 값을 두고 smoothstep 으로 보간합니다. 같은 시드면 어느 기계에서나 같은 값입니다.
     * @details 장르를 가리지 않는 기반이다(복셀 지형, 농장의 들판 높낮이, 공원 지형, 2D 동굴). 언리얼 `FMath::PerlinNoise1D/2D/3D` 처럼 Core 에 둔다.
     *          차원마다 격자 해시가 다르다. 축약(FMA 합치기)은 빌드 전체에서 끄므로(Clang.cmake) 구성 · 플랫폼을 넘어 같은 비트다.
     *          카메라 흔들림(1D 펄린) · 메시 모디파이어(1D · 3D)가 이것만 부른다. 같은 식을 다른 TU 에 따로 두지 않는다.
     */
    struct SW_API Noise
    {
        /** @brief `sampleVector3D` 의 y · z 성분이 표본 점을 옮기는 거리입니다. GPU 판은 `hash.hlsli` 의 `kValueNoiseVectorOffsetY` · `Z` 이고 NoiseModifier.cpp 가 static_assert 로 견준다(Core 는 셰이더 헤더를 보지 않는다). */
        static constexpr float32 kVectorOffsetY = 31.416f;
        static constexpr float32 kVectorOffsetZ = 67.123f;

        /** @brief 옥타브를 겹친 값(0..1)입니다. 옥타브마다 주파수 ×2 · 진폭 ×0.5. */
        static float32 sampleFractal( float32 x, float32 z, uint32 seed, int32 octaveCount );

        /** @brief 1D 값 노이즈(-1..1)입니다. 정수 칸 사이를 smoothstep 으로 보간합니다. x 는 ±1e6 으로 자릅니다. */
        static float32 sampleValue1D( float32 x, uint32 seed );
        /** @brief 3D 값 노이즈(-1..1)입니다. 격자점 해시(murmur3 마무리 섞기)를 smoothstep 삼선형 보간합니다. */
        static float32 sampleValue3D( const float3& point, uint32 seed );
        /** @brief 축마다 다른 3D 값 노이즈 셋(각 -1..1)입니다. y · z 성분은 표본 점을 정해진 거리만큼 옮겨 x 성분과 상관이 없게 한다. */
        static float3 sampleVector3D( const float3& point, uint32 seed );
        /** @brief 1D 펄린(기울기) 노이즈(-1..1)입니다. 정수 격자점에서 0 이고, 페이드는 6t⁵ − 15t⁴ + 10t³ 입니다. */
        static float32 samplePerlin1D( float32 x, uint32 seed );

    private:
        friend struct NoiseTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 정수 격자점의 값(0..1)입니다. `RandomMix::hashCoord` 를 씁니다. */
        static float32 hashLattice( int32 x, int32 z, uint32 seed );
        /** @brief 한 옥타브(0..1)입니다. */
        static float32 sampleValue( float32 x, float32 z, uint32 seed );
    };
} // namespace sw
