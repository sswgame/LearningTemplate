/**
 * @file MedievalDemoComponent.cpp
 * @brief 사실주의 중세 RPG 규칙의 게임 연결입니다. 방향 방어 · 반격 · 연속기 · 기력, 겹 갑옷, 때 · 피 · 차림새와 NPC, 글 배우기, 손 연금 · 단조 · 숫돌, 아이템 저장을 폰 버튼으로 돌립니다.
 * @details 시나리오: `dev/game/automation/gameplay/medieval.scenario.xml`(무대 maps/gameplay/medieval). 폰 · 가방 · 캐릭터 외형이 있는 오브젝트에 붙인다.
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/CommandMoveRunner.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ArmorLayerFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/HandCraftFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ReadableFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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
        PROPERTY( Category = "Fight", DisplayName = "Foe Strike Type" )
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
        PROPERTY( CustomSave )
        optional<Crafter> _crafter{};
        // 아래 넷은 싣지 않는다 — `startGame` 이 PROPERTY 에서 다시 채우거나 비운다(진행 중인 기술도 저장하지 않는다).
        PROPERTY( NoSave )
        DefenseRules _defenseRules{};
        PROPERTY( NoSave )
        CommandMoveRunner _moveRunner{};
        PROPERTY( NoSave )
        FixedStepTimer _moveTimer{};
        PROPERTY( NoSave )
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

    namespace
    {
        struct MedievalDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDMV" };
            static constexpr uint16          kPunchButton = 1; ///< 커맨드 "1"
            static constexpr uint16          kHeavyButton = 2; ///< 커맨드 "2"
            static constexpr int32           kRightFacing = 1;

            static constexpr utf8 kPresenceStat[] = "presence"; ///< 낀 옷(아이템의 `<Stats>`)에서 읽는 능력치 이름 — NPC 가 차림을 볼 때 더한다
        };
    } // namespace

    MedievalDemoComponent::MedievalDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    MedievalDemoComponent::~MedievalDemoComponent() = default;

    bool MedievalDemoComponent::startGame()
    {
        if ( loadRequired( _recipePath, _pRecipes ) == false )
            return false;
        const ItemCatalog* const pCatalog = GameInstanceSubsystem::findSubsystem<const ItemCatalog>();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "MedievalDemo.NoItemCatalog", "gamesettings must declare <RequiredData type=\"items\">" );
            return false;
        }
        InventoryDesc settings;
        settings._slotCount                 = _slotCount;
        InventoryComponent* const pBagOwner = PlayerComponentUtil::openOn<InventoryComponent>( getOwner(), *pCatalog, settings );
        if ( pBagOwner == nullptr )
            return false;
        if ( pBagOwner->isFreshGame() )
        {
            for ( const hashed_string& itemID : _listStartItem )
            {
                (void)pBagOwner->requireInventory().addItem( itemID, 1 );
            }
        }
        const bool bStamina = _stamina.initialize( _staminaRules );
        if ( bStamina == false || loadRequired( _moveDataPath, _pMoves ) == false )
            return false;
        if ( _moveRunner.setMoves( _listCombo, *_pMoves ) == false )
            return false;
        _crafter.emplace( *_pRecipes );
        _moveTimer.reset();
        _pendingButtons = 0;

        TimingWindow counter;
        counter._grade      = hashed_string( "Counter" );
        counter._earlyWidth = _counterWindow;
        counter._lateWidth  = _counterWindow;
        _defenseRules._parry.setWindows( vector<TimingWindow>{ counter } );
        _defenseRules._bDirectionalGuard = true;
        _defenseRules._guardCost         = _guardCost;
        _defenseRules._riposteTime       = _riposteTime;
        _defenseRules._riposteMultiplier = _riposteMultiplier;
        return true;
    }

    void MedievalDemoComponent::updateGame( GameSeconds frameTime )
    {
        const PawnComponent* const pPawn     = getOwner().getComponent<PawnComponent>();
        InventoryComponent* const  pBagOwner = getOwner().getComponent<InventoryComponent>();
        const bool                 bHasBag   = pBagOwner != nullptr && pBagOwner->isOpen();
        if ( pPawn == nullptr || bHasBag == false )
            return;
        Inventory& bag = pBagOwner->requireInventory();
        updateFight( *pPawn, bag, frameTime );
        updateLook( *pPawn, bag );
        updateCraft( *pPawn, bag, frameTime );

        static const hashed_string s_saveButton{ CommonInputActions::kMedSave };
        if ( pPawn->wasNamedButtonTriggered( s_saveButton ) )
        {
            const Delegate<bool()> save = SW_DELEGATE_METHOD( Delegate<bool()>, &MedievalDemoComponent::writeSave, this );
            if ( bag.consumeForAction( _saveItem, save ) )
                ++_saveCount;
        }

        _wornCount                   = static_cast<int32>( _listWorn.size() );
        const optional<int32> weapon = bag.findFirstSlot( _weaponItem );
        _durability                  = weapon.has_value() ? MathUtil::roundToInt<int32>( bag.getSlot( *weapon )._durability ) : 0;
    }

    void MedievalDemoComponent::updateFight( const PawnComponent& pawn, Inventory& bag, GameSeconds frameTime )
    {
        static const hashed_string s_guardUpButton{ CommonInputActions::kMedGuardUp };
        static const hashed_string s_guardLeftButton{ CommonInputActions::kMedGuardLeft };
        static const hashed_string s_guardRightButton{ CommonInputActions::kMedGuardRight };
        static const hashed_string s_parryButton{ CommonInputActions::kMedParry };
        static const hashed_string s_foeLeftButton{ CommonInputActions::kMedFoeLeft };
        static const hashed_string s_foeRightButton{ CommonInputActions::kMedFoeRight };
        static const hashed_string s_punchButton{ CommonInputActions::kMedJab };
        static const hashed_string s_heavyButton{ CommonInputActions::kMedHeavy };
        static const hashed_string s_torsoPart{ "Torso" };
        static const hashed_string s_headPart{ "Head" };

        const auto raiseGuard = [this]( AttackDirection direction )
        {
            _defense.setStance( DefenseStance::Standing );
            _defense.setGuardDirection( direction );
        };

        _defense.update( _defenseRules, frameTime );
        _stamina.update( frameTime );

        if ( pawn.wasNamedButtonTriggered( s_guardUpButton ) )
            raiseGuard( AttackDirection::Up );
        if ( pawn.wasNamedButtonTriggered( s_guardLeftButton ) )
            raiseGuard( AttackDirection::Left );
        if ( pawn.wasNamedButtonTriggered( s_guardRightButton ) )
            raiseGuard( AttackDirection::Right );
        if ( pawn.wasNamedButtonTriggered( s_parryButton ) )
            _defense.pressGuard( _defenseRules );
        if ( pawn.wasNamedButtonTriggered( s_foeLeftButton ) )
            receiveStrike( bag, s_torsoPart, AttackDirection::Left );
        if ( pawn.wasNamedButtonTriggered( s_foeRightButton ) )
            receiveStrike( bag, s_headPart, AttackDirection::Right );

        const bool bHasStamina = _stamina.canSpend( _attackStaminaCost );
        if ( pawn.wasNamedButtonTriggered( s_punchButton ) && bHasStamina )
            _pendingButtons = static_cast<uint16>( _pendingButtons | MedievalDemoComponentInternal::kPunchButton );
        if ( pawn.wasNamedButtonTriggered( s_heavyButton ) && bHasStamina )
            _pendingButtons = static_cast<uint16>( _pendingButtons | MedievalDemoComponentInternal::kHeavyButton );
        const int32 stepCount = _moveTimer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            InputFrame frame;
            frame._buttons                  = _pendingButtons;
            _pendingButtons                 = 0;
            const optional<int32> startedAt = _moveRunner.step( frame, MedievalDemoComponentInternal::kRightFacing );
            if ( startedAt.has_value() )
                landStrike( bag, _moveRunner.getMove( *startedAt ) );
        }
    }

    void MedievalDemoComponent::updateLook( const PawnComponent& pawn, Inventory& bag )
    {
        static const hashed_string s_equipButton{ CommonInputActions::kMedDress };
        static const hashed_string s_dirtButton{ CommonInputActions::kMedMud };
        static const hashed_string s_washButton{ CommonInputActions::kMedWash };
        static const hashed_string s_approachButton{ CommonInputActions::kMedApproach };
        static const hashed_string s_persuadeButton{ CommonInputActions::kMedPersuade };
        static const hashed_string s_presenceStat{ MedievalDemoComponentInternal::kPresenceStat };

        if ( pawn.wasNamedButtonTriggered( s_equipButton ) )
        {
            for ( const hashed_string& itemID : _listOutfit )
            {
                const Equipment equipment = makeEquipment( bag.getCatalog() );
                if ( equipment.canEquip( equipment.findSlotFor( itemID ), itemID ) && bag.consumeItem( itemID, 1 ) )
                    _listWorn.push_back( itemID );
            }
        }
        if ( pawn.wasNamedButtonTriggered( s_dirtButton ) )
            addSurface( _dirtChannel, 1.0f );
        if ( pawn.wasNamedButtonTriggered( s_washButton ) )
        {
            addSurface( _dirtChannel, -findSurface( _dirtChannel ) );
            addSurface( _strikeChannel, -findSurface( _strikeChannel ) );
        }

        const bool bApproach = pawn.wasNamedButtonTriggered( s_approachButton );
        const bool bPersuade = pawn.wasNamedButtonTriggered( s_persuadeButton );
        if ( bApproach == false && bPersuade == false )
            return;
        SocialResponseComponent* const pNPC = findOn<SocialResponseComponent>( _npcObject );
        if ( pNPC == nullptr )
            return;
        const float32 dirt     = findSurface( _dirtChannel );
        const float32 blood    = findSurface( _strikeChannel );
        const float32 presence = makeEquipment( bag.getCatalog() ).sumStat( s_presenceStat );
        if ( bApproach )
            pNPC->respondToAppearance( dirt, blood, presence );
        if ( bPersuade )
            _persuadeResult = pNPC->tryPersuade( _speech, pNPC->computeAppearanceScore( dirt, blood, presence ) ) ? 1 : 2;
    }

    void MedievalDemoComponent::updateCraft( const PawnComponent& pawn, Inventory& bag, GameSeconds frameTime )
    {
        static const hashed_string s_learnButton{ CommonInputActions::kMedStudy };
        static const hashed_string s_readButton{ CommonInputActions::kMedRead };
        static const hashed_string s_alchemyButton{ CommonInputActions::kMedAlchemy };
        static const hashed_string s_forgeButton{ CommonInputActions::kMedForge };
        static const hashed_string s_sharpenButton{ CommonInputActions::kMedHone };
        static const hashed_string s_grindButton{ CommonInputActions::kMedGrind };
        static const hashed_string s_grindAction{ "Grind" };
        static const hashed_string s_boilButton{ CommonInputActions::kMedBoil };
        static const hashed_string s_boilAction{ "Boil" };
        static const hashed_string s_stirButton{ CommonInputActions::kMedStir };
        static const hashed_string s_stirAction{ "Stir" };
        static const hashed_string s_heatButton{ CommonInputActions::kMedHeat };
        static const hashed_string s_heatAction{ "Heat" };
        static const hashed_string s_hammerButton{ CommonInputActions::kMedHammer };
        static const hashed_string s_hammerAction{ "Hammer" };
        static const hashed_string s_strokeButton{ CommonInputActions::kMedStroke };
        static const hashed_string s_strokeAction{ "Stroke" };

        _handCraft.update( frameTime );
        if ( pawn.wasNamedButtonTriggered( s_learnButton ) )
            ++_readingLevel; // 필경사에게 배운다
        if ( pawn.wasNamedButtonTriggered( s_readButton ) )
        {
            const ReadableFragment* const pBook = bag.getCatalog().findFragment<ReadableFragment>( _bookItem );
            if ( pBook != nullptr && bag.hasItem( _bookItem ) )
            {
                const bool bReadable = pBook->canRead( _readingLevel );
                _readResult          = bReadable ? 1 : 2;
                SW_LOG_INFO_ID( "MedievalDemo.Read", "[Medieval] %#", pBook->makeVisibleText( _readingLevel ).c_str() );
                if ( bReadable && pBook->_recipeID.empty() == false )
                    _crafter->learnRecipe( pBook->_recipeID );
            }
        }
        if ( pawn.wasNamedButtonTriggered( s_alchemyButton ) )
            startHandCraft( bag, _alchemyTool );
        if ( pawn.wasNamedButtonTriggered( s_forgeButton ) )
            startHandCraft( bag, _forgeTool );
        if ( pawn.wasNamedButtonTriggered( s_sharpenButton ) )
            startHandCraft( bag, _sharpenTool );

        const auto actIfPressed = [this, &pawn, &bag]( const hashed_string& button, const hashed_string& action )
        {
            if ( pawn.wasNamedButtonTriggered( button ) )
                actHandCraft( bag, action );
        };
        actIfPressed( s_grindButton, s_grindAction );
        actIfPressed( s_boilButton, s_boilAction );
        actIfPressed( s_stirButton, s_stirAction );
        actIfPressed( s_heatButton, s_heatAction );
        actIfPressed( s_hammerButton, s_hammerAction );
        actIfPressed( s_strokeButton, s_strokeAction );
    }

    Equipment MedievalDemoComponent::makeEquipment( const ItemCatalog& catalog ) const
    {
        Equipment             equipment{ catalog, _slotLayout, nullptr, nullptr };
        vector<InventorySlot> listRemoved;
        for ( const hashed_string& itemID : _listWorn )
        {
            InventorySlot item{};
            item._itemID = itemID;
            item._count  = 1;
            (void)equipment.equip( equipment.findSlotFor( itemID ), item, listRemoved );
        }
        return equipment;
    }

    void MedievalDemoComponent::receiveStrike( Inventory& bag, const hashed_string& part, AttackDirection direction )
    {
        DefenseState::Attack attack{};
        attack._damage    = _foeDamage;
        attack._direction = direction;

        const DefenseResult result     = _defense.resolve( _defenseRules, attack, &_stamina );
        const float32       armorScale = ArmorLayerFragment::computeDamageScale( makeEquipment( bag.getCatalog() ), part, _foeType );

        _damageTaken = MathUtil::roundToInt<int32>( _foeDamage * result._damageScale * armorScale );
        _lastDefense = static_cast<int32>( result._type );
        if ( _damageTaken > 0 )
            addSurface( _strikeChannel, 1.0f );
    }

    void MedievalDemoComponent::landStrike( Inventory& bag, const CommandMoveDef& move )
    {
        if ( _stamina.trySpend( _attackStaminaCost ) == false )
            return;
        const optional<int32> weapon = bag.findFirstSlot( _weaponItem );
        if ( weapon.has_value() )
            (void)bag.reduceSlotDurability( *weapon, _wearPerStrike );

        DefenseState foe{};
        foe.setStance( DefenseStance::Standing );
        foe.setGuardDirection( _foeGuard );
        DefenseState::Attack attack{};
        attack._damage    = _playerDamage * move._damageScale;
        attack._direction = _defense.getGuardDirection();

        const DefenseResult result = foe.resolve( _defenseRules, attack, nullptr );
        const float32       dealt  = attack._damage * result._damageScale;
        // 반격 배율은 닿은 타격에만 쓴다(막힌 타격은 반격 창을 남긴다)
        _damageDealt = MathUtil::roundToInt<int32>( dealt > 0.0f ? dealt * _defense.takeRiposte( _defenseRules ) : 0.0f );
    }

    void MedievalDemoComponent::addSurface( const hashed_string& channel, float32 amount )
    {
        CharacterAppearanceComponent* const pLook = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pLook != nullptr )
            (void)pLook->getSurfaceState().addAllRegionsValue( channel, amount ); // 조립 전에는 채널이 없어 아무 일도 없다
    }

    float32 MedievalDemoComponent::findSurface( const hashed_string& channel ) const
    {
        const CharacterAppearanceComponent* const pLook = getOwner().getComponent<CharacterAppearanceComponent>();
        return pLook != nullptr ? pLook->getSurfaceState().computeMaxValue( channel ) : 0.0f;
    }

    void MedievalDemoComponent::startHandCraft( const Inventory& bag, const hashed_string& toolID )
    {
        const HandCraftFragment* const pDefinition = bag.getCatalog().findFragment<HandCraftFragment>( toolID );
        if ( pDefinition != nullptr && bag.hasItem( toolID ) )
            (void)_handCraft.start( toolID, *pDefinition ); // 깨진 정의는 start 가 알린다
    }

    void MedievalDemoComponent::actHandCraft( Inventory& bag, const hashed_string& action )
    {
        if ( _handCraft.isActive() == false )
            return;
        const HandCraftFragment* const pDefinition = bag.getCatalog().findFragment<HandCraftFragment>( _handCraft.getToolID() );
        if ( pDefinition == nullptr )
            return;
        const optional<HandCraftQuality> quality = _handCraft.act( *pDefinition, action );
        if ( quality.has_value() == false )
            return;
        _craftQuality                 = static_cast<int32>( *quality ) + 1;
        const hashed_string& recipeID = pDefinition->findRecipe( *quality );
        if ( recipeID.empty() == false )
            _craftResult = static_cast<int32>( _crafter->craft( recipeID, bag, hashed_string{}, 1 ) );
        const float32         restore = pDefinition->getRestore( *quality );
        const optional<int32> weapon  = bag.findFirstSlot( _weaponItem );
        if ( restore > 0.0f && weapon.has_value() )
            (void)bag.restoreSlotDurability( *weapon, restore );
    }

    bool MedievalDemoComponent::writeSave()
    {
        SaveGameSubsystem* const pSave = GameInstanceSubsystem::findSubsystem<SaveGameSubsystem>();
        return pSave != nullptr && pSave->isSaveBlocked() == false && pSave->save();
    }

    void MedievalDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( MedievalDemoComponentInternal::kStateFormat );
        (void)io.optionalValue( _crafter, [this]() -> optional<Crafter>
        {
            if ( _pRecipes == nullptr )
                return nullopt; // 조합표 없이 연 상태는 읽지 않는다
            return Crafter{ *_pRecipes };
        } ); // 실패는 아카이브에 남는다
    }
} // namespace sw

#include "MedievalDemoComponent.cpp.gen.inl"
