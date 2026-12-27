/**
 * @file FarmLifeGameModeComponent.h
 * @brief 농장 생활 디렉터 — 채집 · 낚시 · 층 광산 · 가공 장치 · 목축 · 마을 복구 · 연애와 가족 · 과수 · 편지함 · 축제 품평회를 씬의 지점(`FarmInteractionPointComponent`)에 잇는다. 규칙은 `FarmLifeState` 다.
 * @details 농장 디렉터(`FarmGameModeComponent`)와 같은 오브젝트의 뒤에 붙인다. 버튼은 농장 디렉터가 읽어 여기로 넘긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeState.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FarmGameModeComponent;
    class FarmInteractionPointComponent;
    enum class LifeSkillKind : uint8;
    class Inventory;

    /**
     * @class FarmLifeGameModeComponent
     * @brief 지점에서의 행동 · 선물 · 손에 든 것 · 하루 넘김(가축 · 가족)을 진행합니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Life Game Mode", Tooltip = "Runs foraging, fishing, the mine, machines, animals, village projects and the family" )
    class SW_KIT_API FarmLifeGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "FLIF" };
        static constexpr int32           kNoItemQuality = -1; ///< `findItemQuality` 가 가방에 없는 아이템에 내는 값

        explicit FarmLifeGameModeComponent( GameObject& owner );
        ~FarmLifeGameModeComponent() override;

        /** @brief @p position 에서 가장 가까운 지점을 씁니다. 한 일이 있으면 true 입니다. */
        bool interact( const float3& position );
        /** @brief 가까운 마을 사람에게 손에 든 것을 줍니다. 곁에 아무도 없으면 음식은 먹습니다. */
        bool gift( const float3& position );
        /** @brief 손에 든 것을 가방의 다음 아이템으로 바꿉니다. */
        void cycleHeld();

        FUNCTION( Watch = "FarmLife.HeldItem", Tooltip = "Item id held for gifting" )
        hashed_string getHeldItem() const { return _state._heldItem; }
        FUNCTION( Watch = "FarmLife.ItemCount", Tooltip = "Count in the bag of the item named by key" )
        int32 findItemCount( const hashed_string& itemID ) const;
        FUNCTION( Watch = "FarmLife.FishPhase", Tooltip = "TimedReactionPhase name of the fishing line (Open while a fish bites)" )
        TimedReactionPhase getFishPhase() const { return _state._fishLine.getPhase(); }
        FUNCTION( Watch = "FarmLife.FishCaught", Tooltip = "Fish caught this game" )
        int32 getFishCaught() const { return _state._fishCaught; }
        FUNCTION( Watch = "FarmLife.Foraged", Tooltip = "Forage picked this game" )
        int32 getForagedCount() const { return _state._foragedCount; }
        FUNCTION( Watch = "FarmLife.MineFloor", Tooltip = "Mine floor the farmer is on (0 outside)" )
        int32 getMineFloor() const { return _state._mineFloor; }
        FUNCTION( Watch = "FarmLife.MineDeepest", Tooltip = "Deepest mine floor reached" )
        int32 getMineDeepest() const { return _state._mineDeepest; }
        FUNCTION( Watch = "FarmLife.Products", Tooltip = "Animal products collected this game" )
        int32 getProductCount() const { return _state._productCount; }
        FUNCTION( Watch = "FarmLife.ProjectsDone", Tooltip = "Village projects whose materials are all delivered" )
        int32 getProjectsDone() const;
        FUNCTION( Watch = "FarmLife.Dating", Tooltip = "Villager the farmer is dating" )
        hashed_string getDating() const { return _state._datingNPC; }
        FUNCTION( Watch = "FarmLife.Spouse", Tooltip = "Villager the farmer married" )
        hashed_string getSpouse() const { return _state._spouse; }
        FUNCTION( Watch = "FarmLife.Children", Tooltip = "Children in the family" )
        int32 getChildCount() const { return _state._childCount; }
        FUNCTION( Watch = "FarmLife.ItemQuality", Tooltip = "Highest quality among the bag stacks of the item named by key (-1 without the item)" )
        int32 findItemQuality( const hashed_string& itemID ) const;
        FUNCTION( Watch = "FarmLife.TreeProduce", Tooltip = "Produce hanging on the tree at the orchard spot named by key" )
        int32 findTreeProduceCount( const hashed_string& spotID ) const;
        FUNCTION( Watch = "FarmLife.UnreadLetters", Tooltip = "Letters that arrived in the mailbox and are not read yet" )
        int32 getUnreadLetterCount() const;

        /** @brief 개발 명령 `farm.give <object> <item> <count>` — 가방에 넣습니다. */
        FUNCTION( DevCommand = "farm.give", Tooltip = "Put items into the bag" )
        bool giveItem( const hashed_string& itemID, int32 count );
        /** @brief 개발 명령 `farm.hold <object> <item>` — 가방의 아이템을 손에 듭니다. */
        FUNCTION( DevCommand = "farm.hold", Tooltip = "Hold an item of the bag" )
        bool holdItem( const hashed_string& itemID );
        /** @brief 개발 명령 `farm.goto <object> <spot id>` — 농부를 그 지점에 세웁니다. */
        FUNCTION( DevCommand = "farm.goto", Tooltip = "Move the farmer onto a spot" )
        bool gotoSpot( const hashed_string& spotID );
        /** @brief 개발 명령 `farm.bond <object> <villager> <value>` — 호감도를 정합니다. */
        FUNCTION( DevCommand = "farm.bond", Tooltip = "Set a villager's affinity" )
        bool setBond( const hashed_string& factionID, int32 value );

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief @p position 에서 `_spotReach` 안의 가장 가까운 지점입니다. */
        const FarmInteractionPointComponent* findSpot( const float3& position ) const;
        Inventory*                           findBag();
        const Inventory*                     findBag() const;
        void                                 advanceDay( int32 day, const hashed_string& season );
        bool                                 useMine( const hashed_string& spotID, int32 day, Inventory& bag );
        bool                                 buyFromStall( const hashed_string& itemID, Inventory& bag );
        bool                                 eatHeld( Inventory& bag );
        /** @brief 플레이어 상태에 생활 레벨(`LifeSkillComponent`)이 있으면 @p kind 에 경험치를 더합니다. */
        void gainLifeXP( LifeSkillKind kind );
        /** @brief 한 번 거둘 때 가방에 넣는 개수입니다(생활 레벨이 있으면 `getYieldBonus` 를 더한다). */
        int32 computeYield( LifeSkillKind kind ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Life Data", Tooltip = "Farm life catalog XML (forage, fish, mine, animals, projects, stall, family)" )
        AssetRef<FarmLifeCatalog> _lifeDataPath;
        PROPERTY( Category = "Data", DisplayName = "Machine Recipes", Tooltip = "Recipes of the processing machines; the station is the machine spot id, the time is in game minutes" )
        AssetRef<RecipeCatalog> _recipeDataPath;
        PROPERTY( Category = "Scene", DisplayName = "Spots", Tooltip = "Objects with a FarmInteractionPointComponent" )
        vector<GameObjectHandle> _listSpot{};
        PROPERTY( Category = "Life", DisplayName = "Spot Reach", Tooltip = "Distance that counts as standing at a spot", Min = 0.0, Units = m )
        float32 _spotReach{ 1.2f };
        PROPERTY( Category = "Life", DisplayName = "Seed", Tooltip = "Seed of the forage, fish, ore and ladder rolls", Min = 1 )
        uint32 _seed{ 20261224 };
        PROPERTY( Category = "Life", DisplayName = "Sharp Pickaxe Flag", Tooltip = "Game flag of the upgraded pickaxe, which halves the mine stamina cost; empty means no upgrade" )
        FlagName _sharpPickaxeFlag{};
        PROPERTY( Category = "Life", DisplayName = "Life XP", Tooltip = "Life-skill experience per successful action", Min = 0 )
        int32 _lifeXPPerAction{ 10 };

        BoundAssetRef<FarmLifeCatalog> _pLife;
        BoundAssetRef<RecipeCatalog>   _pRecipes;
        PROPERTY( RuntimeState )
        FarmLifeState _state{};
    };
} // namespace sw
