#include "pch.h"

#include "Game/Framework/Client/Progression/AchievementScreenComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementRewardComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    AchievementScreenComponent::AchievementScreenComponent( GameObject& owner )
        : ButtonRowPanelComponent{ owner }
    {
    }

    AchievementScreenComponent::~AchievementScreenComponent() = default;

    bool AchievementScreenComponent::openAchievements()
    {
        UISubsystem* const                pUI    = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        const bool                        bReady = pUI != nullptr && pStats != nullptr && pStats->isActive();
        if ( bReady == false || hasOpenScreen() )
            return false;
        return openPanelScreen<&AchievementScreenComponent::populateRows>( *pUI, *this );
    }

    void AchievementScreenComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->isActive() == false )
            return;
        const AchievementTracker&               tracker         = pStats->requireAchievements();
        const vector<AchievementDef>&           listAchievement = pStats->findCatalog()->getAchievements();
        const AchievementRewardComponent* const pReward         = getOwner().getComponent<AchievementRewardComponent>();

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 선행 업적 · 보상 아이템은 데이터의 id 그대로다.
        outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "Achievement", "Count" ).addInteger( "unlocked", tracker.getUnlockedCount() ).addInteger( "total", static_cast<int64>( listAchievement.size() ) ).str() } );
        for ( const AchievementDef& achievement : listAchievement )
        {
            const bool bUnlocked = tracker.isUnlocked( achievement._id );
            if ( achievement._bHidden && bUnlocked == false )
            {
                outListRow.push_back( PanelRow{ string( SW_LOCKEYREF( "Achievement", "Hidden" ) ), achievement._id } );
                continue;
            }
            const bool     bClaimed = pReward != nullptr && pReward->hasClaimedReward( achievement._id );
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "Achievement", "Row" )
                                    .addKey( "name", achievement._name.c_str() )
                                    .addInteger( "percent", MathUtil::roundToInt<int32>( tracker.computeProgress( achievement ) * constant::ratio::kPercent<float64> ) )
                                    .addKey( "description", achievement._description.c_str() )
                                    .str() );
            if ( achievement._previousID.empty() == false && tracker.isUnlocked( achievement._previousID ) == false )
                listPart.push_back( SW_LOCALIZED_MESSAGE( "Achievement", "After" ).addText( "previous", achievement._previousID.c_str() ).str() );
            if ( bClaimed )
                listPart.push_back( SW_LOCKEYREF( "Achievement", "Claimed" ) );
            PanelRow row{ LocalizedMessage::join( "   ", listPart ), achievement._id };
            row._iconPath = achievement._icon.path();
            outListRow.push_back( std::move( row ) );
            const bool bClaimable = bUnlocked && bClaimed == false && achievement._rewardItem.empty() == false && pReward != nullptr;
            if ( bClaimable == false )
                continue;
            const string claim = SW_LOCALIZED_MESSAGE( "Achievement", "Claim" ).addText( "item", achievement._rewardItem.c_str() ).addInteger( "count", achievement._rewardCount ).str();
            outListRow.push_back( PanelRow{ claim, achievement._id, hashed_string( SW_FUNCTION_NAME_TEXT( AchievementScreenComponent, claimReward ) ) } );
        }
    }

    bool AchievementScreenComponent::claimReward( const hashed_string& id, int32 /*argument*/ )
    {
        AchievementRewardComponent* const pReward = getOwner().getComponent<AchievementRewardComponent>();
        return pReward != nullptr && pReward->claimAchievementReward( id );
    }
} // namespace sw
