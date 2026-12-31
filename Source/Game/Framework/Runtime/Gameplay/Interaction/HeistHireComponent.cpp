/**
 * @file HeistHireComponent.cpp
 * @brief 강도 동료를 고용하는 볼륨입니다. 비용 · 역할 · 몫은 목표(`HeistTargetComponent`)의 동료 목록이 듭니다.
 */
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HeistHireComponent
     * @brief 활성자가 들어오면 `_target` 목표의 `_member` 동료를 고용합니다. 고용했을 때만 진입 동작(`_onEnter`)이 돕니다.
     * @details 거절(이미 고용 · 같은 역할 · 몫 상한 · 돈 부족 · 이미 턴 목표)은 아무것도 바꾸지 않습니다. 다시 시도할 수 있게 `_bOnce` 를 끄고 둡니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Heist Hire", Tooltip = "Hires one crew member of a heist target for money" )
    class HeistHireComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit HeistHireComponent( GameObject& owner );
        ~HeistHireComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Heist", DisplayName = "Target", Tooltip = "Object with the HeistTargetComponent that lists the crew" )
        GameObjectHandle _target{};
        PROPERTY( FlagUse = "ReadSet", Category = "Heist", DisplayName = "Member", Tooltip = "Flag of the crew member to hire" )
        FlagName _member{};
    };

    HeistHireComponent::HeistHireComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server ) // 고용은 월드 플래그다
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
        (void)LocalPlayerNotificationUtil::post( *pPlayer, refusal, Duration::fromSeconds( 3 ), UINotificationType::Info );
        return false;
    }
} // namespace sw

#include "HeistHireComponent.cpp.gen.inl"
