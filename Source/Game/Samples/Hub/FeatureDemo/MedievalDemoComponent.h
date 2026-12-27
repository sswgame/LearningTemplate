/**
 * @file MedievalDemoComponent.h
 * @brief 사실주의 중세 RPG 규칙의 게임 연결입니다. 방향 방어 · 반격 · 연속기 · 기력, 겹 갑옷, 때 · 피 · 차림새와 NPC, 글 배우기, 손 연금 · 단조 · 숫돌, 아이템 저장을 폰 버튼으로 돌립니다.
 * @details 시나리오: `dev/game/automation/gameplay/medieval.scenario.xml`(무대 maps/gameplay/medieval). 폰 · 가방 · 캐릭터 외형이 있는 오브젝트에 붙인다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/CommandMoveRunner.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/HandCraftFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Equipment;
    class Inventory;
    class ItemCatalog;
    class PawnComponent;

    REFLECT( Category = "FeatureDemo", DisplayName = "Medieval Demo", Tooltip = "Directional combat, layered armor, grooming, literacy, hand crafting and item saving driven by the pawn buttons" )
    class MedievalDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit MedievalDemoComponent( GameObject& owner );
        ~MedievalDemoComponent() override;

        FUNCTION( Watch = "Med.Stamina", Tooltip = "Stamina left" )
        int32 getStamina() const { return static_cast<int32>( _stamina.getValue() ); }
        FUNCTION( Watch = "Med.ComboCancels", Tooltip = "Moves chained into the recovery of the previous one" )
        int32 getComboCancels() const { return _moveRunner.getCancelCount(); }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        void updateFight( const PawnComponent& pawn, Inventory& bag, GameSeconds frameTime );
        void updateLook( const PawnComponent& pawn, Inventory& bag );
        void updateCraft( const PawnComponent& pawn, Inventory& bag, GameSeconds frameTime );
        /** @brief 낀 겹(`_listWorn`)으로 만든 장비입니다. 가방에서 나간 옷의 id 만 저장하고 장비는 쓸 때 만듭니다. */
        Equipment makeEquipment( const ItemCatalog& catalog ) const;
        void      receiveStrike( Inventory& bag, const hashed_string& part, AttackDirection direction );
        void      landStrike( Inventory& bag, const CommandMoveDef& move );
        void      addSurface( const hashed_string& channel, float32 amount );
        float32   findSurface( const hashed_string& channel ) const;
        void      startHandCraft( const Inventory& bag, const hashed_string& toolID );
        void      actHandCraft( Inventory& bag, const hashed_string& action );
        /** @brief 저장 아이템을 뺀 뒤 부르는 저장입니다. 실패하면 아이템을 돌려받습니다(`Inventory::consumeForAction`). */
        [[nodiscard]] bool writeSave();

    private:
        PROPERTY( Category = "Data", DisplayName = "Recipes" )
        AssetRef<RecipeCatalog> _recipePath{};
        PROPERTY( Category = "Bag", DisplayName = "Slots", Min = 1 )
        int32 _slotCount{ 24 };
        PROPERTY( Category = "Bag", DisplayName = "Start Items", Tooltip = "One of each entry is put in a new game's bag" )
        vector<hashed_string> _listStartItem{};
        PROPERTY( Required, Category = "Armor", DisplayName = "Slot Layout", Tooltip = "Equipment slot layout of the worn layers" )
        string _slotLayout{};
        PROPERTY( Category = "Armor", DisplayName = "Outfit", Tooltip = "Items put on by the Med.Dress button" )
        vector<hashed_string> _listOutfit{};

        PROPERTY( Category = "Fight", DisplayName = "Combo", Tooltip = "Command 1 is Med.Jab, 2 is Med.Heavy" )
        vector<CommandMoveDef> _listCombo{};
        PROPERTY( Required, Category = "Fight", DisplayName = "Move Data", Tooltip = "Move table holding the frames and cancel windows of the combo moves" )
        AssetRef<MoveCatalog> _moveDataPath;
        PROPERTY( Category = "Fight", DisplayName = "Stamina" )
        RegenGaugeRules _staminaRules{};
        PROPERTY( Category = "Fight", DisplayName = "Attack Stamina", Min = 0.0 )
        float32 _attackStaminaCost{ 30.0f };
        PROPERTY( Category = "Fight", DisplayName = "Guard Stamina Cost", Min = 0.0, Tooltip = "Stamina per point of blocked damage" )
        float32 _guardCost{ 1.0f };
        PROPERTY( Category = "Fight", DisplayName = "Counter Window", Units = s, Min = 0.0, Tooltip = "A guard pressed this long before the strike parries it" )
        Duration _counterWindow{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Fight", DisplayName = "Riposte Time", Units = s, Min = 0.0 )
        Duration _riposteTime{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Fight", DisplayName = "Riposte Multiplier", Min = 1.0 )
        float32 _riposteMultiplier{ 2.0f };
        PROPERTY( Category = "Fight", DisplayName = "Player Damage", Min = 0.0 )
        float32 _playerDamage{ 10.0f };
        PROPERTY( Category = "Fight", DisplayName = "Foe Damage", Min = 0.0 )
        float32 _foeDamage{ 20.0f };
        PROPERTY( Category = "Fight", DisplayName = "Foe Strike Kind" )
        StrikeType _foeType{ StrikeType::Slash };
        PROPERTY( Category = "Fight", DisplayName = "Foe Guard", Tooltip = "Side the foe always guards" )
        AttackDirection _foeGuard{ AttackDirection::Right };

        PROPERTY( Category = "Social", DisplayName = "Npc" )
        GameObjectHandle _npcObject{};
        PROPERTY( Category = "Social", DisplayName = "Speech", Min = 0.0 )
        float32 _speech{ 5.0f };
        PROPERTY( DefaultName, Category = "Social", DisplayName = "Dirt Channel", Tooltip = "Surface channel of the appearance data the mud raises and washing clears" )
        hashed_string _dirtChannel{ "Dirt" };
        PROPERTY( DefaultName, Category = "Social", DisplayName = "Strike Channel", Tooltip = "Surface channel of the appearance data a received strike raises and washing clears" )
        hashed_string _strikeChannel{ "Blood" };

        PROPERTY( Category = "Craft", DisplayName = "Book" )
        hashed_string _bookItem{};
        PROPERTY( Category = "Craft", DisplayName = "Alchemy Tool" )
        hashed_string _alchemyTool{};
        PROPERTY( Category = "Craft", DisplayName = "Forge Tool" )
        hashed_string _forgeTool{};
        PROPERTY( Category = "Craft", DisplayName = "Whetstone" )
        hashed_string _sharpenTool{};
        PROPERTY( Category = "Craft", DisplayName = "Weapon" )
        hashed_string _weaponItem{};
        PROPERTY( Category = "Craft", DisplayName = "Wear Per Strike", Min = 0.0 )
        float32 _wearPerStrike{ 5.0f };
        PROPERTY( Category = "Save", DisplayName = "Save Item" )
        hashed_string _saveItem{};

        BoundAssetRef<RecipeCatalog> _pRecipes{};
        BoundAssetRef<MoveCatalog>   _pMoves{};
        PROPERTY( CustomState )
        optional<Crafter> _crafter{};
        // 아래 넷은 싣지 않는다 — `startGame` 이 PROPERTY 에서 다시 채우거나 비운다(진행 중인 기술도 저장하지 않는다).
        PROPERTY( Transient )
        DefenseRules _defenseRules{};
        PROPERTY( Transient )
        CommandMoveRunner _moveRunner{};
        PROPERTY( Transient )
        FixedStepTimer _moveTimer{};
        PROPERTY( Transient )
        uint16 _pendingButtons{ 0 };

        PROPERTY( RuntimeState )
        DefenseState _defense{};
        PROPERTY( RuntimeState )
        RegenGauge _stamina{};
        PROPERTY( RuntimeState )
        HandCraft _handCraft{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listWorn{};
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Literacy", Tooltip = "Reading level" )
        int32 _readingLevel{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.DamageTaken", Tooltip = "Damage of the last strike received" )
        int32 _damageTaken{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Defense", Tooltip = "DefenseType number of the last strike received" )
        int32 _lastDefense{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.DamageDealt", Tooltip = "Damage of the last strike landed" )
        int32 _damageDealt{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Worn", Tooltip = "Layers worn" )
        int32 _wornCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Persuade", Tooltip = "0 not tried, 1 persuaded, 2 refused" )
        int32 _persuadeResult{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Read", Tooltip = "0 not read, 1 understood, 2 garbled" )
        int32 _readResult{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.CraftQuality", Tooltip = "0 none, 1 failed, 2 good, 3 perfect" )
        int32 _craftQuality{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.CraftResult", Tooltip = "CraftResult number of the last finished hand craft" )
        int32 _craftResult{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Durability", Tooltip = "Durability of the weapon in the bag" )
        int32 _durability{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Med.Saves", Tooltip = "Saves made by drinking the save item" )
        int32 _saveCount{ 0 };
    };
} // namespace sw
