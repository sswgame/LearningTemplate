#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"

namespace sw
{
    bool GameplayAuthorityInfo::hasAuthority( GameplayAuthority authority, const GameObjectManager& manager )
    {
        if ( authority == GameplayAuthority::Local )
            return true;
        // 서버 판정 — 클라이언트 월드도 같은 계약으로 진입을 내지만 일하지 않는다(서버가 낸 결과를 복제로 받는다).
        return manager.getSubsystem<SceneNetContextSubsystem>().hasAuthority();
    }

    GameObjectManager* GameplayAuthorityInfo::findServerWorld( const ActionContext& context )
    {
        const GameObject* const  pTarget  = context._world.find<ActionTargetContextKey>();
        GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getMutableManager() : nullptr;
        const bool               bServer  = pManager != nullptr && hasAuthority( GameplayAuthority::Server, *pManager );
        return bServer ? pManager : nullptr;
    }
} // namespace sw
