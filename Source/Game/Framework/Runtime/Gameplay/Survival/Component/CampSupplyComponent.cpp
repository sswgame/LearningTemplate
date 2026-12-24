#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/CampSupplyComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

namespace sw
{
    CampSupplyComponent::CampSupplyComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local )
    {
    }

    int32 CampSupplyComponent::computeSupply( int32 stored, int32 storedDay, int32 day, int32 dailyUse )
    {
        const int64 used = static_cast<int64>( MathUtil::max( 0, day - storedDay ) ) * dailyUse;
        return static_cast<int32>( MathUtil::max( int64{ 0 }, stored - used ) );
    }

    CampMorale CampSupplyComponent::computeMorale( int32 supply, int32 dailyUse, int32 goodDays )
    {
        if ( supply <= 0 )
            return CampMorale::Empty;
        return supply >= static_cast<int64>( dailyUse ) * goodDays ? CampMorale::Good : CampMorale::Low;
    }

    int32 CampSupplyComponent::getSupply() const
    {
        return computeSupply( _stored, _storedDay, GameStateComponent::readDay( getOwner().getManager() ), _dailyUse );
    }

    int32 CampSupplyComponent::getMoraleIndex() const
    {
        return static_cast<int32>( computeMorale( getSupply(), _dailyUse, _goodDays ) );
    }

    bool CampSupplyComponent::onVolumeActivated( const GameObject& activator )
    {
        const InventoryComponent* const pBag  = InventoryComponent::findForUser( activator );
        const int32                     count = pBag != nullptr ? pBag->countItem( _item ) : 0;
        if ( count <= 0 || InventoryComponent::payFromUser( activator, _item, count ) == false )
            return false;
        _stored    = getSupply() + count * _supplyPerItem;
        _storedDay = GameStateComponent::readDay( getOwner().getManager() );
        return true;
    }
} // namespace sw
