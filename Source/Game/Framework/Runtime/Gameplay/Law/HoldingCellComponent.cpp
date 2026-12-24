#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"

namespace sw
{
    namespace
    {
        struct HoldingCellComponentInternal
        {
            /** @brief 열린 가방입니다. 가방이 없는 몸(몬스터)은 nullptr 입니다. */
            static Inventory* findBag( GameObject& object )
            {
                InventoryComponent* pBag = object.getComponent<InventoryComponent>();
                return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
            }
        };
    } // namespace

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

    bool HoldingCellComponent::capture( CustodyState& custody, GameObject& who, const hashed_string& regionID )
    {
        if ( custody.capture( who.getObjectID(), regionID ) == false )
            return false;
        if ( confine( who ) )
            return true;
        (void)custody.release( who.getObjectID() );
        return false;
    }

    bool HoldingCellComponent::escort( GameObject& prisoner, float32 deltaTime ) const
    {
        const SceneComponent* pCell = findOwnerScene();
        SceneComponent*       pWho  = prisoner.getPrimarySceneComponent();
        if ( pCell == nullptr || pWho == nullptr )
            return false;
        const float3  position = pWho->getWorldPosition();
        const float3  toCell   = pCell->getWorldPosition() - position;
        const float32 distance = toCell.getLength();
        if ( distance <= _radius )
            return true;
        const float32 step = MathUtil::min( distance, _escortSpeed * deltaTime );
        pWho->setWorldPosition( position + toCell * ( step / distance ) );
        return distance - step <= _radius;
    }

    bool HoldingCellComponent::jail( CustodyState& custody, GameObject& prisoner )
    {
        if ( custody.findStage( prisoner.getObjectID() ) != CustodyStage::Arrested )
            return false;
        Inventory* const pBag    = HoldingCellComponentInternal::findBag( prisoner );
        Inventory* const pLocker = HoldingCellComponentInternal::findBag( getOwner() );
        const bool       bSearch = pBag != nullptr && pLocker != nullptr;
        const bool       bTaken  = bSearch && _belongingsOwner.isValid() && _belongingsOwner != prisoner.getHandle();
        if ( bTaken || confine( prisoner ) == false )
            return false;
        (void)custody.imprison( prisoner.getObjectID() ); // 위에서 체포 상태를 보았다
        if ( bSearch )
        {
            CustodyState::transferBelongings( *pBag, *pLocker );
            _belongingsOwner = prisoner.getHandle();
        }
        return true;
    }

    bool HoldingCellComponent::release( const GameObject& who )
    {
        const GameObjectHandle handle    = who.getHandle();
        const bool             bReleased = VectorUtil::removeIf( _listCaptive, [handle]( const GameObjectHandle& captive )
                    { return captive == handle; } ) != 0;
        setCanEverTick( _listCaptive.empty() == false );
        return bReleased;
    }

    void HoldingCellComponent::returnBelongings( GameObject& prisoner )
    {
        Inventory* const pBag    = HoldingCellComponentInternal::findBag( prisoner );
        Inventory* const pLocker = HoldingCellComponentInternal::findBag( getOwner() );
        const bool       bBoth   = pBag != nullptr && pLocker != nullptr;
        if ( bBoth == false || _belongingsOwner != prisoner.getHandle() )
            return;
        CustodyState::transferBelongings( *pLocker, *pBag );
        _belongingsOwner = GameObjectHandle{};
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
