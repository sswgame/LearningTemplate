/**
 * @file VehicleSeatComponentTestAccess.h
 * @brief 테스트가 `VehicleSeatComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/MatrixMath.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "VehicleSeatComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VehicleSeatComponentTestAccess @brief `VehicleSeatComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VehicleSeatComponentTestAccess
    {
        static constexpr const utf8* kAllowsRider = "allowsRider";
        static constexpr const utf8* kComputeLimbContacts = "computeLimbContacts";
        static constexpr const utf8* kRideAccelerationField = "_rideAcceleration";
        static constexpr const utf8* kRiderLeanField = "_riderLean";

        static const float3& getRideAcceleration( const VehicleSeatComponent& self ) { return test::ReflectedFieldRead::readReference<float3>( self, kRideAccelerationField ); }
        static const float2& getRiderLean( const VehicleSeatComponent& self ) { return test::ReflectedFieldRead::readReference<float2>( self, kRiderLeanField ); }
        static bool              allowsRider( const VehicleSeatComponent& self, const GameObjectHandle& rider ) { return test::ReflectedMethod<bool( const GameObjectHandle& )>::call( self, kAllowsRider, rider ); }
        static TraversalContacts computeLimbContacts( const VehicleSeatComponent& self, const float4x4& vehicleWorld ) { return test::ReflectedMethod<TraversalContacts( const float4x4& )>::call( self, kComputeLimbContacts, vehicleWorld ); }
    };
} // namespace sw
