#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/CommanderComponent.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"

namespace sw
{
    namespace
    {
        /** @brief @p manager 에서 이름이 @p name 인 오브젝트의 자리입니다. 없거나 자리가 없으면 nullopt 입니다. */
        optional<float3> findNamedPosition( const GameObjectManager& manager, const string& name )
        {
            const GameObject* const     pObject = manager.findGameObjectByName( hashed_string{ name.c_str() } );
            const SceneComponent* const pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                return nullopt;
            return pScene->getWorldPosition();
        }
    } // namespace

    CommanderComponent::CommanderComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void CommanderComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &CommanderComponent::stepOnce );
    }

    void CommanderComponent::stepOnce()
    {
        if ( _supportWait.isActive() )
            (void)_supportWait.update( GameSeconds{ kTickInterval.toSecondsFloat32() } );
    }

    bool CommanderComponent::orderSquad( int32 squad, const string& targetName )
    {
        GameObjectManager* const pManager = getOwner().getMutableManager();
        if ( pManager == nullptr )
            return false;
        const optional<float3> target = findNamedPosition( *pManager, targetName );
        if ( target.has_value() == false )
            return false;
        vector<ComponentHandle> listScratch;
        int32                   orderedCount = 0;
        pManager->forEachActiveRegistered<BattleSoldierComponent>( listScratch, [this, squad, &target, &orderedCount]( BattleSoldierComponent& soldier )
        {
            const bool bOrdered = soldier.getTeam() == _team && soldier.getSquad() == squad;
            if ( bOrdered == false || soldier.isAlive() == false )
                return;
            soldier.orderMove( *target );
            ++orderedCount;
        } );
        return orderedCount > 0;
    }

    bool CommanderComponent::callSupport( const string& targetName )
    {
        GameObjectManager* const pManager = getOwner().getMutableManager();
        if ( pManager == nullptr || _supportWait.isActive() )
            return false;
        const optional<float3> target = findNamedPosition( *pManager, targetName );
        if ( target.has_value() == false )
            return false;
        GameObject* const     pSupport = PrefabCache::spawnInScene( *pManager, _supportPrefab.path(), SpawnLifetime::Persistent );
        SceneComponent* const pScene   = pSupport != nullptr ? pSupport->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        pScene->setWorldPosition( *target );
        _supportWait.start( _supportCooldown );
        ++_supportCount;
        return true;
    }
} // namespace sw
