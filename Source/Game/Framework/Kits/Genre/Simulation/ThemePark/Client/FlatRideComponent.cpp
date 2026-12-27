#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/FlatRideComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"

namespace sw
{
    FlatRideComponent::FlatRideComponent( GameObject& owner )
        : GameComponent{ owner }
        , _angle{ 0.0f }
        , _transform{}
    {
    }

    void FlatRideComponent::assignRide( GameObjectHandle gameMode, int32 rideIndex, float32 spin, float32 startAngle )
    {
        linkGameMode( gameMode );
        _rideIndex = rideIndex;
        _spin      = spin;
        _angle     = startAngle;
    }

    void FlatRideComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _spin == 0.0f )
            return;
        if ( _transform.isTargetAlive() == false && _transform.tryLink( getOwner().getComponent<MeshComponent>() ) == false )
            return;
        const ParkGameModeComponent* pGameMode = findGameMode<ParkGameModeComponent>();
        if ( pGameMode == nullptr )
            return;
        const vector<ParkRide>& listRide = pGameMode->getSimulation().getRides();
        const bool              bInRange = VectorUtil::isValidIndex( listRide, _rideIndex );
        const ParkRide*         pRide    = bInRange ? listRide.data() + _rideIndex : nullptr;
        if ( pRide == nullptr || pRide->_listRider.empty() )
            return;
        _angle = MathUtil::wrapAngle( _angle + _spin * context.getDeltaTime().count() ); // 감지 않으면 오래 돌수록 float 자리가 모자라 회전이 끊긴다
        _transform.setLocalRotation( float3{ 0.0f, _angle, 0.0f } );
    }
} // namespace sw
