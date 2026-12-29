#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementRewardComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<AchievementRewardComponent> s_achievementRewardStateRegistration{ "AchievementRewardComponent" };
    } // namespace

    AchievementRewardComponent::AchievementRewardComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    AchievementRewardComponent::~AchievementRewardComponent() = default;

    bool AchievementRewardComponent::claimAchievementReward( const hashed_string& achievementID )
    {
        const PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        const bool                        bReady = pStats != nullptr && pStats->isActive();
        if ( bReady == false || hasClaimedReward( achievementID ) )
            return false;
        const AchievementDef* const pDef       = pStats->findCatalog()->findAchievement( achievementID );
        const bool                  bHasReward = pDef != nullptr && pDef->_rewardItem.empty() == false;
        if ( bHasReward == false || pStats->requireAchievements().isUnlocked( achievementID ) == false )
            return false;
        IItemCollector* const pBag = IItemCollector::findForTarget( getOwner() );
        if ( pBag == nullptr || pBag->receiveItem( pDef->_rewardItem, pDef->_rewardCount ) != ItemGrantResult::Granted )
            return false;
        _listClaimed.push_back( achievementID );
        return true;
    }

    bool AchievementRewardComponent::hasClaimedReward( const hashed_string& achievementID ) const
    {
        return VectorUtil::contains( _listClaimed, achievementID );
    }

    void AchievementRewardComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
