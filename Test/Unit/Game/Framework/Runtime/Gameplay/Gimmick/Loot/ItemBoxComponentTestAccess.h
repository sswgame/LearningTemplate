/**
 * @file ItemBoxComponentTestAccess.h
 * @brief 테스트가 `ItemBoxComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ItemBoxComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ItemBoxComponentTestAccess @brief `ItemBoxComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ItemBoxComponentTestAccess
    {
        static constexpr const utf8* kOpenCountField = "_openCount";
        static constexpr const utf8* kStepOnce = "stepOnce";
        static constexpr const utf8* kIsBumpFromBelow = "isBumpFromBelow";
        static constexpr const utf8* kIsAvailable = "isAvailable";

        static int32 getOpenCount( const ItemBoxComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kOpenCountField ); }
        static void  stepOnce( ItemBoxComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
        static bool  isBumpFromBelow( const optional<float3>& velocity ) { return test::ReflectedMethod<bool( const optional<float3>& )>::callStatic<ItemBoxComponent>( kIsBumpFromBelow, velocity ); }
        static bool  isAvailable( const ItemBoxComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsAvailable ); }
    };
} // namespace sw
