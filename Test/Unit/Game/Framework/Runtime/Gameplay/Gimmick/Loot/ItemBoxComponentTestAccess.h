/**
 * @file ItemBoxComponentTestAccess.h
 * @brief 테스트가 `ItemBoxComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"

#if defined( SW_SHIPPING )
    #error "ItemBoxComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ItemBoxComponentTestAccess @brief `ItemBoxComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ItemBoxComponentTestAccess
    {
        static int32 getOpenCount( const ItemBoxComponent& self ) { return self._openCount; }
        static void  stepOnce( ItemBoxComponent& self ) { self.stepOnce(); }
        static bool  isBumpFromBelow( const optional<float3>& velocity ) { return ItemBoxComponent::isBumpFromBelow( velocity ); }
        static bool  isAvailable( const ItemBoxComponent& self ) { return self.isAvailable(); }
    };
} // namespace sw
