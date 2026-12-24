#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

namespace sw
{
    BarricadeComponent::BarricadeComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void BarricadeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::listenCompleted<&BarricadeComponent::handleUsed>( *this );
        showState();
    }

    void BarricadeComponent::onStateApplied( bool /*bRestored*/ )
    {
        showState();
    }

    bool BarricadeComponent::buildOrRepair( const GameObject& worker )
    {
        const bool bBuilt = isBuilt();
        if ( bBuilt && _damageTaken <= 0.0f )
            return false;
        if ( _materialCount > 0 )
        {
            InventoryComponent* pBag  = InventoryComponent::findForUser( worker ); // 실제 플레이어의 가방은 조종자에 있다
            const bool          bPaid = pBag != nullptr && pBag->isOpen() && pBag->requireInventory().consumeItem( _material, _materialCount );
            if ( bPaid == false )
            {
                SW_LOG_WARNING_ID( "Barricade.NoMaterial", "'%#' cannot work on '%#': it needs %# x%# in its bag", worker.getName().c_str(), getOwnerName().c_str(), _material.c_str(),
                                   _materialCount );
                return false;
            }
        }
        if ( bBuilt )
        {
            repair( _repairAmount );
        }
        else
        {
            _bBuilt      = SW_TRUE;
            _damageTaken = 0.0f;
            showState();
        }
        return true;
    }

    void BarricadeComponent::damage( float32 amount )
    {
        _damageTaken = MathUtil::min( _maxHealth, _damageTaken + amount );
        showState();
    }

    void BarricadeComponent::repair( float32 amount )
    {
        DepletingValue::take( _damageTaken, amount );
        _pileHeight = 0.0f;
        showState();
    }

    void BarricadeComponent::showState()
    {
        GimmickUtil::setBodyActive( getOwner(), isStanding(), this );
    }
} // namespace sw
