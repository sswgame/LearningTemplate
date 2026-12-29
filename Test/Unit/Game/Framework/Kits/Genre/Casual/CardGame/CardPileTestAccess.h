/**
 * @file CardPileTestAccess.h
 * @brief 테스트가 `CardPile` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CardPileTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CardPileTestAccess @brief `CardPile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CardPileTestAccess
    {
        static constexpr const utf8* kHasDuplicateID = "hasDuplicateID";

        static bool hasDuplicateID( const vector<const CardPile*>& listPile ) { return test::ReflectedMethod<bool( const vector<const CardPile*>& )>::callStatic<CardPile>( kHasDuplicateID, listPile ); }
    };
} // namespace sw
