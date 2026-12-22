/**
 * @file GameObjectTestAccess.h
 * @brief 테스트가 게임 오브젝트의 수명 단계를 직접 부르는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 시작 · 끝 단계는 저장소(`GameObjectRegistry`)만 부르는 장부라 공개 API 에 없다(`GameObject.h`). 씬 전체를 끝내지 않고 오브젝트 하나만 끝내 보는 테스트가 쓴다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GameObjectTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GameObjectTestAccess @brief 게임 오브젝트의 private 수명 단계를 테스트에 엽니다. */
    struct GameObjectTestAccess
    {
        static void endPlay( GameObject& object ) { test::ReflectedMethod<void()>::call( object, "endPlay" ); }
    };
} // namespace sw
