/**
 * @file ComponentFrameSystem.h
 * @brief 컴포넌트 한 종류의 프레임 일을 한 곳에서 한 번에 하는 프레임 시스템의 바탕입니다.
 * @details 컴포넌트가 매 틱 자기 일을 통째로 틱 뒤 큐로 미루면 미룬 일이 컴포넌트 수만큼 쌓이고 순서가 워커 순서가 된다(게임 스레드 일: 물리 질의 · 남의 오브젝트 쓰기 · 소리 · 카메라).
 *          이 바탕을 쓰는 시스템은 프레임마다 틱 뒤 큐에 일 하나를 넣고, 큐가 돌 때 켜진 컴포넌트를 등록 순서로 한 번에 돈다(`GameObjectManager::forEachActiveRegistered`).
 *          첫 컴포넌트의 `onRegister` 가 붙이고(`getOrCreate`) 마지막의 `onUnregister` 가 뗀다(`releaseIfUnused`). 컴포넌트는 `SW_REGISTERED_COMPONENT` 를 적고 틱에서는 자기 칸만 쓴다.
 *          넣은 일은 `FrameSystems` 단계에 있어 `ApplyPrePhysics` 의 틱 뒤 큐에서 그 프레임 틱이 미룬 일보다 앞에 돈다. 그래서 `PostPhysics` · `PostUpdate` 틱의 결과를 같은 프레임에 읽어야 하는 일은
 *          이 바탕이 아니라 Engine 의 씬 서브시스템(`SW_SCENE_SUBSYSTEM`, 단계를 고른다)이다. 언리얼 `UWorldSubsystem` 이 등록받은 목록을 돌고, Mass 처리기가 한 종류를 한 번에 도는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Foundation/Object/ComponentHandle.h"

namespace sw
{
    /**
     * @class ComponentFrameSystem
     * @brief 매니저 하나에 하나씩 붙어 @p TComponent 마다 @p TPass 를 등록 순서로 부르는 프레임 시스템입니다. 파일 머리말 참고.
     * @details 파생 형식(@p TSystem)은 `static constexpr const utf8* kFrameSystemKey` 만 적는다. @p TPass 는 게임 스레드, 틱 밖에서 도는 컴포넌트의 공개 멤버다(테스트도 `runFramePass` 로 부른다).
     */
    template <typename TSystem, typename TComponent, void ( TComponent::*TPass )( GameObjectManager& )>
    class ComponentFrameSystem : public ISceneMainFrameSystem
    {
    public:
        /** @brief 매니저에 붙은 시스템입니다. 없으면 nullptr 입니다. */
        static TSystem* find( const GameObjectManager& manager ) { return manager.findFrameSystem<TSystem>(); }
        /** @brief 매니저의 시스템을 반환합니다. 없으면 붙입니다(게임 스레드, 틱 밖). */
        static TSystem& getOrCreate( GameObjectManager& manager ) { return manager.getOrCreateFrameSystem<TSystem>(); }
        /** @brief @p TComponent 가 하나도 등록되어 있지 않으면 시스템을 뗍니다. */
        static void releaseIfUnused( GameObjectManager& manager ) { manager.removeFrameSystemIfUnused<TSystem, TComponent>(); }

        /** @brief 이번 프레임의 일(`runFramePass`) 하나를 틱 뒤 큐에 넣습니다. */
        void runMain( GameObjectManager& manager, GameSeconds /*deltaTime*/ ) override
        {
            manager.deferFrameSystemPass<TSystem>( []( TSystem& system, GameObjectManager& owner )
            { system.runFramePass( owner ); } );
        }
        /** @brief 틱 뒤 큐에 일을 넣기만 한다 — 씬 데이터를 읽거나 쓰지 않는다. 붙인 순서를 지키려고 게임 스레드에 둔다(레인 안전을 선언하지 않는다). */
        SceneFrameAccess getFrameAccess() const override { return SceneFrameAccess{}; }

        /** @brief 켜진 @p TComponent 마다 @p TPass 를 등록 순서로 부릅니다. 지금 걸음에 들지 않는 시계의 것은 뺍니다. 게임 스레드, 틱 밖(테스트도 부른다). */
        void runFramePass( GameObjectManager& manager )
        {
            const SceneTimeClocks& clocks = manager.getTimeClocks();
            manager.forEachActiveRegistered<TComponent>( _listHandleScratch, [&manager, &clocks]( TComponent& component )
            {
                // 빠른 시계의 추가 걸음에 남의 컴포넌트가 지난 틱의 시간을 다시 쓰지 않게.
                if ( clocks.isSteppedOut( component.getOwner().getTimeClock() ) == false )
                    ( component.*TPass )( manager );
            } );
        }

    private:
        friend TSystem;
        /** @brief @p TSystem 만 물려받습니다 — 다른 형식이 이 바탕을 물려받으면 `deferFrameSystemPass<TSystem>` 이 남의 형식으로 내려 받는다. */
        ComponentFrameSystem() = default;

    private:
        vector<ComponentHandle> _listHandleScratch; ///< 도는 동안의 핸들 사본(재사용 버퍼)
    };
} // namespace sw
