#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/GroupCameraComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    GroupCameraComponent::GroupCameraComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void GroupCameraComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( GroupCameraComponent& self )
        { self.follow(); } );
    }

    optional<GroupFraming> GroupCameraComponent::computeFraming( const vector<float3>& listPosition, float32 freeExtent, float32 zoomPerMeter, float32 maxZoom )
    {
        if ( listPosition.empty() )
            return nullopt;
        float3 low  = listPosition.front();
        float3 high = listPosition.front();
        for ( const float3& position : listPosition )
        {
            low  = float3{ MathUtil::min( low._x, position._x ), MathUtil::min( low._y, position._y ), MathUtil::min( low._z, position._z ) };
            high = float3{ MathUtil::max( high._x, position._x ), MathUtil::max( high._y, position._y ), MathUtil::max( high._z, position._z ) };
        }
        const float32          extent = MathUtil::max( high._x - low._x, high._z - low._z ) * 0.5f;
        optional<GroupFraming> framing{ std::in_place };
        framing->_focus = ( low + high ) * 0.5f;
        framing->_zoom  = MathUtil::clamp( 1.0f + MathUtil::max( 0.0f, extent - freeExtent ) * zoomPerMeter, 1.0f, maxZoom );
        return framing;
    }

    void GroupCameraComponent::follow()
    {
        GameObjectManager* const pManager = findMutableManager();
        SceneComponent* const    pCamera  = getOwner().getPrimarySceneComponent();
        if ( pManager == nullptr || pCamera == nullptr )
            return;
        vector<float3> listPosition;
        for ( const PawnComponent* pPawn : pManager->getComponentRegistry().getAll<PawnComponent>() )
        {
            const SceneComponent* pRoot   = pPawn->findOwnerScene();
            const bool            bPlayer = PawnComponent::findPlayerIndex( pPawn->getAutoPossess() ).has_value();
            const bool            bShown  = pRoot != nullptr && pPawn->getOwner().isActiveInHierarchy();
            if ( bPlayer && bShown )
                listPosition.push_back( pRoot->getWorldPosition() );
        }
        const optional<GroupFraming> framing = computeFraming( listPosition, _freeExtent, _zoomPerMeter, _maxZoom );
        if ( framing.has_value() == false )
            return;
        _zoom = framing->_zoom;
        pCamera->setWorldPosition( framing->_focus + _offset * framing->_zoom );
    }
} // namespace sw
