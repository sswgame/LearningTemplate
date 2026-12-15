// EXPECT-ERROR: 'sw::fixture::DefaultArgumentCallType::scale'
// EXPECT-ERROR: 'makeFactor()'
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 함수 호출 기본값은 값으로 평가할 수 없다 — 끝이 `()` 라고 기본 생성으로 읽으면 반사 호출이 다른 값을 받는다. 생성이 멈춘다.
    REFLECT()
    struct DefaultArgumentCallType
    {
        REFLECT_BODY();

        static int32 makeFactor() { return 3; }

        FUNCTION()
        int32 scale( int32 factor = makeFactor() ) const { return factor; }
    };
} // namespace sw::fixture
