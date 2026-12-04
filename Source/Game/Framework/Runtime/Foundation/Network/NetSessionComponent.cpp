#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Network/NetSessionComponent.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"

#include "Game/Framework/Runtime/Foundation/GameFrameworkSceneIterationAccess.h"

namespace sw
{
    void NetSessionComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 넷 링크는 이 컴포넌트의 월드(오브젝트 매니저)에 올라 있다. 전역 세션을 찾지 않는다(가상 서버 하니스는 한 프로세스에 월드가 여럿이다).
        GameObject*         pOwner   = getOwner();
        GameObjectManager*  pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        const NetLinkValue* pLink    = SceneNetLinkSubsystem::findBoundFor( *this );
        if ( pManager == nullptr || pLink == nullptr )
            return; // 혼자 하는 게임 - 복제할 상대가 없다
        onNetSessionBegin( *pLink, *pManager, GameFrameworkSceneIterationAccess::getKey() );
    }
} // namespace sw
