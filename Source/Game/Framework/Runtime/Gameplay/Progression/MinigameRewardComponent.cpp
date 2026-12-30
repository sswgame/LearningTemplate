#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/MinigameRewardComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    MinigameRewardComponent::MinigameRewardComponent( GameObject& owner )
        : Component{ owner }
        , _finishedSubscription{}
    {
    }

    MinigameRewardComponent::~MinigameRewardComponent() = default;

    void MinigameRewardComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( pFlow == nullptr )
            return;
        _finishedSubscription = pFlow->onFinished().add( SW_DELEGATE_METHOD( Delegate<void( const MinigameResult& )>, &MinigameRewardComponent::onMinigameFinished, this ) );
    }

    void MinigameRewardComponent::onEndPlay()
    {
        _finishedSubscription.reset();
        Component::onEndPlay();
    }

    void MinigameRewardComponent::onMinigameFinished( const MinigameResult& result )
    {
        (void)applyResult( result );
    }

    void MinigameRewardComponent::setPlayerRewardTable( GameObjectHandle playerState, vector<MinigameRewardCurrency> listCurrency, vector<MinigameRewardReputation> listReputation, vector<MinigameRewardQuest> listQuest )
    {
        _playerState    = playerState;
        _listCurrency   = std::move( listCurrency );
        _listReputation = std::move( listReputation );
        _listQuest      = std::move( listQuest );
    }

    template <typename T>
    T* MinigameRewardComponent::findOnPlayerState( const MinigameResult& result, const MinigameResultValue& value ) const
    {
        const GameObjectManager* const pManager     = findManager();
        const GameObject* const        pPlayerState = pManager != nullptr ? pManager->resolveGameObject( _playerState ) : nullptr;
        T* const                       pFound       = pPlayerState != nullptr ? pPlayerState->getComponent<T>() : nullptr;
        if ( pFound != nullptr && pFound->isOpen() )
            return pFound;
        SW_LOG_ERROR_ID( "MinigameReward.NoReceiver", "Minigame '%#' result value '%#': the player state object '%#' has no open %# - the reward is dropped", result._minigame.c_str(),
                         value._name.c_str(), pPlayerState != nullptr ? pPlayerState->getName().c_str() : "(none)", T::StaticType()->_name.c_str() );
        return nullptr;
    }

    bool MinigameRewardComponent::applyEffect( const MinigameResult& result, const MinigameResultValue& value, const MinigameRewardEffect& reward )
    {
        static const hashed_string    s_amountName( kAmountName );
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        const AbilityCatalog*         pCatalog = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameReward.NoAbilitySystem", "Minigame '%#' result value '%#': '%#' has no AbilitySystemComponent with an AbilityCatalog - the reward is dropped",
                             result._minigame.c_str(), value._name.c_str(), getOwnerName().c_str() );
            return false;
        }
        const shared_ptr<const AbilityEffectDef> pDef = pCatalog->findEffect( reward._effect.key() );
        if ( pDef == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameReward.UnknownEffect", "Minigame '%#' result value '%#' points at effect '%#', which is not in the AbilityCatalog",
                             result._minigame.c_str(), value._name.c_str(), reward._effect.c_str() );
            return false;
        }
        AbilityEffectSpec effect = pAbility->makeOutgoingSpec( pDef );
        effect.setSetByCallerMagnitude( s_amountName, static_cast<float32>( value._amount ) );
        if ( pAbility->applyEffectSpecToSelf( effect ).isValid() == false )
        {
            SW_LOG_ERROR_ID( "MinigameReward.EffectRejected", "Minigame '%#' result value '%#': effect '%#' was not applied (blocked by the target's tags)", result._minigame.c_str(),
                             value._name.c_str(), reward._effect.c_str() );
            return false;
        }
        return true;
    }

    int64& MinigameRewardComponent::editClaimedAmount( const MinigameResultValue& value )
    {
        for ( MinigameRewardClaim& claim : _listClaim )
        {
            if ( claim._claimKey == value._claimKey && claim._value == value._name )
                return claim._amount;
        }
        _listClaim.push_back( MinigameRewardClaim{ value._claimKey, value._name, 0 } );
        return _listClaim.back()._amount;
    }

    bool MinigameRewardComponent::applyResult( const MinigameResult& result )
    {
        bool bAllApplied = true;
        for ( const MinigameResultValue& reported : result._listValue )
        {
            const bool          bCumulative = reported._claimKey.empty() == false;
            MinigameResultValue value       = reported;
            if ( bCumulative )
            {
                value._amount -= editClaimedAmount( reported );
                if ( value._amount <= 0 )
                    continue; // 모두 준 보상이다
            }
            bool bInTable = false;
            bool bGiven   = false;
            // 표 넷이 같은 줄 고르기를 쓴다. @p apply 는 그 줄의 보상을 주고 주었는지를 돌려준다.
            // 기본 캡처: 배포의 `_appliedCount` 는 static 이라 `this` 를 적으면 쓰지 않는 캡처 경고가 난다.
            const auto applyRows = [&]( const auto& listRow, const auto& apply )
            {
                for ( const auto& reward : listRow )
                {
                    if ( reward._value != value._name )
                        continue;
                    bInTable = true;
                    if ( apply( reward ) )
                    {
                        _appliedCount.add();
                        bGiven = true;
                    }
                    else
                    {
                        bAllApplied = false;
                    }
                }
            };
            applyRows( _listReward, [&]( const MinigameRewardEffect& reward )
            { return applyEffect( result, value, reward ); } );
            applyRows( _listCurrency, [&]( const MinigameRewardCurrency& reward )
            {
                WalletComponent* const pWallet = findOnPlayerState<WalletComponent>( result, value );
                if ( pWallet == nullptr )
                    return false;
                if ( value._amount <= 0 )
                {
                    SW_LOG_ERROR_ID( "MinigameReward.AmountNotPositive", "Minigame '%#' result value '%#' is %# - a currency reward must be above 0", result._minigame.c_str(), value._name.c_str(),
                                     value._amount );
                    return false;
                }
                pWallet->getWallet().add( reward._currency, value._amount );
                return true;
            } );
            const int32 amount = static_cast<int32>( MathUtil::clamp<int64>( value._amount, -MathUtil::kMaxInt32, MathUtil::kMaxInt32 ) );
            applyRows( _listReputation, [&]( const MinigameRewardReputation& reward )
            {
                ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>( result, value );
                if ( pReputation != nullptr )
                    (void)pReputation->requireReputation().changeValue( reward._faction, amount ); // 바뀐 양은 세력 범위가 정한다
                return pReputation != nullptr;
            } );
            applyRows( _listQuest, [&]( const MinigameRewardQuest& reward )
            {
                QuestLogComponent* const pQuestLog = findOnPlayerState<QuestLogComponent>( result, value );
                if ( pQuestLog != nullptr )
                    (void)pQuestLog->requireQuestLog().notify( reward._type, reward._target, amount ); // 그 목표를 세는 퀘스트가 없으면 0 이다
                return pQuestLog != nullptr;
            } );
            if ( bCumulative && bGiven )
                editClaimedAmount( reported ) = reported._amount;
            if ( bInTable )
                continue;
            SW_LOG_ERROR_ID( "MinigameReward.UnknownValue", "Minigame '%#' result value '%#' has no row in the reward tables of '%#' - add a row for it", result._minigame.c_str(),
                             value._name.c_str(), getOwnerName().c_str() );
            bAllApplied = false;
        }
        return bAllApplied;
    }
} // namespace sw
