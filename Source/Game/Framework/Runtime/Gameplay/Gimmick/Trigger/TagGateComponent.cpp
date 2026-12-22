#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/TagGateComponent.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    TagGateComponent::TagGateComponent()
        : _bStaysOpen{ SW_TRUE }
        , _bPlanar{ SW_FALSE }
        , _bOpen{ SW_FALSE }
        , _listTagged{}
    {
    }

    void TagGateComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 세이브나 핫 리로드로 열린 채 돌아왔으면 몸을 꺼 둔다.
        GameObject* pOwner = getOwner();
        if ( _bOpen == SW_TRUE && pOwner != nullptr )
            GimmickUtil::setBodyActive( *pOwner, false, this );
    }

    void TagGateComponent::onStateApplied( bool /*bRestored*/ )
    {
        if ( GameObject* const pOwner = getOwner() )
            GimmickUtil::setBodyActive( *pOwner, _bOpen == SW_FALSE, this );
    }

    void TagGateComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &TagGateComponent::stepOnce );
    }

    void TagGateComponent::stepOnce()
    {
        GameObject*              pOwner           = getOwner();
        const GameObjectManager* pManager         = findManager();
        const SceneComponent*    pScene           = findOwnerScene();
        const bool               bCannotCheckDoor = pManager == nullptr || pScene == nullptr || ( _bOpen == SW_TRUE && _bStaysOpen == SW_TRUE ) || _requiredTags.getTagCount() == 0;
        if ( bCannotCheckDoor )
            return;
        const float3 center = pScene->getWorldPosition();
        const uint64 selfID = pOwner->getObjectID();
        // 요구 태그를 가진 것만 태그 색인에서 받는다(씬을 훑지 않는다).
        pManager->getTagIndex().findObjectsWithTags( _requiredTags, _listTagged );
        const bool bQualified = ContainerUtil::containsIf( _listTagged, [this, &center, selfID]( const GameObject* pObject )
        {
            const SceneComponent* pOther       = pObject->getPrimarySceneComponent();
            const bool            bOtherActive = pObject->getObjectID() != selfID && pObject->isActiveInHierarchy();
            if ( pOther == nullptr || bOtherActive == false )
                return false; // 꺼진 것(주운 열쇠 · 풀에 돌아간 것)은 앞에 서 있지 않다
            float3 offset = pOther->getWorldPosition() - center;
            if ( _bPlanar )
                offset._z = 0.0f;
            return offset.getLength() <= _openRadius;
        } );
        if ( bQualified == ( _bOpen == SW_TRUE ) )
            return;
        _bOpen = bQualified ? SW_TRUE : SW_FALSE;
        GimmickUtil::setBodyActive( *pOwner, bQualified == false, this );
    }
} // namespace sw
