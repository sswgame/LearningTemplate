/**
 * @file GameRandom.h
 * @brief 게임 규칙의 결정적 난수(Core `DeterministicRandom32`)에 가중치 고르기 · 섞기 도우미를 더한 것을 정의합니다. 서버가 숨기는 씨앗(`WorldSeed`)도 둡니다. 좌표 해시는 `RandomMix::hashCoord`(Core) 입니다.
 * @details 테스트, 리플레이, 절차 생성이 같은 결과를 되풀이하게 한다. 수열 · 씨앗 규칙(0 거절)은 `DeterministicRandom32` 하나다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    /**
     * @class GameRandom
     * @brief 결정적 난수입니다. 장르를 가리지 않아서 슈터의 탄 퍼짐, 테마파크의 손님 성향, 농장의 날씨가 같은 것을 씁니다.
     * @details 수열(`nextUint` · `nextFloat` · `nextRange` · `nextInt` · `nextChance`)은 `DeterministicRandom32` 이고 여기는 그 위의 도우미만 둔다.
     */
    class GameRandom : public DeterministicRandom32
    {
    public:
        using DeterministicRandom32::DeterministicRandom32;
        GameRandom() = default;

        /**
         * @brief 가중치로 하나를 고릅니다. `nextFloat` 를 한 번 씁니다. @p getWeight( 원소 ) 가 가중치이고 음수는 0 으로 칩니다. 합이 0 이하이면 비어 있습니다.
         * @code
         *     const optional<int32> index = random.pickWeightedIndex( listItem, []( const ItemDef& def ) { return def._weight; } );
         * @endcode
         */
        template <typename TList, typename TGetWeight>
        optional<int32> pickWeightedIndex( const TList& list, TGetWeight&& getWeight )
        {
            float32 total = 0.0f;
            for ( const auto& element : list )
            {
                const float32 weight = static_cast<float32>( getWeight( element ) );
                total += weight > 0.0f ? weight : 0.0f;
            }
            if ( total <= 0.0f )
                return nullopt;
            float32         roll  = nextFloat() * total;
            int32           index = 0;
            optional<int32> last;
            for ( const auto& element : list )
            {
                const float32 weight = static_cast<float32>( getWeight( element ) );
                if ( weight > 0.0f )
                {
                    if ( roll < weight )
                        return index;
                    roll -= weight;
                    last = index;
                }
                ++index;
            }
            return last; // 부동소수 끝자락에서는 마지막 양수 원소를 고른다.
        }

        /**
         * @brief 정수 가중치로 하나를 고릅니다. `nextInt( 0, 합 - 1 )` 를 한 번 씁니다. 음수는 0 으로 치고, 합이 0 이하이면 비어 있습니다.
         * @details 정수 가중치(조우표, 드롭표)는 이것을 쓴다.
         *          정수 합과 정수 비교로 고르므로 부동소수 누적 오차가 없고, 가중치 합이 커도 비율이 정확하다.
         *          손으로 고르던 조우표와 난수 흐름도 같다.
         */
        template <typename TList, typename TGetWeight>
        optional<int32> pickWeightedIndexInt( const TList& list, TGetWeight&& getWeight )
        {
            int32 total = 0;
            for ( const auto& element : list )
            {
                const int32 weight = static_cast<int32>( getWeight( element ) );
                total += weight > 0 ? weight : 0;
            }
            if ( total <= 0 )
                return nullopt;
            int32 roll  = nextInt( 0, total - 1 );
            int32 index = 0;
            for ( const auto& element : list )
            {
                const int32 weight = static_cast<int32>( getWeight( element ) );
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

        /** @brief Fisher-Yates 로 섞습니다. 뒤에서부터 [0, i] 의 한 위치와 바꾸며, `nextInt` 를 원소 수 - 1 번 부릅니다. */
        template <typename TList>
        void shuffle( TList& inoutList )
        {
            for ( int32 index = static_cast<int32>( inoutList.size() ) - 1; index > 0; --index )
            {
                const int32 swapIndex = nextInt( 0, index );
                if ( swapIndex == index )
                    continue;
                auto temp                                   = inoutList[static_cast<size_t>( index )];
                inoutList[static_cast<size_t>( index )]     = inoutList[static_cast<size_t>( swapIndex )];
                inoutList[static_cast<size_t>( swapIndex )] = temp;
            }
        }
    };

    class Component;

    /**
     * @class WorldSeed
     * @brief 규칙 난수의 씨앗입니다 — 클라이언트가 미리 돌려 보면 안 되는 난수(탄 퍼짐 · 다음 안전 구역 · 전리품)의 씨앗을 어디서 얻는지 형식이 정합니다.
     * @details 정해진 값을 서버와 클라이언트가 함께 알면 클라이언트가 서버의 수열을 그대로 돌려 퍼짐을 되받아 조준하거나 다음 구역을 안다(Valve 가 서버 · 클라이언트의 퍼짐 씨앗을 가른 까닭).
     *          두 길로만 만든다.
     *          - `makeForWorld`: 서버 권위 게임. 넷 링크가 서버인 월드는 운영체제 난수, 혼자 하는 판과 클라이언트(예측한 모습)는 정해진 값이라 되풀이할 수 있다.
     *          - `makeFixed`: 같은 입력이면 같은 결과여야 하는 시뮬레이션(락스텝 · 롤백 · 테스트). 모든 참가자가 같은 씨앗을 나눈다 — 이런 게임은 씨앗을 숨길 수 없다.
     */
    class SW_GF_API WorldSeed
    {
    public:
        /** @brief @p component 가 사는 월드의 씨앗입니다(서버면 운영체제 난수, 아니면 @p fixedSeed). */
        [[nodiscard]] static WorldSeed makeForWorld( const Component& component, uint32 fixedSeed );
        /** @brief 정해진 씨앗입니다(결정적 시뮬레이션). */
        [[nodiscard]] static WorldSeed makeFixed( uint32 seed ) { return WorldSeed{ seed }; }

        uint32 getValue() const { return _value; }

    private:
        explicit WorldSeed( uint32 value )
            : _value{ value }
        {
        }

    private:
        uint32 _value;
    };

    /**
     * @class WorldSeedSink
     * @brief 서버 월드가 운영체제 난수로 뽑은 씨앗을 받는 자리입니다. `WorldSeed::makeForWorld` 가 게임 범위에서 찾아(`game::findSubsystem<WorldSeedSink>()`) 뽑을 때마다 부릅니다.
     * @details 받는 쪽(리플레이 기록 세션)은 위 층이라 바닥은 그 형식을 모른다. 받는 쪽이 이 칸을 멤버로 들고 게임 범위에 드러낸다(`SubsystemCollection::exposeMember`).
     *          언리얼 데모는 서버 난수가 복제 속성에 실려 따라온다. 여기는 의도를 다시 돌리는 재생이라 뽑은 값을 따로 받아 적는다.
     */
    class WorldSeedSink
    {
    public:
        using DrawnDelegate = Delegate<void( uint32 seed )>;

        explicit WorldSeedSink( DrawnDelegate onDrawn )
            : _onDrawn{ std::move( onDrawn ) }
        {
        }

        void notifyDrawn( uint32 seed ) const { _onDrawn( seed ); }

    private:
        DrawnDelegate _onDrawn;
    };
} // namespace sw
