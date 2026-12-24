#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

namespace sw
{
    void LawPursuitComponent::update( GameObjectManager& manager, int32 lawmanCount, const float3& targetPosition, bool bSeen )
    {
        const SceneComponent* pPost = findOwnerScene();
        if ( pPost == nullptr )
            return;
        _sentCount = 0;
        for ( const hashed_string& unitName : _listUnit )
        {
            GameObject* pUnit = manager.findGameObjectByName( unitName );
            if ( pUnit == nullptr || pUnit->getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact ) )
                continue; // 쓰러진 추적자는 그 자리에 남고 다음 예비가 나간다
            const bool bOut = pUnit->isActiveSelf();
            if ( _sentCount >= lawmanCount )
            {
                if ( bOut )
                    pUnit->setActive( false );
                continue;
            }
            ++_sentCount;
            SceneComponent*           pScene    = pUnit->getPrimarySceneComponent();
            StealthObserverComponent* pObserver = pUnit->getComponent<StealthObserverComponent>();
            const bool                bMissing  = pScene == nullptr || pObserver == nullptr;
            const bool                bTell     = bOut == false || bSeen;
            if ( bMissing || bTell == false )
                continue;
            if ( bOut == false )
            {
                pScene->setWorldPosition( pPost->getWorldPosition() );
                pUnit->setActive( true );
            }
            pObserver->chase( targetPosition );
        }
    }
} // namespace sw
