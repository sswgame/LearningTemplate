/**
 * @file SpawnInitTestComponent.h
 * @brief 시작(onBeginPlay)에서 스폰 초기화로 값을 덮는 컴포넌트입니다(`TestComponentStateCodec.cpp`). 개발 구성만 코드젠하고 "Add Component" 메뉴에 나오지 않는다.
 */
#pragma once
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 되살린 파생 몸의 시작이 읽은 상태를 덮는 모양(시작 자리 · 체력 가득 · 빙의의 회전)을 값 하나로 줄인 것입니다. */
    REFLECT( HideInMenu )
    struct SpawnInitTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr int32 kSpawnValue = 3;

        PROPERTY()
        int32 _value = 7;

        explicit SpawnInitTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            _value = kSpawnValue;
        }
    };
} // namespace sw
