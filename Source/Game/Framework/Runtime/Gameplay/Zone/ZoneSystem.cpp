#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/RemoveStacksOnJumpComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/TagPostProcessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneContactComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

namespace sw
{
    namespace
    {
        struct ZoneSystemInternal
        {
            /**
             * @brief 꺼진(비활성) 지역 컴포넌트 @p T 가 든 대상을 모두 내보냅니다(`releaseOccupants`). 켜진 것만 도는 길은 꺼진 볼륨을 건너뛰기만 해 안의 대상이
             *        다시 켤 때까지 "안" 으로 남았다 — 언리얼 콜리전 끔 → EndOverlap · Godot `monitoring` 끔과 같게 나간다. 다시 켜지면 다음 갱신에서 진입한다.
             */
            template <typename T>
            static void releaseInactive( GameObjectManager& manager, vector<ComponentHandle>& inoutScratch )
            {
                inoutScratch.clear();
                const ComponentRegistry::View<T> view = manager.getComponentRegistry().getAll<T>();
                for ( size_t index = 0; index < view.size(); ++index )
                {
                    inoutScratch.push_back( view.getHandle( index ) );
                }
                for ( const ComponentHandle handle : inoutScratch )
                {
                    Component* pComponent     = manager.resolveComponent( handle );
                    const bool bAliveInactive = pComponent != nullptr && pComponent->isPendingDestroy() == false && pComponent->isActiveInHierarchy() == false;
                    if ( bAliveInactive == false )
                        continue;
                    static_cast<T*>( pComponent )->releaseOccupants( manager ); // 레지스트리는 정확히 T 로 오른 것만 담는다
                }
            }
        };
    } // namespace

    ZoneSystem::ZoneSystem()
        : _listHandleScratch{}
    {
    }

    ZoneSystem* ZoneSystem::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<ZoneSystem>();
    }

    ZoneSystem& ZoneSystem::getOrCreate( GameObjectManager& manager )
    {
        return manager.getOrCreateFrameSystem<ZoneSystem>();
    }

    void ZoneSystem::releaseIfUnused( GameObjectManager& manager )
    {
        // 모듈을 내리면 컴포넌트가 먼저 지워진다 — 마지막 지역 컴포넌트가 떠날 때 떼므로 매니저에 이 타입이 남지 않는다(`ISceneFrameSystem` 의 약속).
        const ComponentRegistry& registry = manager.getComponentRegistry();
        const bool               bUnused  = registry.getAll<ZoneVolumeComponent>().empty() && registry.getAll<ZoneContactComponent>().empty() && registry.getAll<RemoveStacksOnJumpComponent>().empty() &&
                             registry.getAll<TagPostProcessComponent>().empty();
        if ( bUnused )
            manager.removeFrameSystem<ZoneSystem>();
    }

    void ZoneSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        // 일은 시스템을 붙잡지 않고 매니저에서 다시 찾는다 — 큐가 돌기 전에 마지막 지역 컴포넌트가 떠나 시스템이 떨어졌을 수 있다.
        GameObjectManager* pManager = &manager;
        manager.deferPostTick( [pManager, deltaTime]()
        {
            ZoneSystem* pSystem = find( *pManager );
            if ( pSystem != nullptr )
                pSystem->runFramePass( *pManager, deltaTime );
        } );
    }

    SceneFrameAccess ZoneSystem::getFrameAccess() const
    {
        // 감사: 틱 뒤 큐에 일을 넣을 뿐이다. 큐 넣기는 틱 워커도 하는 일이지만 붙인 순서를 지키려고 게임 스레드에 둔다(레인 안전을 선언하지 않는다).
        return SceneFrameAccess{};
    }

    void ZoneSystem::runFramePass( GameObjectManager& manager, GameSeconds deltaTime )
    {
        if ( deltaTime > GameSeconds{} )
        {
            ZoneSystemInternal::releaseInactive<ZoneVolumeComponent>( manager, _listHandleScratch );
            ZoneSystemInternal::releaseInactive<ZoneContactComponent>( manager, _listHandleScratch );
            manager.forEachActiveRegistered<ZoneVolumeComponent>( _listHandleScratch, [&manager, deltaTime]( ZoneVolumeComponent& volume )
            { volume.updateZone( manager, deltaTime.count() ); } );
            manager.forEachActiveRegistered<ZoneContactComponent>( _listHandleScratch, [&manager, deltaTime]( ZoneContactComponent& contact )
            { contact.updateContacts( manager, deltaTime.count() ); } );
        }
        manager.forEachActiveRegistered<RemoveStacksOnJumpComponent>( _listHandleScratch, []( RemoveStacksOnJumpComponent& escape )
        { escape.updateRemoveStacksOnJump(); } );
        // 화면 반응은 이번 프레임 볼륨 · 접촉이 건 태그를 본다(일시정지면 가중치가 그대로다).
        manager.forEachActiveRegistered<TagPostProcessComponent>( _listHandleScratch, [&manager, deltaTime]( TagPostProcessComponent& screen )
        { screen.updateScreen( manager, deltaTime.count() ); } );
    }
} // namespace sw
