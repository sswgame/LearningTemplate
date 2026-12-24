#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/ParkGuestComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Client/ParkViewComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"

namespace sw
{
    ParkGuestComponent::ParkGuestComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void ParkGuestComponent::assignGuest( GameObjectHandle gameMode, int32 guestIndex )
    {
        linkGameMode( gameMode );
        _guestIndex = guestIndex;
    }

    void ParkGuestComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const ParkGameModeComponent* pGameMode = findGameMode<ParkGameModeComponent>();
        // 모습을 나눠 주는 공원 뷰는 디렉터와 같은 오브젝트다(공원 뷰가 손님을 세우며 그 오브젝트를 적는다).
        const ParkViewComponent* pParkView = findGameMode<ParkViewComponent>();
        if ( pGameMode == nullptr || pParkView == nullptr )
            return;

        // 같은 그룹의 다른 손님과 함께 읽는다 — 첨자 대신 포인터로(쓰기로 잡히지 않게).
        const vector<ParkGuest>& listGuest = pGameMode->getSimulation().getGuests();
        const bool               bInRange  = VectorUtil::isValidIndex( listGuest, _guestIndex );
        const ParkGuest*         pGuest    = bInRange ? listGuest.data() + _guestIndex : nullptr;
        const bool               bShown    = pGuest != nullptr && pGuest->_state != ParkGuestState::Riding && pGuest->_state != ParkGuestState::Left;
        pMesh->setVisible( bShown );
        if ( bShown == false )
            return;
        pMesh->setZeroOriginPosition( pGuest->_position + float3{ 0.0f, _heightOffset, 0.0f } );
        const shared_ptr<MaterialInstance>& look = pParkView->getGuestLook( ParkViewComponent::computeHappinessBucket( pGuest->getHappiness() ) );
        if ( look != nullptr )
            pMesh->setMaterialInstance( look ); // 같은 모습이면 메시가 거른다
    }
} // namespace sw
