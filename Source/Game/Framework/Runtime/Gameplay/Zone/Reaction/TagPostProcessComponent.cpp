#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/TagPostProcessComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

namespace sw
{
    TagPostProcessComponent::TagPostProcessComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TagPostProcessComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<ZoneSystem>();
    }

    void TagPostProcessComponent::onUnregister( GameObjectManager& manager )
    {
        // 화면이 남지 않게 덧칠을 먼저 뺀다.
        applyToDirectors( manager, 0.0f );
        _weight = 0.0f;
        manager.releaseFrameSystem<ZoneSystem>();
        Component::onUnregister( manager );
    }

    void TagPostProcessComponent::updateScreen( GameObjectManager& manager, float32 deltaTime )
    {
        const AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        const bool                          bTagged  = pAbility != nullptr && _tag.isValid() && pAbility->getOwnedTagCounts().hasMatchingTag( _tag );
        const bool                          bOn      = bTagged || _pulseLeft > 0.0f;
        _pulseLeft                                   = MathUtil::max( 0.0f, _pulseLeft - MathUtil::max( 0.0f, deltaTime ) );
        // 시간이 0 이면 바로 닿는다 — 0 으로 나누지 않는다.
        const float32 fadeTime = ( bOn ? _fadeInTime : _fadeOutTime ).toSecondsFloat32();
        const float32 target   = bOn ? 1.0f : 0.0f;
        _weight                = fadeTime > 0.0f ? MathUtil::moveToward( _weight, target, MathUtil::max( 0.0f, deltaTime ) / fadeTime ) : target;
        applyToDirectors( manager, _weight );
    }

    void TagPostProcessComponent::applyToDirectors( GameObjectManager& manager, float32 weight ) const
    {
        const GameObject&      ownerObject = getOwner();
        const GameObjectHandle owner       = ownerObject.getHandle();
        for ( CameraDirectorComponent* pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            pDirector->setPostProcessOverlay( getHandle(), _postProcess, pDirector->getTarget() == owner ? weight : 0.0f );
        }
    }
} // namespace sw
