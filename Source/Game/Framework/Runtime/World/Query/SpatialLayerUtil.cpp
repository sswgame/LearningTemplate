#include "pch.h"

#include "Game/Framework/Runtime/World/Query/SpatialLayerUtil.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"

namespace sw
{
    void SpatialLayerUtil::syncEntry( Component& key, const SpatialGridLayerDesc& layer, float32 extent, SlotHandle& inoutEntry )
    {
        GameObjectManager* const    pManager = key.findMutableManager();
        const SceneComponent* const pScene   = key.findOwnerScene();
        const bool                  bReady   = pManager != nullptr && pScene != nullptr && key.isRegistered();
        if ( bReady == false )
            return;
        SceneSpatialGridSubsystem& grid = pManager->getSubsystem<SceneSpatialGridSubsystem>();
        if ( inoutEntry.isValid() )
        {
            grid.setExtent( inoutEntry, extent );
            return;
        }
        grid.requireCellSize( layer, kCellSize );
        inoutEntry = grid.add( layer, key, *pScene, extent );
    }

    void SpatialLayerUtil::removeEntry( GameObjectManager& manager, SlotHandle& inoutEntry )
    {
        manager.getSubsystem<SceneSpatialGridSubsystem>().remove( inoutEntry );
    }
} // namespace sw
