/**
 * @file SceneTestObject.h
 * @brief 부모를 붙일 수 있는(장면 컴포넌트를 단) 게임 오브젝트를 만드는 테스트 도우미입니다.
 */
#pragma once
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::test
{
    struct SceneTestObject
    {
        /** @brief 이름이 @p pName 이고 장면 컴포넌트를 단 오브젝트입니다. 부모 붙이기는 장면 컴포넌트끼리의 일이다. 만들지 못하면 nullptr 입니다. */
        static GameObject* spawn( GameObjectManager& manager, const utf8* pName )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            if ( pObject != nullptr )
                (void)pObject->addComponent<SceneComponent>();
            return pObject;
        }
    };
} // namespace sw::test
