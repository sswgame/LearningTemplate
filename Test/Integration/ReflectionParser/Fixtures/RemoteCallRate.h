// EXPECT-GEN: FunctionMetadataFlag::None, sw::FunctionNetRole::Server, 5u
// EXPECT-GEN: FunctionMetadataFlag::None, sw::FunctionNetRole::Server, static_cast<::uint32>( sw::fixture::kFixtureCallRate )
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    inline constexpr uint32 kFixtureCallRate = 3;

    REFLECT()
    struct RemoteCallRateType
    {
        REFLECT_BODY();

        FUNCTION( Server, MaxCallsPerSecond = 5 )
        void placeMarker( int32 markerID ) { (void)markerID; }

        FUNCTION( Server, MaxCallsPerSecond = sw::fixture::kFixtureCallRate )
        void wave( int32 waveID ) { (void)waveID; }
    };
} // namespace sw::fixture
