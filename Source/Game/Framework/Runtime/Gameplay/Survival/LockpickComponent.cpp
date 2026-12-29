#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/LockpickComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

namespace sw
{
    namespace
    {
        struct LockpickComponentInternal
        {
            static constexpr Radians kTurnRange = Radians::fromDegrees( 180.0f ); ///< 이 각도만큼 어긋나면 전혀 돌지 않는다

            /** @brief 각도 @p angle 에서 자물쇠가 도는 비율(0 ~ 1)입니다. 1 이면 열립니다. */
            static float32 computeTurnRatio( Radians angle, Radians sweetAngle, Radians tolerance )
            {
                const float32 miss = MathUtil::max( 0.0f, MathUtil::abs( ( angle - sweetAngle ).radians() ) - tolerance.radians() );
                return MathUtil::clamp( 1.0f - miss / LockpickComponentInternal::kTurnRange.radians(), 0.0f, 1.0f );
            }
        };
    } // namespace

    bool LockpickState::attempt( Radians sweetAngle, Radians tolerance, int32 pickDurability )
    {
        if ( _bOpen == SW_TRUE )
            return false;
        const float32 ratio = LockpickComponentInternal::computeTurnRatio( _angle, sweetAngle, tolerance );
        if ( ratio >= 1.0f )
        {
            _lastRatio = ratio;
            _bOpen     = SW_TRUE;
            return false;
        }
        const bool bWorse = ratio < _lastRatio;
        if ( bWorse )
        {
            _direction = -_direction;
            _step      = MathUtil::max( tolerance, _step * 0.5f ); // 창(폭 2·tolerance)을 건너뛰지 않는 걸음까지만 줄인다
        }
        _lastRatio = ratio;
        _angle     = Radians::fromRadians( MathUtil::clamp( ( _angle + _direction * _step ).radians(), -kAngleLimit.radians(), kAngleLimit.radians() ) );
        ++_wear;
        if ( _wear < pickDurability )
            return false;
        _wear = 0;
        return true;
    }

    LockpickComponent::LockpickComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void LockpickComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&LockpickComponent::handleUsed>( *this );
        showState();
    }

    void LockpickComponent::onStateApplied( bool /*bRestored*/ )
    {
        showState();
    }

    bool LockpickComponent::tryPick( const GameObject& user )
    {
        if ( _state._bOpen == SW_TRUE )
        {
            const bool bPending = _state._bRewarded == SW_FALSE;
            if ( bPending )
                giveReward( user );
            showState();
            return bPending;
        }
        InventoryComponent* const pBag = InventoryComponent::findForUser( user );
        if ( pBag == nullptr || pBag->countItem( _pickItem.key() ) <= 0 )
        {
            SW_LOG_WARNING_ID( "Lockpick.NoPick", "'%#' cannot pick '%#': no '%#' in its bag", user.getName().c_str(), getOwnerName().c_str(), _pickItem.c_str() );
            return false;
        }
        const bool bBroke = _state.attempt( _sweetAngle, _tolerance, _pickDurability );
        if ( bBroke && InventoryComponent::payFromUser( user, _pickItem.key(), 1 ) == false )
            SW_LOG_WARNING_ID( "Lockpick.BrokenPickKept", "'%#' keeps a broken pick: it could not be taken from the bag", user.getName().c_str() );
        if ( _state._bOpen == SW_TRUE )
            giveReward( user );
        showState();
        return true;
    }

    void LockpickComponent::giveReward( const GameObject& user )
    {
        if ( _rewardItem.empty() )
        {
            _state._bRewarded = SW_TRUE;
            return;
        }
        InventorySlot reward{};
        reward._itemID                  = _rewardItem.key();
        reward._count                   = _rewardCount;
        IItemCollector* const pReceiver = IItemCollector::findForTarget( user );
        if ( pReceiver == nullptr || pReceiver->receiveStack( reward ) != ItemGrantResult::Granted )
        {
            SW_LOG_WARNING_ID( "Lockpick.RewardKept", "'%#' keeps its reward: '%#' could not take %# x%#", getOwnerName().c_str(), user.getName().c_str(), _rewardItem.c_str(), _rewardCount );
            return;
        }
        _state._bRewarded = SW_TRUE;
    }

    void LockpickComponent::showState()
    {
        GimmickUtil::setBodyActive( getOwner(), _state._bOpen == SW_FALSE, this );
        // 더 할 일이 없으면 상호작용을 끈다(열렸지만 보상이 남았으면 켜 둔다).
        InteractableComponent* const pInteractable = getOwner().getComponent<InteractableComponent>();
        const bool                   bSpent        = _state._bOpen == SW_TRUE && _state._bRewarded == SW_TRUE;
        if ( pInteractable != nullptr && bSpent )
            pInteractable->setEnabled( false );
    }
} // namespace sw
