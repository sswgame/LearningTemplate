#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    HoldingCellComponent::HoldingCellComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false ); // 가둔 쪽이 있는 동안만 켠다
    }

    void HoldingCellComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setCanEverTick( _listCaptive.empty() == false ); // 가둔 채 되살아났다
    }

    void HoldingCellComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( HoldingCellComponent& component, GameObjectManager& manager )
        { component.holdCaptives( manager ); } );
    }

    bool HoldingCellComponent::confine( GameObject& who )
    {
        const SceneComponent* pCell     = findOwnerScene();
        SceneComponent*       pWho      = who.getPrimarySceneComponent();
        const bool            bUnplaced = pCell == nullptr || pWho == nullptr;
        if ( bUnplaced || getCaptiveCount() >= _capacity )
            return false;
        pWho->setWorldPosition( pCell->getWorldPosition() );
        VectorUtil::addUnique( _listCaptive, who.getHandle() );
        setCanEverTick( true );
        return true;
    }

    int32 HoldingCellComponent::open()
    {
        const int32 count = getCaptiveCount();
        _listCaptive.clear();
        setCanEverTick( false );
        return count;
    }

    void HoldingCellComponent::holdCaptives( GameObjectManager& manager )
    {
        const SceneComponent* pCell = findOwnerScene();
        if ( pCell == nullptr )
            return;
        const float3 center = pCell->getWorldPosition();
        (void)VectorUtil::removeIf( _listCaptive, [this, &manager, &center]( const GameObjectHandle& captive )
        {
            GameObject*     pWho   = manager.resolveGameObject( captive );
            SceneComponent* pScene = pWho != nullptr ? pWho->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                return true;
            if ( float3::getDistance( center, pScene->getWorldPosition() ) > _radius )
                pScene->setWorldPosition( center );
            return false;
        } );
        setCanEverTick( _listCaptive.empty() == false );
    }
} // namespace sw
