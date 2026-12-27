#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HeistHireComponent.h"

#include "Core/Base/Duration.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

namespace sw
{
    HeistHireComponent::HeistHireComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local )
    {
    }

    bool HeistHireComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const    pManager = findMutableManager();
        GameObject* const           pPlayer  = resolveMutableActivator( activator );
        GameObject* const           pObject  = pManager != nullptr ? pManager->resolveGameObject( _target ) : nullptr;
        const HeistTargetComponent* pTarget  = pObject != nullptr ? pObject->getComponent<HeistTargetComponent>() : nullptr;
        GameStateComponent* const   pWorld   = GameStateComponent::findOpen( pManager );
        WalletComponent* const      pWallet  = pPlayer != nullptr ? WalletComponent::findForObject( pManager, *pPlayer ) : nullptr;
        const bool                  bNoCrew  = pTarget == nullptr || pWorld == nullptr;
        if ( bNoCrew || pWallet == nullptr )
        {
            SW_LOG_ERROR_ID( "Heist.HireNotReady", "Heist hire '%#' needs a heist target, a game state and a player wallet - nobody is hired", getOwnerName().c_str() );
            return false;
        }
        string refusal;
        if ( pTarget->hasFired() )
        {
            refusal = SW_LOCALIZED_MESSAGE( "Heist", "HireJobDone" ).str(); // 끝난 목표의 동료는 고용해도 쓸 데가 없다
        }
        else
        {
            const HeistHireResult result = pTarget->hire( pWorld->getFlags(), pWallet->getWallet(), _member );
            if ( result == HeistHireResult::Hired )
                return true;
            if ( result == HeistHireResult::UnknownMember )
            {
                SW_LOG_ERROR_ID( "Heist.UnknownMember", "Heist hire '%#' names '%#' which its target does not list", getOwnerName().c_str(), _member.getString() );
                return false;
            }
            refusal = LocalizedText::makeEnumKey( result );
        }
        (void)LocalPlayerNotificationUtil::post( *pPlayer, refusal, Duration::fromSeconds( 3 ), PlayerNotificationType::Info );
        return false;
    }
} // namespace sw
