/**
 * @file ElementChartTestAccess.h
 * @brief 테스트가 `ElementChart` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ElementChartTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ElementChartTestAccess @brief `ElementChart` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ElementChartTestAccess
    {
        static constexpr const utf8* kAddElement = "addElement";
        static constexpr const utf8* kSetMultiplier = "setMultiplier";
        static constexpr const utf8* kAddStatusChance = "addStatusChance";
        static constexpr const utf8* kAddReaction = "addReaction";

        static void addElement( ElementChart& self, const hashed_string& element ) { test::ReflectedMethod<void( const hashed_string& )>::call( self, kAddElement, element ); }
        static bool setMultiplier( ElementChart& self, const hashed_string& attack, const hashed_string& defend, float32 multiplier ) { return test::ReflectedMethod<bool( const hashed_string&, const hashed_string&, float32 )>::call( self, kSetMultiplier, attack, defend, multiplier ); }
        static void addStatusChance( ElementChart& self, const ElementStatusChance& statusChance ) { test::ReflectedMethod<void( const ElementStatusChance& )>::call( self, kAddStatusChance, statusChance ); }
        static void addReaction( ElementChart& self, const ElementReactionParams& reaction ) { test::ReflectedMethod<void( const ElementReactionParams& )>::call( self, kAddReaction, reaction ); }
    };
} // namespace sw
