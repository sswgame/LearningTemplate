#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/RemoveStacksOnJumpComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

namespace sw
{
    RemoveStacksOnJumpComponent::RemoveStacksOnJumpComponent( GameObject& owner )
        : Component{ owner }
        , _bWasGrounded{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void RemoveStacksOnJumpComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<ZoneSystem>();
    }

    void RemoveStacksOnJumpComponent::onUnregister( GameObjectManager& manager )
    {
        manager.releaseFrameSystem<ZoneSystem>();
        Component::onUnregister( manager );
    }

    void RemoveStacksOnJumpComponent::updateRemoveStacksOnJump()
    {
        const CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>();
        AbilitySystemComponent* const             pAbility    = getOwner().getComponent<AbilitySystemComponent>();
        if ( pController == nullptr || pAbility == nullptr )
            return;
        const bool bGrounded = pController->isGrounded();
        const bool bJumped   = _bWasGrounded == SW_TRUE && bGrounded == false && pController->getVelocity()._y > 0.0f;
        _bWasGrounded        = bGrounded ? SW_TRUE : SW_FALSE;
        const bool bBlocked  = _blockedTag.isValid() && pAbility->getOwnedTagCounts().hasMatchingTag( _blockedTag );
        if ( bJumped == false || bBlocked )
            return;
        const ActiveEffectHandle handle = pAbility->findActiveEffectByID( _effect.key() );
        if ( handle.isValid() && pAbility->removeActiveEffect( handle, _stacksPerJump ) )
            ++_escapeCount;
    }
} // namespace sw
