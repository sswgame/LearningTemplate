/**
 * @file LoadBotScenarioTestAccess.h
 * @brief 테스트가 `LoadBotScenario` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "LoadBotScenarioTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LoadBotScenarioTestAccess @brief `LoadBotScenario` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoadBotScenarioTestAccess
    {
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";

        static expected<LoadBotScenario> loadFromDetachedText( string_view jsonText ) { return test::ReflectedMethod<expected<LoadBotScenario>( string_view )>::callStatic<LoadBotScenario>( kLoadFromDetachedText, jsonText ); }
    };
} // namespace sw
