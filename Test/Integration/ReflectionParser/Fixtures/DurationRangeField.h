// EXPECT-GEN: LayoutBound::field( 0u, offsetof( ::sw::fixture::DurationRangeFieldType, _fastSeconds )
// EXPECT-GEN: PropertyMetadata::toRangeNumber< 1000000000 >( static_cast<const Self*>( pInstance )->_fastSeconds )
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct DurationRangeFieldType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 60, Units = s )
        Duration _fastSeconds{};
        PROPERTY( Min = "_fastSeconds", Max = 120, Units = s )
        Duration _slowSeconds{};
    };
} // namespace sw::fixture
