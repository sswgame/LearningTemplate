/**
 * @file AchievementScreenComponent.cpp
 * @brief 업적 목록 · 진행 화면을 여는 클라이언트 컴포넌트입니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementRewardComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AchievementScreenComponent
     * @brief 업적마다 그림 · 이름 · 진행률 · 설명 줄을 보이고, 풀렸는데 안 받은 보상에는 받기 줄을 붙입니다. 받기는 같은 오브젝트의 `AchievementRewardComponent` 가 합니다.
     */
    REFLECT( Category = "UI", DisplayName = "Achievement Screen", Tooltip = "Opens the achievement list of the player" )
    class AchievementScreenComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AchievementScreenComponent );

        explicit AchievementScreenComponent( GameObject& owner );
        ~AchievementScreenComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 업적 화면을 엽니다. 이미 열렸거나 통계가 없는 게임이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openAchievements();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickAchievementRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. 첫 줄은 푼 수입니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "AchievementScreen.Open", Tooltip = "Whether the achievement screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 업적 id 다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Achievement Row", Tooltip = "Claim the reward of the achievement id" )
        bool claimReward( const hashed_string& id, int32 argument );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

    AchievementScreenComponent::AchievementScreenComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( true );
    }

    AchievementScreenComponent::~AchievementScreenComponent() = default;

    void AchievementScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setCanEverTick( PawnComponent::findOwnerButton( *this, _openButton ).has_value() );
    }

    void AchievementScreenComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    void AchievementScreenComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _openButton ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( AchievementScreenComponent& component, GameObjectManager& )
        { (void)component.openAchievements(); } );
    }

    bool AchievementScreenComponent::openAchievements()
    {
        UISubsystem* const                pUI    = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const PlayerStatsSubsystem* const pStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        const bool                        bReady = pUI != nullptr && pStats != nullptr && pStats->isActive();
        if ( bReady == false || isScreenOpen() )
            return false;
        _screen = RowPanelScreen::openOwned<&AchievementScreenComponent::populateRows>( *pUI, _panelDocument.path(), *this );
        return _screen.isHeld();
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

    bool AchievementScreenComponent::pickAchievementRow( int32 row )
    {
        return RowPanelScreen::pressRow<&AchievementScreenComponent::populateRows>( *this, row );
    }

    bool AchievementScreenComponent::claimReward( const hashed_string& id, int32 /*argument*/ )
    {
        AchievementRewardComponent* const pReward = getOwner().getComponent<AchievementRewardComponent>();
        return pReward != nullptr && pReward->claimAchievementReward( id );
    }
} // namespace sw

#include "AchievementScreenComponent.cpp.gen.inl"
