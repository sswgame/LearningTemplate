#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/MirrorControllerComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    MirrorControllerComponent::MirrorControllerComponent( GameObject& owner )
        : ControllerComponent{ owner }
    {
    }

    void MirrorControllerComponent::produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent )
    {
        outIntent                               = ControlIntent{};
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pSource  = pManager != nullptr ? pManager->resolveGameObject( _source ) : nullptr;
        const PawnComponent* const     pLeader  = pSource != nullptr ? pSource->getComponent<PawnComponent>() : nullptr;
        const SceneComponent* const    pFrom    = pSource != nullptr ? pSource->getPrimarySceneComponent() : nullptr;
        const SceneComponent* const    pTo      = pawn.getOwner().getPrimarySceneComponent();
        const bool                     bPlaced  = pLeader != nullptr && pFrom != nullptr && pTo != nullptr;
        const bool                     bInRange = bPlaced && ( _linkRange <= 0.0f || float3::getDistance( pFrom->getWorldPosition(), pTo->getWorldPosition() ) <= _linkRange );
        _bLinked                                = bInRange ? SW_TRUE : SW_FALSE;
        if ( _bLinked == SW_FALSE )
            return;
        outIntent = pLeader->getIntent();
        outIntent.setViewTick( context._viewTick );
        setControlRotation( outIntent._controlYaw, outIntent._controlPitch );
    }
} // namespace sw
