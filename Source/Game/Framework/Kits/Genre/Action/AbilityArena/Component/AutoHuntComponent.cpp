#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/AutoHuntComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<AutoHuntComponent> s_autoHuntStateRegistration{ "AutoHuntComponent" };
    } // namespace

    AutoHuntComponent::AutoHuntComponent( GameObject& owner )
        : Component{ owner }
        , _bOn{ SW_FALSE }
        , _bAnchored{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AutoHuntComponent::setOn( bool bOn )
    {
        if ( bOn == false )
        {
            stop( AutoHuntStopReason::Manual );
            return;
        }
        const GameObjectManager* const pManager = findManager();
        if ( pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return;
        _bOn           = SW_TRUE;
        _bAnchored     = SW_FALSE;
        _stopReason    = AutoHuntStopReason::None;
        _refusedPickup = GameObjectHandle{};
    }

    void AutoHuntComponent::stop( AutoHuntStopReason reason )
    {
        if ( _bOn == SW_FALSE )
            return;
        _bOn        = SW_FALSE;
        _bAnchored  = SW_FALSE;
        _stopReason = reason;
    }

    void AutoHuntComponent::applyPlayerInput( bool bToggle, bool bAction, float32 moveAmount )
    {
        if ( bToggle )
        {
            setOn( _bOn == SW_FALSE );
            return;
        }
        const bool bManual = bAction || moveAmount > _manualMoveThreshold;
        if ( bManual )
            stop( AutoHuntStopReason::Manual );
    }

    bool AutoHuntComponent::isInLeash( const float3& position ) const
    {
        return _bAnchored == SW_FALSE || float3::getDistance( _anchor, position ) <= _leashRadius;
    }

    void AutoHuntComponent::updateHunt( Blackboard& blackboard, GameObjectManager& manager, const GameObject* pBagOwner, const float3& position, bool bAlive )
    {
        blackboard.clearValue( PickupComponent::kPositionKey );
        blackboard.clearValue( PickupComponent::kDistanceKey );
        if ( _bOn == SW_FALSE )
            return;
        if ( bAlive == false )
        {
            stop( AutoHuntStopReason::Died );
            return;
        }
        if ( _bAnchored == SW_FALSE )
        {
            _anchor    = position;
            _bAnchored = SW_TRUE;
        }
        if ( isInLeash( position ) == false )
        {
            stop( AutoHuntStopReason::OutOfRange );
            return;
        }
        if ( pBagOwner == nullptr )
            return;
        const PickupComponent::Search search{ _anchor, position, _leashRadius, _pickupReach };
        if ( PickupComponent::collectNearest( blackboard, manager, *pBagOwner, search, _refusedPickup ) == false )
            stop( AutoHuntStopReason::BagFull );
    }

    void AutoHuntComponent::onWorldOriginShifted( const float3& delta )
    {
        if ( _bAnchored == SW_TRUE )
            _anchor = _anchor + delta;
    }
} // namespace sw
