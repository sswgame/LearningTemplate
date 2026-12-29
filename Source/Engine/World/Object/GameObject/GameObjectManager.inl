/**
 * @file GameObjectManager.inl
 * @brief `GameObjectManager` 의 순회 템플릿 몸체입니다. 이 템플릿을 부르는 파일만 포함합니다(타입 핸들 찾기 · 틱 뒤 컴포넌트 작업은 `GameObjectManagerResolve.inl` — 둘 다 부르면 둘 다 포함한다).
 * @details 매니저 헤더를 포함하는 TU 는 400 여 개이고 그중 이 템플릿을 부르는 것은 일부다. 몸체를 헤더에 두면 몸체가 보는 형식(저장소 · 레지스트리 · 범위 · GameObject)의
 *          헤더를 모든 TU 가 다시 읽는다(W-S4 허브 해체, 언리얼 `UWorld` 가 `World.h` 에 템플릿 몸체 대신 앞 선언을 두는 자리).
 *          저장소 순회는 매니저의 형식 지운 몸체(`visitGameObjects` · `visitComponentsOfType`)를 부르므로 저장소 헤더(`GameObjectRegistry.h`)는 읽지 않는다.
 *          포함을 잊으면 clang 은 컴파일에서(`-Werror=undefined-func-template`, `sw_enable_undefined_template_error`), MSVC 는 링크에서 정의 없는 템플릿 심볼로 멈춘다 — 그 이름(`GameObjectManager::forEach…`)이 이 파일을 가리킨다.
 */
#pragma once
#include "Core/Log/Logger.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    template <typename Func>
    void GameObjectManager::forEachGameObject( const SceneIterationKey& /*key*/, Func&& func )
    {
        visitGameObjects( []( void* pContext, GameObject* pTarget )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( pTarget ); }, const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename Func>
    void GameObjectManager::forEachGameObject( const SceneIterationKey& /*key*/, Func&& func ) const
    {
        visitGameObjects( []( void* pContext, GameObject* pTarget )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( static_cast<const GameObject*>( pTarget ) ); },
                          const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename Func>
    void GameObjectManager::forEachComponent( const SceneIterationKey& key, Func&& func )
    {
        forEachGameObject( key, [&func]( GameObject* pVisited )
        {
            pVisited->forEachComponent( func );
        } );
    }

    template <typename Func>
    void GameObjectManager::forEachComponent( const SceneIterationKey& key, Func&& func ) const
    {
        forEachGameObject( key, [&func]( const GameObject* pVisited )
        {
            pVisited->forEachComponent( [&func]( const Component* pComp )
            {
                func( pComp );
            } );
        } );
    }

    template <typename TComponent, typename Func>
    void GameObjectManager::forEachComponentOfType( const SceneIterationKey& /*key*/, Func&& func )
    {
        static_assert( std::is_base_of_v<Component, TComponent>, "TComponent must derive from sw::Component" );
        visitComponentsOfType( TypeCastUtil::findStaticType<TComponent>(), []( void* pContext, Component* pComp )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( static_cast<TComponent*>( pComp ) ); },
                               const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename TComponent, typename Func>
    void GameObjectManager::forEachComponentOfType( const SceneIterationKey& /*key*/, Func&& func ) const
    {
        static_assert( std::is_base_of_v<Component, TComponent>, "TComponent must derive from sw::Component" );
        visitComponentsOfType( TypeCastUtil::findStaticType<TComponent>(), []( void* pContext, Component* pComp )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( static_cast<const TComponent*>( pComp ) ); },
                               const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename Func>
    void GameObjectManager::forEachComponentOfType( const SceneIterationKey& /*key*/, const TypeInfo* pToType, Func&& func )
    {
        visitComponentsOfType( pToType, []( void* pContext, Component* pComp )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( pComp ); }, const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename Func>
    void GameObjectManager::forEachComponentOfType( const SceneIterationKey& /*key*/, const TypeInfo* pToType, Func&& func ) const
    {
        visitComponentsOfType( pToType, []( void* pContext, Component* pComp )
        { ( *static_cast<std::remove_reference_t<Func>*>( pContext ) )( static_cast<const Component*>( pComp ) ); },
                               const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
    }

    template <typename T>
    const T* TickContext::readOther( GameObjectHandle object ) const
    {
        const GameObject* pObject = getManager().resolveGameObject( object );
        return pObject != nullptr ? pObject->getTickSafeComponent<T>() : nullptr;
    }

    template <typename I>
    const I* TickContext::readOtherInterface( GameObjectHandle object ) const
    {
        const GameObject* pObject = getManager().resolveGameObject( object );
        return pObject != nullptr ? pObject->findTickSafeInterface<I>() : nullptr;
    }

    template <typename TSystem, typename... TComponents>
    void GameObjectManager::removeFrameSystemIfUnused()
    {
        static_assert( sizeof...( TComponents ) != 0, "시스템을 쓰는 컴포넌트 형식을 모두 적는다" );
        const ComponentRegistry& registry = getComponentRegistry();
        if ( ( registry.getAll<TComponents>().empty() && ... ) )
            removeFrameSystem<TSystem>();
    }

    template <typename TSystem>
    TSystem& GameObjectManager::acquireFrameSystem()
    {
        TSystem&           system = getOrCreateFrameSystem<TSystem>();
        ISceneFrameSystem& base   = system;
        ++base._userCount;
        return system;
    }

    template <typename TSystem>
    void GameObjectManager::releaseFrameSystem()
    {
        ISceneFrameSystem* pSystem = findFrameSystem<TSystem>();
        if ( pSystem == nullptr )
            return;
        // 배포에서도 막는다. 짝 없는 해제가 0 아래로 감기면 시스템이 다시는 떨어지지 않는다.
        if ( SW_ENSURE( pSystem->_userCount > 0, "releaseFrameSystem without acquireFrameSystem" ) == false )
            return;
        --pSystem->_userCount;
        if ( pSystem->_userCount == 0 )
            removeFrameSystem<TSystem>();
    }

    template <typename T, typename TFunc>
    void GameObjectManager::forEachRegisteredByActivity( vector<ComponentHandle>& inoutListScratch, const bool bActive, TFunc&& func )
    {
        inoutListScratch.clear();
        const ComponentRegistry::View<T> view = getComponentRegistry().getAll<T>();
        for ( size_t index = 0; index < view.size(); ++index )
        {
            inoutListScratch.push_back( view.getHandle( index ) );
        }
        for ( const ComponentHandle handle : inoutListScratch )
        {
            Component* pComponent = resolveComponent( handle );
            if ( pComponent == nullptr || pComponent->isPendingDestroy() || pComponent->isActiveInHierarchy() != bActive )
                continue;
            func( *static_cast<T*>( pComponent ) ); // 목록에는 T 와 그 파생만 든다(`SW_REGISTERED_COMPONENT`)
        }
    }
} // namespace sw
