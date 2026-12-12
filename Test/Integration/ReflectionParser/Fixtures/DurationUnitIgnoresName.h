// EXPECT-GEN: PropertyMetadata::toRangeNumber< 1000000 >( static_cast<const Self*>( pInstance )->_fastSeconds )
// EXPECT-GEN: ReflectUnit::getRequiredKindOf( "ms" )
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 단위는 `Units` 가 정한다. 이름의 `Seconds` 꼬리는 단위를 바꾸지 않는다(필드 경계도 밀리초로 센다).
    REFLECT()
    struct DurationUnitIgnoresNameType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 60000, Units = ms )
        Duration _fastSeconds{};
        PROPERTY( Min = "_fastSeconds", Max = 120000, Units = ms )
        Duration _slowSeconds{};
    };
} // namespace sw::fixture
