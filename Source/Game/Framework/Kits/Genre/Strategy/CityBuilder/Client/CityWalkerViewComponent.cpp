#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityWalkerViewComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

namespace sw
{
    CityWalkerViewComponent::CityWalkerViewComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void CityWalkerViewComponent::assignWalker( GameObjectHandle gameMode, int32 walkerIndex )
    {
        linkGameMode( gameMode );
        _walkerIndex = walkerIndex;
    }

    void CityWalkerViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const CityBuilderGameModeComponent* pGameMode = findGameMode<CityBuilderGameModeComponent>();
        const CityViewComponent*            pCityView = findGameMode<CityViewComponent>(); // 디렉터와 같은 오브젝트다
        const bool                          bOpen     = pGameMode != nullptr && pGameMode->isStarted();
        if ( bOpen == false || pCityView == nullptr )
            return; // 열린 판의 도시만 읽는다
        // 같은 그룹의 다른 일꾼과 함께 읽는다 — 첨자 대신 포인터로(쓰기로 잡히지 않게).
        const vector<CityWalker>& listWalker = pGameMode->getCity().getWalkers();
        const bool                bShown     = VectorUtil::isValidIndex( listWalker, _walkerIndex );
        pMesh->setVisible( bShown );
        if ( bShown == false )
            return;
        const CityWalker& walker   = listWalker.data()[_walkerIndex];
        const float2      position = CitySimulation::computeWalkerPosition( walker );
        pMesh->setZeroOriginPosition( float3{ position._x, _height, position._y } );
        const shared_ptr<MaterialInstance>& look = pCityView->findWalkerLook( walker );
        if ( look != nullptr )
            pMesh->setMaterialInstance( look ); // 같은 모습이면 메시가 거른다
    }
} // namespace sw
