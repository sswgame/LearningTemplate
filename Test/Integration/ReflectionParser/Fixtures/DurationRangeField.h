// EXPECT-GEN: LayoutFieldDesc::Bound::field( 0u, offsetof( ::sw::fixture::DurationRangeFieldType, _fast )
// EXPECT-GEN: PropertyMetadata::toRangeNumber< 1000000000 >( static_cast<const Self*>( pInstance )->_fast )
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
        Duration _fast{};
        PROPERTY( Min = "_fast", Max = 120, Units = s )
        Duration _slow{};
    };
} // namespace sw::fixture
