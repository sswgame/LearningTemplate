/**
 * @file VehicleSeatComponentTestAccess.h
 * @brief 테스트가 `VehicleSeatComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/MatrixMath.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#if defined( SW_SHIPPING )
    #error "VehicleSeatComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VehicleSeatComponentTestAccess @brief `VehicleSeatComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VehicleSeatComponentTestAccess
    {
        static bool              allowsRider( const VehicleSeatComponent& self, const GameObjectHandle& rider ) { return self.allowsRider( rider ); }
        static TraversalContacts computeLimbContacts( const VehicleSeatComponent& self, const float4x4& vehicleWorld ) { return self.computeLimbContacts( vehicleWorld ); }
    };
} // namespace sw
