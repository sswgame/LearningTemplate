#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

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
            static void releaseInactive( GameObjectManager& manager, vector<ComponentHandle>& inoutScratchList )
            {
                manager.forEachInactiveRegistered<T>( inoutScratchList, [&manager]( T& zone )
                { zone.releaseOccupants( manager ); } );
            }

            /** @brief 목록의 형식이 하나도 등록되어 있지 않으면 시스템을 뗍니다(`GameObjectManager::removeFrameSystemIfUnused` 에 목록을 펼쳐 넘긴다). */
            template <typename... TComponents>
            static void removeIfUnused( GameObjectManager& manager, ZoneSystem::ComponentList<TComponents...> /*list*/ )
            {
                manager.removeFrameSystemIfUnused<ZoneSystem, TComponents...>();
            }
        };
    } // namespace

    ZoneSystem::ZoneSystem()
        : _handleScratchList{}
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
        ZoneSystemInternal::removeIfUnused( manager, ZoneComponents{} );
    }

    void ZoneSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        manager.deferFrameSystemPass<ZoneSystem>( [deltaTime]( ZoneSystem& system, GameObjectManager& owner )
        { system.runFramePass( owner, deltaTime ); } );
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
            ZoneSystemInternal::releaseInactive<ZoneVolumeComponent>( manager, _handleScratchList );
            ZoneSystemInternal::releaseInactive<ZoneContactComponent>( manager, _handleScratchList );
            manager.forEachActiveRegistered<ZoneVolumeComponent>( _handleScratchList, [&manager, deltaTime]( ZoneVolumeComponent& volume )
            { volume.updateZone( manager, deltaTime.count() ); } );
            manager.forEachActiveRegistered<ZoneContactComponent>( _handleScratchList, [&manager, deltaTime]( ZoneContactComponent& contact )
            { contact.updateContacts( manager, deltaTime.count() ); } );
        }
        manager.forEachActiveRegistered<RemoveStacksOnJumpComponent>( _handleScratchList, []( RemoveStacksOnJumpComponent& escape )
        { escape.updateRemoveStacksOnJump(); } );
        // 화면 반응은 이번 프레임 볼륨 · 접촉이 건 태그를 본다(일시정지면 가중치가 그대로다).
        manager.forEachActiveRegistered<TagPostProcessComponent>( _handleScratchList, [&manager, deltaTime]( TagPostProcessComponent& screen )
        { screen.updateScreen( manager, deltaTime.count() ); } );
    }
} // namespace sw
