#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"

#include "Core/Base/Constants.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    HeistTargetComponent::HeistTargetComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server ) // 접근 방식 · 고용은 월드 플래그다
    {
    }

    int32 HeistTargetComponent::computeScore( const GameFlags& flags, const vector<HeistPreparation>& listPreparation, const FlagName& approach )
    {
        int32 score = 0;
        for ( const HeistPreparation& preparation : listPreparation )
        {
            const bool bApplies = preparation._approach.isValid() == false || preparation._approach == approach;
            if ( bApplies && flags.hasFlag( preparation._flag ) )
                score += preparation._score;
        }
        return score;
    }

    int32 HeistTargetComponent::computeCrewScore( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, const FlagName& approach )
    {
        int32 score = 0;
        for ( const HeistCrewMember& member : listCrew )
        {
            const bool bApplies = member._approach.isValid() == false || member._approach == approach;
            if ( bApplies && flags.hasFlag( member._flag ) )
                score += member._score;
        }
        return score;
    }

    int64 HeistTargetComponent::computePlayerTake( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, int64 take )
    {
        int64 remaining = take;
        for ( const HeistCrewMember& member : listCrew )
        {
            if ( flags.hasFlag( member._flag ) )
                remaining -= take * member._sharePercent / constant::ratio::kPercent<int64>;
        }
        return remaining > 0 ? remaining : 0; // 고용 상한을 지나지 않고 플래그만 세운 데이터가 음수를 만들지 않게
    }

    HeistHireResult HeistTargetComponent::hireMember( GameFlags& flags, Wallet& wallet, const hashed_string& currency, const vector<HeistCrewMember>& listCrew,
                                                      const FlagName& member, int32 maxSharePercent )
    {
        const HeistCrewMember* pCandidate = nullptr;
        for ( const HeistCrewMember& crew : listCrew )
        {
            if ( crew._flag == member )
                pCandidate = &crew;
        }
        if ( pCandidate == nullptr )
            return HeistHireResult::UnknownMember;
        if ( flags.hasFlag( member ) )
            return HeistHireResult::AlreadyHired;
        int32 sharePercent = pCandidate->_sharePercent;
        for ( const HeistCrewMember& crew : listCrew )
        {
            if ( flags.hasFlag( crew._flag ) == false )
                continue;
            if ( crew._role == pCandidate->_role )
                return HeistHireResult::RoleTaken;
            sharePercent += crew._sharePercent;
        }
        if ( sharePercent > maxSharePercent )
            return HeistHireResult::ShareOverLimit;
        if ( pCandidate->_cost > 0 && wallet.trySpend( currency, pCandidate->_cost ) == false )
            return HeistHireResult::NotEnoughMoney;
        flags.setFlag( member );
        return HeistHireResult::Hired;
    }

    bool HeistTargetComponent::onVolumeActivated( const GameObject& activator )
    {
        GameStateComponent* const pWorld  = GameStateComponent::findOpen( getOwner().getManager() );
        GameObject* const         pPlayer = resolveMutableActivator( activator );
        if ( pWorld == nullptr || pPlayer == nullptr )
            return false;
        GameFlags& flags = pWorld->getFlags();
        for ( const HeistApproach& approach : _listApproach )
        {
            if ( flags.hasFlag( approach._flag ) == false )
                continue;
            // 돈을 줄 곳이 없으면 아무것도 바꾸지 않는다
            WalletComponent* const pWallet    = _take > 0 ? WalletComponent::findForObject( getOwner().getManager(), *pPlayer ) : nullptr;
            const bool             bCannotPay = pWallet == nullptr || _currency.empty();
            if ( _take > 0 && bCannotPay )
            {
                SW_LOG_ERROR_ID( "Heist.CannotPay", "Heist target '%#' pays a take but has no currency or the player has no wallet - nothing happens", getOwnerName().c_str() );
                return false;
            }
            ++_attemptCount;
            const int32            score    = computeScore( flags, _listPreparation, approach._flag ) + computeCrewScore( flags, _listCrew, approach._flag );
            const bool             bSuccess = score >= approach._difficulty;
            const utf8*            pSource  = getOwnerName().c_str();
            vector<GameActionCall> listCall;
            (void)PlayerConditions::compileCalls( bSuccess ? approach._successActions : approach._failActions, pSource, listCall ); // 틀린 호출은 오류 로그가 알린다
            if ( bSuccess == false )
                flags.setFlag( approach._flag, 0 ); // 다시 계획해야 한다
            else if ( pWallet != nullptr )
                (void)pWallet->getWallet().add( _currency, computePlayerTake( flags, _listCrew, _take ) ); // 몫이 0 이면 add 가 그대로 둔다
            PlayerConditions::invokeForPlayer( *pPlayer, getOwner().getManager(), listCall );
            return bSuccess;
        }
        return false;
    }
} // namespace sw
