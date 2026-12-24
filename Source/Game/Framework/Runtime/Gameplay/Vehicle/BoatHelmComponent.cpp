#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/BoatHelmComponent.h"

#include "Core/Log/LogOnce.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    BoatHelmComponent::BoatHelmComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    BoatHelmInput BoatHelmComponent::toHelmInput( const ControlIntent& intent, const float3& boatForward )
    {
        const float2  localMove = intent.computeLocalMove( boatForward );
        BoatHelmInput input{};
        input._throttle = localMove._y;
        input._rudder   = localMove._x;
        return input;
    }

    void BoatHelmComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _anchorIndex = PawnComponent::findOwnerButton( *this, _anchorButton );
    }

    void BoatHelmComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent*  pPawn      = getOwner().getComponent<PawnComponent>();
        BoatComponent*        pBoat      = getOwner().getComponent<BoatComponent>();
        const SceneComponent* pRoot      = findOwnerScene();
        const bool            bBoatReady = pPawn != nullptr && pBoat != nullptr && pRoot != nullptr;
        if ( bBoatReady == false )
        {
            SW_LOG_ERROR_ONCE_ID( "BoatHelm.MissingParts", "'%#' has a BoatHelmComponent without a pawn, a Boat component or a scene component - the helm steers nothing",
                                  getOwnerName().c_str() );
            return;
        }
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pRoot->getWorldMatrix() );
        pBoat->setHelmInput( toHelmInput( pPawn->getIntent(), forward ) );
        if ( pPawn->getIntent().wasTriggered( _anchorIndex ) )
            pBoat->setAnchorDown( pBoat->isAnchorDown() == false );
    }
} // namespace sw
