// EXPECT-GEN: LayoutBound::field( 0u, offsetof( ::sw::fixture::DurationRangeFieldType, _fastSeconds )
// EXPECT-GEN: PropertyMetadata::toRangeNumber< 1000000000 >( static_cast<const Self*>( pInstance )->_fastSeconds )
#pragma once
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct DurationRangeFieldType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 60 )
        Duration _fastSeconds{};
        PROPERTY( Min = "_fastSeconds", Max = 120 )
        Duration _slowSeconds{};
    };
} // namespace sw::fixture
