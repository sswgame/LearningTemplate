// EXPECT-GEN: PropertyMetadata::toRangeNumber< 1000000 >( static_cast<const Self*>( pInstance )->_fast )
// EXPECT-GEN: ReflectUnit::getRequiredKindOf( "ms" )
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 단위는 이름이 아니라 `Units` 가 정한다(필드 경계도 밀리초로 센다).
    REFLECT()
    struct DurationUnitIgnoresNameType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 60000, Units = ms )
        Duration _fast{};
        PROPERTY( Min = "_fast", Max = 120000, Units = ms )
        Duration _slow{};
    };
} // namespace sw::fixture
