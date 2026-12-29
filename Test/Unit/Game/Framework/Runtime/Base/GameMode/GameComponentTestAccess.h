/**
 * @file GameComponentTestAccess.h
 * @brief 테스트가 `GameComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GameComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GameComponentTestAccess @brief `GameComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameComponentTestAccess
    {
        static constexpr const utf8* kLinkGameMode = "linkGameMode";

        static void linkGameMode( GameComponent& self, GameObjectHandle gameMode ) { test::ReflectedMethod<void( GameObjectHandle )>::call( self, kLinkGameMode, gameMode ); }
    };
} // namespace sw
