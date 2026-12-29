/**
 * @file DeterministicRandom32.h
 * @brief 씨앗이 같으면 어느 플랫폼 · 구성에서도 같은 수열을 내는 결정적 난수 둘 — `DeterministicRandom32`(xorshift32) · `DeterministicRandom64`(splitmix64)입니다.
 * @details 테스트 · 리플레이 · 절차 생성 · 네트워크 동기화가 같은 결과를 되풀이하게 합니다. 정수 연산과 2 의 거듭제곱 나눗셈만 씁니다
 *          (`<random>` 의 분포는 표준 라이브러리마다 수열이 달라 쓰지 않는다). 상태를 손으로 들고 `DeterministicRandom32::step` · `splitMix64Next` 를
 *          부르면 [0, 1) 변환과 범위 정수가 호출부마다 달라지므로 이 둘을 씁니다. 가중치 고르기 · 섞기는 난수 대신 값을 받는 쪽(배치 흩기 · 숨긴 패 ·
 *          테스트 순서)도 써서 여기 둡니다. 단위 구 점은 이것을 상속하는 쪽(`DestructionRandom`)에 둡니다. 비밀 · 겹치면 안 되는 값은 `SecureRandom` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @struct DeterministicRandom32
     * @brief xorshift32(13 · 17 · 5) 수열입니다. 상태가 32 비트라 저장 · 복원이 싸고 게임 규칙이 씁니다.
     * @details 씨앗 0 은 고정점(0 만 계속 나온다)이라 거절합니다 — 모든 구성에서 단언 오류를 남기고 상태를 바꾸지 않습니다.
     *          조용히 다른 씨앗으로 바꾸면 "씨앗 0" 이라는 데이터 오류가 같은 수열을 내는 두 씨앗으로 숨어 버립니다.
     */
    struct DeterministicRandom32
    {
        static constexpr float32 kUnit24Range = 16777216.0f; ///< 2 의 24 제곱 — float32 가 정확히 담는 정수의 끝

        /** @brief 씨앗을 주지 않은 수열의 시작 상태입니다. */
        static constexpr uint32 kDefaultSeed = RandomMix::kGoldenRatio32;

        DeterministicRandom32() = default;

        /** @brief @p seed 로 시작합니다. 0 은 거절합니다(`setSeed`). */
        explicit DeterministicRandom32( uint32 seed ) { setSeed( seed ); }

        /**
         * @brief 한 씨앗을 나눠 쓰는 난수 여럿의 씨앗을 냅니다. 섞은 값이 0 이면 `kDefaultSeed` 입니다.
         * @details 손으로 쓰는 `씨앗 ^ 상수` 는 씨앗이 그 상수와 같을 때 0 이 되어 단언에 걸린다. 받은 씨앗의 0 은 여기서 숨기지 않는다 — 시작하는 쪽이 거절한다.
         */
        [[nodiscard]] static constexpr uint32 deriveSeed( uint32 seed, uint32 salt )
        {
            const uint32 mixed = RandomMix::mix32( seed ^ salt );
            return mixed != 0 ? mixed : kDefaultSeed;
        }

        /** @brief 씨앗을 다시 둡니다. 0 이면 단언 오류를 남기고 상태를 그대로 둡니다. */
        void setSeed( uint32 seed )
        {
            SW_LOW_LEVEL_ASSERT( seed != 0, "DeterministicRandom32 seed 0 is the xorshift fixed point - give a non-zero seed" );
            if ( seed != 0 )
                _state = seed;
        }

        /**
         * @brief xorshift32 의 한 걸음입니다(다음 상태가 그대로 난수 값이다). 상태 하나를 해시처럼 섞는 자리(격자 칸 → 값)와 수열 기록 테스트가 쓴다.
         * @details 씨앗 0 은 고정점(0 만 계속 나온다)이라 부르는 쪽이 0 이 아닌 값을 준다. 수열이 필요하면 인스턴스(`nextUint`)를 쓴다.
         */
        [[nodiscard]] static constexpr uint32 step( uint32 state ) noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        }

        /** @brief @p value 의 위 24 비트로 만든 [0, 1) 실수입니다(float32 가 정확히 담는다). */
        [[nodiscard]] static constexpr float32 toUnit24( uint32 value ) noexcept { return static_cast<float32>( value >> 8 ) * ( 1.0f / kUnit24Range ); }

        /** @brief 지금 상태입니다. 0 이 아니고, 그대로 `setSeed` 에 넣으면 수열이 이어집니다. */
        [[nodiscard]] uint32 getState() const { return _state; }

        /** @brief 다음 32 비트 값입니다. */
        uint32 nextUint()
        {
            _state = step( _state );
            return _state;
        }

        /** @brief [0, 1) 의 실수입니다. 위 24 비트를 씁니다(float32 가 정확히 담는다). */
        float32 nextFloat() { return toUnit24( nextUint() ); }

        /**
         * @brief [0, 1) 의 @p unit 을 [@p minValue, @p maxValue) 로 옮깁니다. 두 수열(`DeterministicRandom64::nextRange` 포함)이 이 하나를 쓴다.
         * @details `min + ( max - min ) * unit` 은 @p unit 이 1 바로 아래일 때 반올림으로 @p maxValue 에 닿는다(`nextRange( 1, 2 )` 의 1 + ( 1 - 2^-24 ) 는 2 다).
         *          닿으면 @p minValue 쪽 이웃 값으로 내린다. 범위가 비면(@p minValue == @p maxValue) 그 값이다.
         */
        [[nodiscard]] static float32 mapToHalfOpenRange( float32 unit, float32 minValue, float32 maxValue ) noexcept
        {
            const float32 value       = MathUtil::lerpDelta( minValue, maxValue, unit );
            const bool    bReachedEnd = minValue < maxValue ? value >= maxValue : value <= maxValue;
            return bReachedEnd ? std::nextafter( maxValue, minValue ) : value;
        }

        /** @brief [@p minValue, @p maxValue) 의 실수입니다(`mapToHalfOpenRange`). */
        float32 nextRange( float32 minValue, float32 maxValue ) { return mapToHalfOpenRange( nextFloat(), minValue, maxValue ); }

        /**
         * @brief 반지름 @p radius 인 원판 안에서 넓이에 고르게 고른 점의 중심 기준 변위입니다. 난수는 거리 → 각 차례로 두 번 씁니다.
         * @details 거리에 제곱근을 써야 가운데에 몰리지 않는다(넓이는 거리의 제곱에 비례한다). 두 난수를 인자 자리에서 부르면 차례가 컴파일러마다 갈려 이 함수가 차례를 정한다.
         */
        float2 nextInDisk( float32 radius )
        {
            const float32 distance = radius * MathUtil::sqrt( nextFloat() );
            const float32 angle    = nextFloat() * MathUtil::kTwoPi;
            return float2{ MathUtil::cos( angle ) * distance, MathUtil::sin( angle ) * distance };
        }

        /**
         * @brief 32 비트 난수 @p value 를 [@p minValue, @p maxValue] 로 옮깁니다(양 끝 포함). 곱셈 위 32 비트를 써서 나머지 연산의 치우침이 없습니다.
         * @details 폭은 uint32 뺄셈에 64 비트로 1 을 더해 구한다. int32 뺄셈은 폭이 2^31 이상이면 넘치고, uint32 로 `+ 1` 하면 전 범위에서 0 이 된다.
         *          두 수열(`DeterministicRandom64::nextInt` 포함)이 이 하나를 쓴다.
         */
        [[nodiscard]] static constexpr int32 mapToRange( uint32 value, int32 minValue, int32 maxValue ) noexcept
        {
            if ( maxValue <= minValue )
                return minValue;
            const uint64 span   = static_cast<uint64>( static_cast<uint32>( maxValue ) - static_cast<uint32>( minValue ) ) + 1u;
            const uint32 offset = static_cast<uint32>( static_cast<uint64>( value ) * span >> 32 );
            return static_cast<int32>( static_cast<uint32>( minValue ) + offset );
        }

        /** @brief [@p minValue, @p maxValue] 의 정수입니다(양 끝 포함, `mapToRange`). 범위가 비면 난수를 쓰지 않고 @p minValue 입니다. */
        int32 nextInt( int32 minValue, int32 maxValue )
        {
            if ( maxValue <= minValue )
                return minValue;
            return mapToRange( nextUint(), minValue, maxValue );
        }

        /** @brief 확률 @p probability 로 true 입니다. */
        bool nextChance( float32 probability ) { return nextFloat() < probability; }

        /**
         * @brief @p getWeight 가 원소 하나에 돌려주는 가중치의 계산 형식입니다. 정수면 `int32`, 아니면 `float32` 입니다.
         * @details 정수 가중치(조우표, 실험 버킷)는 정수 합과 정수 비교로 고르므로 누적 오차가 없고 합이 커도 비율이 정확하다.
         *          합은 int32 안이어야 한다. 넘으면 단언하고 최댓값에서 멈춘다(`addWeights`) — 굴림이 32 비트 난수 하나라 더 넓은 합은 고를 수 없다.
         *          형식이 계산 방식을 고르므로 정수 · 실수 고르기를 이름으로 나누지 않는다(언리얼 `FRandomStream` 위의 가중 행 고르기도 하나다).
         */
        template <typename TList, typename TGetWeight>
        using WeightOf =
            std::conditional_t<std::is_integral_v<std::decay_t<std::invoke_result_t<TGetWeight&, decltype( *std::declval<const TList&>().begin() )>>>, int32, float32>;

        /** @brief 가중치의 합입니다(`addWeights`). 음수는 0 으로 칩니다. */
        template <typename TList, typename TGetWeight>
        [[nodiscard]] static WeightOf<TList, TGetWeight> sumWeights( const TList& list, TGetWeight&& getWeight )
        {
            using TWeight = WeightOf<TList, TGetWeight>;
            TWeight total = 0;
            for ( const auto& element : list )
            {
                const TWeight weight = static_cast<TWeight>( getWeight( element ) );
                total                = addWeights( total, MathUtil::max( weight, TWeight{ 0 } ) );
            }
            return total;
        }

        /** @brief 가중치 합에서 @p isMatch 인 원소의 몫(0~1)입니다. 음수는 0 으로 치고 합이 0 이하이면 0 입니다. */
        template <typename TList, typename TGetWeight, typename TIsMatch>
        [[nodiscard]] static float32 computeWeightedChance( const TList& list, TGetWeight&& getWeight, TIsMatch&& isMatch )
        {
            const auto total = sumWeights( list, getWeight );
            if ( total <= 0 )
                return 0.0f;
            const auto match = sumWeights( list, [&getWeight, &isMatch]( const auto& element )
            { return isMatch( element ) ? getWeight( element ) : 0; } );
            return static_cast<float32>( match ) / static_cast<float32>( total );
        }

        /**
         * @brief 가중치로 하나를 고릅니다. 굴린 값은 @p makeRoll( 합 ) 이 [0, 합) 에서 냅니다. 음수는 0 으로 칩니다. 고를 원소의 합이 0 이하이면 비어 있고 @p makeRoll 을 부르지 않습니다.
         * @details 실수 합의 끝자락(반올림으로 굴린 값이 원소 합에 닿음)에서는 "없음" 몫이 없으면 마지막 양수 원소를 고른다.
         *          난수 대신 해시 값으로 굴리는 쪽(배치 흩기)이 부르고, 수열로 굴리는 쪽은 `pickWeightedIndex` 를 쓴다.
         * @param noneWeight 목록 뒤에 붙는 "고르지 않음" 몫입니다(전리품 표의 없음). 그 몫에 떨어지면 비어 있습니다.
         */
        template <typename TList, typename TGetWeight, typename TMakeRoll>
        [[nodiscard]] static optional<int32> pickWeightedIndexWithRoll( const TList& list, TGetWeight&& getWeight, WeightOf<TList, TGetWeight> noneWeight,
                                                                        TMakeRoll&& makeRoll )
        {
            using TWeight           = WeightOf<TList, TGetWeight>;
            const TWeight listTotal = sumWeights( list, getWeight );
            if ( listTotal <= 0 )
                return nullopt;
            const TWeight   total       = addWeights( listTotal, noneWeight > 0 ? noneWeight : TWeight{ 0 } );
            const TWeight   roll        = static_cast<TWeight>( makeRoll( total ) );
            optional<int32> index       = findWeightedIndex( list, getWeight, roll );
            const bool      bRolledNone = noneWeight > 0 && roll >= listTotal;
            if ( index.has_value() || bRolledNone )
                return index;
            optional<int32> last; // 실수 끝자락이다
            int32           elementIndex = 0;
            for ( const auto& element : list )
            {
                if ( static_cast<TWeight>( getWeight( element ) ) > 0 )
                    last = elementIndex;
                ++elementIndex;
            }
            return last;
        }

        /**
         * @brief 이 수열로 가중치 하나를 고릅니다(`pickWeightedIndexWithRoll`). 난수는 한 번 쓴다(정수 가중치는 `nextInt( 0, 합 - 1 )`, 실수는 `nextFloat`).
         * @code
         *     const optional<int32> index = random.pickWeightedIndex( listItem, []( const ItemDef& def ) { return def._weight; } );
         * @endcode
         */
        template <typename TList, typename TGetWeight>
        optional<int32> pickWeightedIndex( const TList& list, TGetWeight&& getWeight, WeightOf<TList, TGetWeight> noneWeight = 0 )
        {
            using TWeight = WeightOf<TList, TGetWeight>;
            return pickWeightedIndexWithRoll( list, getWeight, noneWeight, [this]( TWeight total ) -> TWeight
            {
                if constexpr ( std::is_integral_v<TWeight> )
                    return nextInt( 0, total - 1 );
                else
                    return nextFloat() * total;
            } );
        }

        /**
         * @brief Fisher-Yates 로 섞습니다. 뒤에서부터 남은 칸 수 @p count 마다 @p makeIndex( count ) 가 [0, count) 에서 낸 자리와 바꿉니다.
         * @details 수열 대신 값으로 자리를 내는 쪽(키 있는 해시로 섞는 숨긴 패)이 부르고, 수열로 섞는 쪽은 `shuffle` 을 쓴다. 원소가 둘 미만이면 @p makeIndex 를 부르지 않는다.
         */
        template <typename TList, typename TMakeIndex>
        static void shuffleWithIndex( TList& inoutList, TMakeIndex&& makeIndex )
        {
            for ( size_t count = inoutList.size(); count > 1; --count )
            {
                const size_t pick = static_cast<size_t>( makeIndex( count ) );
                if ( pick == count - 1 )
                    continue;
                using std::swap;
                swap( inoutList[count - 1], inoutList[pick] );
            }
        }

        /** @brief 이 수열로 섞습니다(`shuffleWithIndex`). `nextInt` 를 원소 수 - 1 번 부릅니다. */
        template <typename TList>
        void shuffle( TList& inoutList )
        {
            shuffleWithIndex( inoutList, [this]( size_t count )
            { return nextInt( 0, static_cast<int32>( count ) - 1 ); } );
        }

    private:
        friend struct DeterministicRandom32TestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 음수가 아닌 가중치 둘의 합입니다. 정수 합이 int32 를 넘으면 단언하고 최댓값에서 멈춥니다.
         * @details 그대로 더하면 부호 있는 넘침(정의되지 않은 동작)이고, 감긴 음수 합은 "고를 것이 없음" 으로 읽힌다.
         */
        template <typename TWeight>
        [[nodiscard]] static TWeight addWeights( TWeight total, TWeight weight )
        {
            if constexpr ( std::is_integral_v<TWeight> )
            {
                const bool bFits = weight <= std::numeric_limits<TWeight>::max() - total;
                SW_LOW_LEVEL_ASSERT( bFits, "DeterministicRandom32: 정수 가중치의 합이 그 형식의 최댓값을 넘는다 - 가중치를 줄인다" );
                return bFits ? total + weight : std::numeric_limits<TWeight>::max();
            }
            else
            {
                return total + weight;
            }
        }

        /**
         * @brief 누적 가중치 구간이 @p roll 을 담는 원소를 찾습니다. 음수 · 0 가중치는 구간이 없습니다.
         * @details @p roll 이 [0, 합) 이면 그 원소이고, 합 이상이면 비어 있다. 난수 대신 값을 받는 쪽(실험 버킷 해시)이 부른다.
         */
        template <typename TList, typename TGetWeight>
        [[nodiscard]] static optional<int32> findWeightedIndex( const TList& list, TGetWeight&& getWeight, WeightOf<TList, TGetWeight> roll )
        {
            using TWeight = WeightOf<TList, TGetWeight>;
            int32 index   = 0;
            for ( const auto& element : list )
            {
                const TWeight weight = static_cast<TWeight>( getWeight( element ) );
                if ( weight > 0 )
                {
                    if ( roll < weight )
                        return index;
                    roll -= weight;
                }
                ++index;
            }
            return nullopt;
        }

    private:
        uint32 _state{ kDefaultSeed };
    };

    /**
     * @struct DeterministicRandom64
     * @brief splitmix64 수열입니다. 64 비트 씨앗(오브젝트 씨앗 · 사건 번호를 섞은 값)을 그대로 받는 엔진 시스템(파괴 · 오디오)이 씁니다.
     * @details splitmix64 는 고정점이 없어 씨앗 0 도 정상 씨앗입니다(32 비트 쪽과 달리 거절하지 않는다).
     */
    struct DeterministicRandom64
    {
        /** @brief 씨앗을 주지 않은 수열의 시작 상태입니다. */
        static constexpr uint64 kDefaultSeed = RandomMix::kGoldenRatio64;

        DeterministicRandom64() = default;

        explicit DeterministicRandom64( uint64 seed )
            : _state{ seed }
        {
        }

        /** @brief 씨앗을 다시 둡니다. */
        void setSeed( uint64 seed ) { _state = seed; }

        /** @brief 지금 상태입니다. 그대로 `setSeed` 에 넣으면 수열이 이어집니다. */
        [[nodiscard]] uint64 getState() const { return _state; }

        /** @brief 다음 64 비트 값입니다. */
        uint64 nextUint64() { return RandomMix::splitMix64Next( _state ); }

        /** @brief [0, 1) 의 실수입니다. 위 24 비트를 씁니다(float32 가 정확히 담는다). */
        float32 nextFloat() { return DeterministicRandom32::toUnit24( static_cast<uint32>( nextUint64() >> 32 ) ); }

        /** @brief [@p minValue, @p maxValue) 의 실수입니다(`DeterministicRandom32::mapToHalfOpenRange`). */
        float32 nextRange( float32 minValue, float32 maxValue ) { return DeterministicRandom32::mapToHalfOpenRange( nextFloat(), minValue, maxValue ); }

        /** @brief [@p minValue, @p maxValue] 의 정수입니다(양 끝 포함). 위 32 비트를 `DeterministicRandom32::mapToRange` 로 옮깁니다. */
        int32 nextInt( int32 minValue, int32 maxValue )
        {
            if ( maxValue <= minValue )
                return minValue;
            return DeterministicRandom32::mapToRange( static_cast<uint32>( nextUint64() >> 32 ), minValue, maxValue );
        }

    private:
        uint64 _state{ kDefaultSeed };
    };
} // namespace sw
