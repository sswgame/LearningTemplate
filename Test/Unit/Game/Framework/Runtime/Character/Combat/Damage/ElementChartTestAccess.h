/**
 * @file ElementChartTestAccess.h
 * @brief 테스트가 `ElementChart` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"

#if defined( SW_SHIPPING )
    #error "ElementChartTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ElementChartTestAccess @brief `ElementChart` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ElementChartTestAccess
    {
        static void addElement( ElementChart& self, const hashed_string& element ) { self.addElement( element ); }
        static bool setMultiplier( ElementChart& self, const hashed_string& attack, const hashed_string& defend, float32 multiplier ) { return self.setMultiplier( attack, defend, multiplier ); }
        static void addStatusChance( ElementChart& self, const ElementStatusChance& statusChance ) { self.addStatusChance( statusChance ); }
        static void addReaction( ElementChart& self, const ElementReactionParams& reaction ) { self.addReaction( reaction ); }
    };
} // namespace sw
