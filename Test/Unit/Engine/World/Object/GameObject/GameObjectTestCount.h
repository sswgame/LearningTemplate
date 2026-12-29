/**
 * @file GameObjectTestCount.h
 * @brief 이름으로 살아 있는 게임 오브젝트를 세는 테스트 도우미입니다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"

namespace sw::test
{
    struct GameObjectTestCount
    {
        /** @brief 이름이 @p pName 인(번호 붙은 겹침 포함) 살아 있는 오브젝트 수입니다 — 같은 씬 오브젝트가 두 번 서면 2 다. 미룬 파괴를 먼저 처리한다. */
        static uint32 countLiveNamed( GameObjectManager& objects, const utf8* pName )
        {
            objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
            vector<GameObject*> listObject;
            objects.collectGameObjectsByBaseName( pName, listObject );
            uint32 count = 0;
            for ( const GameObject* pObject : listObject )
            {
                count += pObject->isPendingDestroy() ? 0u : 1u;
            }
            return count;
        }
    };
} // namespace sw::test
