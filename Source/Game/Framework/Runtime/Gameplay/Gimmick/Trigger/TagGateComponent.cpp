#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/TagGateComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    TagGateComponent::TagGateComponent( GameObject& owner )
        : Component{ owner }
        , _bStaysOpen{ SW_TRUE }
        , _bPlanar{ SW_FALSE }
        , _bOpen{ SW_FALSE }
        , _taggedList{}
    {
    }

    void TagGateComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 세이브나 핫 리로드로 열린 채 돌아왔으면 몸을 꺼 둔다.
        GameObject& owner = getOwner();
        if ( _bOpen == SW_TRUE )
            GimmickUtil::setBodyActive( owner, false, this );
    }

    void TagGateComponent::onStateApplied( bool /*bRestored*/ )
    {
        GimmickUtil::setBodyActive( getOwner(), _bOpen == SW_FALSE, this );
    }

    void TagGateComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &TagGateComponent::stepOnce );
    }

    void TagGateComponent::stepOnce()
    {
        GameObject&              owner            = getOwner();
        const GameObjectManager* pManager         = findManager();
        const SceneComponent*    pScene           = findOwnerScene();
        const bool               bCannotCheckDoor = pManager == nullptr || pScene == nullptr || ( _bOpen == SW_TRUE && _bStaysOpen == SW_TRUE ) || _requiredTags.getTagCount() == 0;
        if ( bCannotCheckDoor )
            return;
        const optional<float32> nearest    = GimmickUtil::findNearestTaggedDistance( *pManager, _requiredTags, pScene->getWorldPosition(), owner.getObjectID(), _bPlanar, _taggedList );
        const bool              bQualified = nearest.has_value() && *nearest <= _openRadius;
        if ( bQualified == ( _bOpen == SW_TRUE ) )
            return;
        _bOpen = bQualified ? SW_TRUE : SW_FALSE;
        GimmickUtil::setBodyActive( owner, bQualified == false, this );
    }
} // namespace sw
