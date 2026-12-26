/**
 * @file RHISlotMask.h
 * @brief 슬롯마다 한 비트의 집합입니다. 셰이더 슬롯 표(`RHIShaderSlots`) · 백엔드의 네이티브 그림자 · GPU 타임스탬프 슬롯이 같은 형식을 쓴다.
 * @details 슬롯 수가 64 를 넘을 수 있어 64 비트 단어 배열로 둔다. 정수 하나로 두면 슬롯 수가 정수 폭에 묶이고(`1u << slot` 은 폭을 넘으면 정의되지 않는다) 넘은 슬롯이 조용히 잘린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include <limits>

namespace sw
{
    /**
     * @struct RHISlotMask
     * @brief 슬롯 0 .. @p SlotCount - 1 의 비트 집합입니다(값 형식). 기본값은 빈 집합이다.
     */
    template <uint32 SlotCount>
    struct RHISlotMask
    {
        static constexpr uint32 kSlotCount   = SlotCount;
        static constexpr uint32 kBitsPerWord = static_cast<uint32>( std::numeric_limits<uint64>::digits );
        static constexpr uint32 kWordCount   = MathUtil::divideAndRoundUp( SlotCount, kBitsPerWord );

        uint64 _arrWord[kWordCount]{};

        /** @brief 슬롯 @p slotIndex 의 비트가 섰으면 true 입니다. 범위 밖은 false 다. */
        [[nodiscard]] constexpr bool test( uint32 slotIndex ) const { return slotIndex < SlotCount && ( _arrWord[slotIndex / kBitsPerWord] & ( uint64{ 1 } << ( slotIndex % kBitsPerWord ) ) ) != 0; }
        /** @brief 슬롯 @p slotIndex 의 비트를 세웁니다. 범위 밖은 무시한다. */
        constexpr void set( uint32 slotIndex )
        {
            if ( slotIndex < SlotCount )
                _arrWord[slotIndex / kBitsPerWord] |= uint64{ 1 } << ( slotIndex % kBitsPerWord );
        }
        /** @brief 슬롯 @p slotIndex 의 비트를 내립니다. 범위 밖은 무시한다. */
        constexpr void reset( uint32 slotIndex )
        {
            if ( slotIndex < SlotCount )
                _arrWord[slotIndex / kBitsPerWord] &= ~( uint64{ 1 } << ( slotIndex % kBitsPerWord ) );
        }
        /** @brief 선 비트가 하나라도 있으면 true 입니다. */
        [[nodiscard]] constexpr bool any() const
        {
            for ( const uint64 word : _arrWord )
            {
                if ( word != 0 )
                    return true;
            }
            return false;
        }
        constexpr RHISlotMask& operator|=( const RHISlotMask& other )
        {
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                _arrWord[wordIndex] |= other._arrWord[wordIndex];
            }
            return *this;
        }
        /** @brief 선 비트의 슬롯마다 낮은 번호부터 @p visit( 슬롯 번호 )를 부릅니다. 부르는 동안 이 집합을 고치지 않습니다(고칠 것이면 사본을 돈다). */
        template <typename VisitFn>
        void forEachSet( VisitFn&& visit ) const
        {
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                MathUtil::forEachSetBit( _arrWord[wordIndex], [&visit, wordIndex]( uint32 bitIndex )
                { visit( wordIndex * kBitsPerWord + bitIndex ); } );
            }
        }
    };
} // namespace sw
