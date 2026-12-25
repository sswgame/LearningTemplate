#include "pch.h"

#include "Engine/World/Object/Component/SubLevelMemberComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    void SubLevelMemberComponent::assign( GameObject& object, string_view worldName )
    {
        SubLevelMemberComponent* pMember = object.getComponent<SubLevelMemberComponent>();
        if ( pMember == nullptr )
            pMember = object.addComponent<SubLevelMemberComponent>();
        if ( pMember != nullptr )
            pMember->setWorldName( worldName );
    }
} // namespace sw
