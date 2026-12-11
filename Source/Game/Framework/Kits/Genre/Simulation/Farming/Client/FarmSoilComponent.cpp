#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Client/FarmSoilComponent.h"

#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Client/FarmFieldViewComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"

namespace sw
{
    FarmSoilComponent::FarmSoilComponent()
    {
        setCanEverTick( true );
    }

    void FarmSoilComponent::assignTile( GameObjectHandle gameMode, int32 tileIndex )
    {
        linkGameMode( gameMode );
        _tileIndex = tileIndex;
    }

    void FarmSoilComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject*    pOwner = getOwner();
        MeshComponent* pMesh  = pOwner != nullptr ? pOwner->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        const FarmGameModeComponent* pGameMode = findGameMode<FarmGameModeComponent>();
        // 모습을 나눠 주는 밭 뷰는 디렉터와 같은 오브젝트다(밭 뷰가 칸을 세우며 그 오브젝트를 적는다).
        const FarmFieldViewComponent* pFieldView = findGameMode<FarmFieldViewComponent>();
        if ( pGameMode == nullptr || pFieldView == nullptr )
            return;
        const FarmField&     field = pGameMode->getField();
        const optional<int2> cell  = field.getTopology().findCell( _tileIndex ); // 칸을 아직 받지 않았거나(-1) 밭이 줄었으면 없음
        if ( cell.has_value() == false )
            return;
        const FarmTile* pTile = field.findTile( cell->_x, cell->_y );
        if ( pTile == nullptr )
            return;
        const int32                         soilState = pTile->_bTilled == SW_FALSE ? 0 : ( pTile->_bWatered != SW_FALSE ? 2 : 1 );
        const shared_ptr<MaterialInstance>& look      = pFieldView->getSoilLook( soilState );
        if ( look != nullptr )
            pMesh->setMaterialInstance( look ); // 같은 모습이면 메시가 거른다
    }
} // namespace sw
