/**
 * @file RandomMix.h
 * @brief 씨앗 · 좌표를 고르게 퍼뜨리는 정수 섞기(splitmix64 · lowbias32)와 그 상수입니다. 절차 생성 · 결정성 난수가 씁니다.
 * @details 다이제스트가 아니라 난수 섞기라 해시 입구(Hash.h)와 나눈다(Hash.h 는 황금비 상수를 쓰려고 포함한다). 언리얼 `FMath::Hash`, Godot `hash_murmur3_one_32` 자리다.
 *          같은 상수를 파일마다 16 진 리터럴로 다시 적지 않는다. 값을 바꾸면 결정성 결과(지형 · 씨앗 파생)가 갈라지므로 바꾸지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @struct RandomMix
     * @brief 상태 없는 정수 섞기 함수와 상수입니다(전부 static).
     */
    struct SW_API RandomMix
    {
        /** @brief 2^64 / φ 입니다. 피보나치 해싱 · splitmix64 걸음 · 기본 씨앗이 씁니다. */
        static constexpr uint64 kGoldenRatio64 = 0x9E3779B97F4A7C15ull;
        /** @brief 2^32 / φ 입니다. 32 비트 씨앗 · 32 비트 결합이 씁니다. */
        static constexpr uint32 kGoldenRatio32 = 0x9E3779B9u;
        /** @brief splitmix64 마무리의 첫 곱수입니다. */
        static constexpr uint64 kSplitMixMultiplier0 = 0xBF58476D1CE4E5B9ull;
        /** @brief splitmix64 마무리의 둘째 곱수입니다. */
        static constexpr uint64 kSplitMixMultiplier1 = 0x94D049BB133111EBull;
        /** @brief 좌표 섞기(`hashCoord`)의 축마다 곱수입니다. 축을 맞바꾸면 다른 값이 나오도록 서로 다른 홀수를 쓴다. */
        static constexpr uint32 kCoordMultiplierX = 0x9e3779b1u;
        static constexpr uint32 kCoordMultiplierY = 0xc2b2ae35u;
        static constexpr uint32 kCoordMultiplierZ = 0x85ebca77u;
        /** @brief 좌표 곱수 셋과 함께 후보 번호 · 흐름 번호를 섞는 넷째 곱수입니다(xxHash32 의 셋째 소수). */
        static constexpr uint32 kStreamMultiplier = 0xc2b2ae3du;
        /** @brief 해시 값 여럿을 한 해시로 접을 때 값마다 곱하는 64 비트 곱수입니다(xxHash64 의 둘째 소수). */
        static constexpr uint64 kFieldMultiplier64 = 0xC2B2AE3D27D4EB4Full;
        /** @brief lowbias32(`mix32`)의 두 곱수입니다(Wellons 의 hash-prospector 결과). */
        static constexpr uint32 kLowBiasMultiplier0 = 0x7feb352du;
        static constexpr uint32 kLowBiasMultiplier1 = 0x846ca68bu;
        /** @brief MurmurHash3 마무리 섞기(`finalMix32`, 원전 이름 fmix32)의 두 곱수입니다. */
        static constexpr uint32 kFinalMixMultiplier0 = 0x85ebca6bu;
        static constexpr uint32 kFinalMixMultiplier1 = 0xc2b2ae35u;
        /** @brief 3 차원 값 노이즈 격자 해시(`ValueNoise::sampleValue3D`)의 z 축 곱수입니다(xxHash32 의 넷째 소수). x · y 축과 씨앗은 좌표 섞기 곱수와 MurmurHash3 곱수를 쓴다. */
        static constexpr uint32 kLatticeMultiplierZ = 0x27d4eb2fu;
        /** @brief 1 차원 펄린 기울기 해시(`ValueNoise::samplePerlin1D`)의 격자 · 씨앗 곱수입니다. */
        static constexpr uint32 kGradientLatticeMultiplier = 0x27d4eb2du;
        static constexpr uint32 kGradientSeedMultiplier    = 0x165667b1u;
        /** @brief 단위 실수(`toUnitFloat`)가 보는 아래 24 비트입니다(float32 가수에 손실 없이 든다). */
        static constexpr uint32 kUnitFloatMask = 0xffffffu;

        /** @brief splitmix64 의 마무리 섞기입니다. 비트를 고르게 퍼뜨립니다. */
        [[nodiscard]] static constexpr uint64 mix64( uint64 value ) noexcept
        {
            value = ( value ^ ( value >> 30 ) ) * kSplitMixMultiplier0;
            value = ( value ^ ( value >> 27 ) ) * kSplitMixMultiplier1;
            return value ^ ( value >> 31 );
        }

        /** @brief 32 비트 섞기(lowbias32, 상태 없는 정수 해시)입니다. 좌표 · 씨앗을 고르게 퍼뜨린다(절차 생성 · 노이즈). */
        [[nodiscard]] static constexpr uint32 mix32( uint32 value ) noexcept
        {
            value = ( value ^ ( value >> 16 ) ) * kLowBiasMultiplier0;
            value = ( value ^ ( value >> 15 ) ) * kLowBiasMultiplier1;
            return value ^ ( value >> 16 );
        }

        /** @brief MurmurHash3 의 32 비트 마무리 섞기입니다. 3 차원 값 노이즈의 격자 해시가 쓴다(값을 바꾸면 노이즈 지형이 갈라진다). */
        [[nodiscard]] static constexpr uint32 finalMix32( uint32 value ) noexcept
        {
            value ^= value >> 16;
            value *= kFinalMixMultiplier0;
            value ^= value >> 13;
            value *= kFinalMixMultiplier1;
            return value ^ ( value >> 16 );
        }

        /** @brief 2 차원 정수 좌표의 섞기입니다(`mix32`). 상태가 없어 어느 셀부터 물어도 같은 값이라 절차 생성(지형 · 나무 · 광석 · 값 노이즈)에 씁니다. */
        [[nodiscard]] static constexpr uint32 hashCoord( int32 x, int32 z, uint32 seed ) noexcept
        {
            return mix32( static_cast<uint32>( x ) * kCoordMultiplierX ^ mix32( static_cast<uint32>( z ) * kCoordMultiplierZ ^ seed ) );
        }

        /** @brief 3 차원 셀의 섞기입니다. y 를 섞어 x 에 접은 뒤 2 차원 판으로 넘깁니다. */
        [[nodiscard]] static constexpr uint32 hashCoord( int32 x, int32 y, int32 z, uint32 seed ) noexcept
        {
            return hashCoord( static_cast<int32>( static_cast<uint32>( x ) ^ mix32( static_cast<uint32>( y ) * kCoordMultiplierY ^ seed ) ), z, seed );
        }

        /** @brief 섞은 값의 아래 24 비트를 [0, 1] 실수로 바꿉니다. 확률 비교 · 노이즈 값에 씁니다. */
        [[nodiscard]] static constexpr float32 toUnitFloat( uint32 hash ) noexcept { return static_cast<float32>( hash & kUnitFloatMask ) / static_cast<float32>( kUnitFloatMask ); }
        /** @brief 섞은 값의 아래 24 비트를 [0, 1) 실수로 바꿉니다(1 에 닿지 않는다). 1D 값 노이즈의 격자값 · 정점 위상처럼 한 바퀴를 넘지 않아야 하는 값에 씁니다. */
        [[nodiscard]] static constexpr float32 toUnitFloatExclusive( uint32 hash ) noexcept
        {
            return static_cast<float32>( hash & kUnitFloatMask ) / static_cast<float32>( kUnitFloatMask + 1u );
        }

        /**
         * @brief 씨앗 @p seed 에서 흐름 @p streamIndex 마다 다른 씨앗을 냅니다(boost `hash_combine` 의 64 비트 식). 방출기 · 입자마다 난수 수열을 가를 때 쓴다.
         * @details GPU VFX 시뮬레이션(`vfx_simulate.hlsl` 의 `combineUint64`)이 같은 식으로 입자 수열을 만들어 CPU 와 같은 입자를 내므로 식을 바꾸지 않는다.
         */
        [[nodiscard]] static constexpr uint64 deriveSeed( const uint64 seed, const uint64 streamIndex ) noexcept
        {
            return seed ^ ( streamIndex + kGoldenRatio64 + ( seed << 6 ) + ( seed >> 2 ) );
        }

        /** @brief splitmix64 수열의 다음 값입니다. 상태에 황금비를 더하고 마무리 섞기를 합니다. 고정점이 없어 씨앗 0 도 쓸 수 있습니다. */
        [[nodiscard]] static constexpr uint64 splitMix64Next( uint64& inoutState ) noexcept
        {
            inoutState += kGoldenRatio64;
            return mix64( inoutState );
        }
    };
} // namespace sw
