#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatSystem.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

namespace sw
{
    VehicleSeatSystem::VehicleSeatSystem()
        : _listHandleScratch{}
    {
    }

    VehicleSeatSystem* VehicleSeatSystem::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<VehicleSeatSystem>();
    }

    VehicleSeatSystem& VehicleSeatSystem::getOrCreate( GameObjectManager& manager )
    {
        return manager.getOrCreateFrameSystem<VehicleSeatSystem>();
    }

    void VehicleSeatSystem::releaseIfUnused( GameObjectManager& manager )
    {
        manager.removeFrameSystemIfUnused<VehicleSeatSystem, VehicleSeatComponent>();
    }

    void VehicleSeatSystem::runMain( GameObjectManager& manager, GameSeconds /*deltaTime*/ )
    {
        // 이 일은 `ApplyPrePhysics` 비우기의 맨 앞에서 돈다 — 지난 프레임 `PostPhysics` 틱이 잰 값을 이번 프레임 카메라 계산(`ApplyPostPhysics`) 앞에 건다.
        manager.deferFrameSystemPass<VehicleSeatSystem>( []( VehicleSeatSystem& system, GameObjectManager& owner )
        { system.runFramePass( owner ); } );
    }

    SceneFrameAccess VehicleSeatSystem::getFrameAccess() const
    {
        // 감사: 틱 뒤 큐에 일을 넣을 뿐이다. 붙인 순서를 지키려고 게임 스레드에 둔다(레인 안전을 선언하지 않는다).
        return SceneFrameAccess{};
    }

    void VehicleSeatSystem::runFramePass( GameObjectManager& manager )
    {
        manager.forEachActiveRegistered<VehicleSeatComponent>( _listHandleScratch, [&manager]( VehicleSeatComponent& seat )
        { seat.applyPendingRide( manager ); } );
    }
} // namespace sw
