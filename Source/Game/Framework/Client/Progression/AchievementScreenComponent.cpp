#include "pch.h"

#include "Game/Framework/Client/Progression/AchievementScreenComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementRewardComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    AchievementScreenComponent::AchievementScreenComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _openIndex{}
    {
        setCanEverTick( true );
    }

    AchievementScreenComponent::~AchievementScreenComponent() = default;

    void AchievementScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openButton.empty() == false )
            _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
    }

    void AchievementScreenComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void AchievementScreenComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( AchievementScreenComponent& component, GameObjectManager& )
        { (void)component.openAchievements(); } );
    }

    bool AchievementScreenComponent::openAchievements()
    {
        UISubsystem* const                pUI    = game::findSubsystem<UISubsystem>();
        const PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        const bool                        bReady = pUI != nullptr && pStats != nullptr && pStats->isActive();
        if ( bReady == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &AchievementScreenComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &AchievementScreenComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void AchievementScreenComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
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
                                    .addInteger( "percent", MathUtil::roundToInt<int32>( tracker.computeProgress( achievement ) * kPercentScale ) )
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
            outListRow.push_back( PanelRow{ claim, achievement._id, hashed_string( "claimReward" ) } );
        }
    }

    bool AchievementScreenComponent::pickAchievementRow( int32 row )
    {
        AchievementRewardComponent* const pReward = getOwner().getComponent<AchievementRewardComponent>();
        vector<PanelRow>                  listRow;
        populateRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pReward == nullptr || bInRange == false )
            return false;
        const PanelRow& panelRow = listRow[static_cast<size_t>( row )];
        return panelRow._command.empty() == false && RowPanelScreen::runCommand( *this, panelRow._command, panelRow._id, panelRow._argument );
    }

    bool AchievementScreenComponent::claimReward( const hashed_string& id, int32 /*argument*/ )
    {
        AchievementRewardComponent* const pReward = getOwner().getComponent<AchievementRewardComponent>();
        return pReward != nullptr && pReward->claimAchievementReward( id );
    }

    void AchievementScreenComponent::handleRow( int32 row )
    {
        (void)pickAchievementRow( row ); // 거절되면(가방이 참) 다시 만든 줄에 받기 줄이 남는다
    }
} // namespace sw
