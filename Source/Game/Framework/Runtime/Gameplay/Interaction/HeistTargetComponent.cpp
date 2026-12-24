#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    HeistTargetComponent::HeistTargetComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local )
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
            ++_attemptCount;
            const bool             bSuccess = computeScore( flags, _listPreparation, approach._flag ) >= approach._difficulty;
            const utf8*            pSource  = getOwnerName().c_str();
            vector<GameActionCall> listCall;
            PlayerConditions::compileCalls( bSuccess ? approach._successActions : approach._failActions, pSource, listCall );
            if ( bSuccess == false )
                flags.setFlag( approach._flag, 0 ); // 다시 계획해야 한다
            PlayerConditions::invokeForPlayer( *pPlayer, &getOwner().getManager(), listCall );
            return bSuccess;
        }
        return false;
    }
} // namespace sw
