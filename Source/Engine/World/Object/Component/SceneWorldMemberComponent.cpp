#include "pch.h"

#include "Engine/World/Object/Component/SceneWorldMemberComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    void SceneWorldMemberComponent::assign( GameObject& object, string_view worldName )
    {
        SceneWorldMemberComponent* pMember = object.getComponent<SceneWorldMemberComponent>();
        if ( pMember == nullptr )
            pMember = object.addComponent<SceneWorldMemberComponent>();
        if ( pMember != nullptr )
            pMember->setWorldName( worldName );
    }
} // namespace sw
