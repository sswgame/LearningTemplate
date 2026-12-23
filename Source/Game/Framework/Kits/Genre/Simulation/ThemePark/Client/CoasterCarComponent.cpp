#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/CoasterCarComponent.h"

#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"

namespace sw
{
    CoasterCarComponent::CoasterCarComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void CoasterCarComponent::assignCar( GameObjectHandle gameMode, int32 coasterIndex, int32 carIndex )
    {
        linkGameMode( gameMode );
        _coasterIndex = coasterIndex;
        _carIndex     = carIndex;
    }

    void CoasterCarComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh              = getOwner().getComponent<MeshComponent>();
        const bool     bMissingCarContext = pMesh == nullptr || _carIndex < 0;
        if ( bMissingCarContext )
            return;
        const ParkGameModeComponent* pGameMode = findGameMode<ParkGameModeComponent>();
        const CoasterTrain*          pTrain    = pGameMode != nullptr ? pGameMode->findCoasterTrain( _coasterIndex ) : nullptr;
        if ( pTrain == nullptr )
            return;
        const CoasterTrackFrame frame = pTrain->getCarFrame( static_cast<uint32>( _carIndex ), _carSpacing );
        pMesh->setZeroOriginPosition( frame._position );
        pMesh->setLocalRotation( OrientationUtil::computeEulerFromForwardUp( frame._forward, frame._up ) );
    }
} // namespace sw
