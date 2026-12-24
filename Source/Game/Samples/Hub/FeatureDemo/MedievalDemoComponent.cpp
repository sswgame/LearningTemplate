#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/MedievalDemoComponent.h"

#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ArmorLayerFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ReadableFragment.h"

namespace sw
{
    namespace
    {
        struct MedievalDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDMV" };
            static constexpr uint16     kPunchButton = 1; ///< 커맨드 "1"
            static constexpr uint16     kHeavyButton = 2; ///< 커맨드 "2"
            static constexpr int32      kRightFacing = 1;

            static bool isPressed( const PawnComponent& pawn, const Component& component, const hashed_string& name )
            {
                return pawn.wasButtonTriggered( PawnComponent::findOwnerButton( component, name ) );
            }

            static const hashed_string& getDirtSurface()
            {
                static const hashed_string s_channel{ "Dirt" };
                return s_channel;
            }

            static const hashed_string& getBloodSurface()
            {
                static const hashed_string s_channel{ "Blood" };
                return s_channel;
            }
        };
    } // namespace

    MedievalDemoComponent::MedievalDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    MedievalDemoComponent::~MedievalDemoComponent() = default;

    bool MedievalDemoComponent::startGame()
    {
        if ( acquireRequired( _recipePath, _pRecipes ) == false )
            return false;
        const ItemCatalog* const pCatalog = game::findSubsystem<const ItemCatalog>();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "MedievalDemo.NoItemCatalog", "gamesettings must declare <RequiredData kind=\"items\">" );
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
        if ( bStamina == false || acquireRequired( _moveDataPath, _pMoves ) == false )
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

        static const hashed_string s_saveButton{ "Med.Save" };
        if ( MedievalDemoComponentInternal::isPressed( *pPawn, *this, s_saveButton ) )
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
        static const hashed_string s_guardUpButton{ "Med.GuardUp" };
        static const hashed_string s_guardLeftButton{ "Med.GuardLeft" };
        static const hashed_string s_guardRightButton{ "Med.GuardRight" };
        static const hashed_string s_parryButton{ "Med.Parry" };
        static const hashed_string s_foeLeftButton{ "Med.FoeLeft" };
        static const hashed_string s_foeRightButton{ "Med.FoeRight" };
        static const hashed_string s_punchButton{ "Med.Jab" };
        static const hashed_string s_heavyButton{ "Med.Heavy" };
        static const hashed_string s_torsoPart{ "Torso" };
        static const hashed_string s_headPart{ "Head" };

        const auto isPressed = [this, &pawn]( const hashed_string& name )
        { return MedievalDemoComponentInternal::isPressed( pawn, *this, name ); };
        const auto raiseGuard = [this]( AttackDirection direction )
        {
            _defense.setStance( DefenseStance::Standing );
            _defense.setGuardDirection( direction );
        };

        _defense.update( _defenseRules, frameTime );
        _stamina.update( frameTime );

        if ( isPressed( s_guardUpButton ) )
            raiseGuard( AttackDirection::Up );
        if ( isPressed( s_guardLeftButton ) )
            raiseGuard( AttackDirection::Left );
        if ( isPressed( s_guardRightButton ) )
            raiseGuard( AttackDirection::Right );
        if ( isPressed( s_parryButton ) )
            _defense.pressGuard( _defenseRules );
        if ( isPressed( s_foeLeftButton ) )
            receiveStrike( bag, s_torsoPart, AttackDirection::Left );
        if ( isPressed( s_foeRightButton ) )
            receiveStrike( bag, s_headPart, AttackDirection::Right );

        const bool bHasStamina = _stamina.canSpend( _attackStaminaCost );
        if ( isPressed( s_punchButton ) && bHasStamina )
            _pendingButtons = static_cast<uint16>( _pendingButtons | MedievalDemoComponentInternal::kPunchButton );
        if ( isPressed( s_heavyButton ) && bHasStamina )
            _pendingButtons = static_cast<uint16>( _pendingButtons | MedievalDemoComponentInternal::kHeavyButton );
        const int32 stepCount = _moveTimer.consume( frameTime );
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
        static const hashed_string s_equipButton{ "Med.Dress" };
        static const hashed_string s_dirtButton{ "Med.Mud" };
        static const hashed_string s_washButton{ "Med.Wash" };
        static const hashed_string s_approachButton{ "Med.Approach" };
        static const hashed_string s_persuadeButton{ "Med.Persuade" };
        static const hashed_string s_presenceStat{ "presence" };

        const auto isPressed = [this, &pawn]( const hashed_string& name )
        { return MedievalDemoComponentInternal::isPressed( pawn, *this, name ); };

        if ( isPressed( s_equipButton ) )
        {
            for ( const hashed_string& itemID : _listOutfit )
            {
                const Equipment equipment = makeEquipment( bag.getCatalog() );
                if ( equipment.canEquip( equipment.findSlotFor( itemID ), itemID ) && bag.consumeItem( itemID, 1 ) )
                    _listWorn.push_back( itemID );
            }
        }
        if ( isPressed( s_dirtButton ) )
            addSurface( MedievalDemoComponentInternal::getDirtSurface(), 1.0f );
        if ( isPressed( s_washButton ) )
        {
            addSurface( MedievalDemoComponentInternal::getDirtSurface(), -findSurface( MedievalDemoComponentInternal::getDirtSurface() ) );
            addSurface( MedievalDemoComponentInternal::getBloodSurface(), -findSurface( MedievalDemoComponentInternal::getBloodSurface() ) );
        }

        const bool bApproach = isPressed( s_approachButton );
        const bool bPersuade = isPressed( s_persuadeButton );
        if ( bApproach == false && bPersuade == false )
            return;
        SocialResponseComponent* const pNPC = findOn<SocialResponseComponent>( _npcObject );
        if ( pNPC == nullptr )
            return;
        const float32 dirt     = findSurface( MedievalDemoComponentInternal::getDirtSurface() );
        const float32 blood    = findSurface( MedievalDemoComponentInternal::getBloodSurface() );
        const float32 presence = makeEquipment( bag.getCatalog() ).sumStat( s_presenceStat );
        if ( bApproach )
            pNPC->respondToAppearance( dirt, blood, presence );
        if ( bPersuade )
            _persuadeResult = pNPC->tryPersuade( _speech, pNPC->computeAppearanceScore( dirt, blood, presence ) ) ? 1 : 2;
    }

    void MedievalDemoComponent::updateCraft( const PawnComponent& pawn, Inventory& bag, GameSeconds frameTime )
    {
        static const hashed_string s_learnButton{ "Med.Study" };
        static const hashed_string s_readButton{ "Med.Read" };
        static const hashed_string s_alchemyButton{ "Med.Alchemy" };
        static const hashed_string s_forgeButton{ "Med.Forge" };
        static const hashed_string s_sharpenButton{ "Med.Hone" };
        static const hashed_string s_grindButton{ "Med.Grind" };
        static const hashed_string s_grindAction{ "Grind" };
        static const hashed_string s_boilButton{ "Med.Boil" };
        static const hashed_string s_boilAction{ "Boil" };
        static const hashed_string s_stirButton{ "Med.Stir" };
        static const hashed_string s_stirAction{ "Stir" };
        static const hashed_string s_heatButton{ "Med.Heat" };
        static const hashed_string s_heatAction{ "Heat" };
        static const hashed_string s_hammerButton{ "Med.Hammer" };
        static const hashed_string s_hammerAction{ "Hammer" };
        static const hashed_string s_strokeButton{ "Med.Stroke" };
        static const hashed_string s_strokeAction{ "Stroke" };

        const auto isPressed = [this, &pawn]( const hashed_string& name )
        { return MedievalDemoComponentInternal::isPressed( pawn, *this, name ); };

        _handCraft.update( frameTime );
        if ( isPressed( s_learnButton ) )
            ++_readingLevel; // 필경사에게 배운다
        if ( isPressed( s_readButton ) )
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
        if ( isPressed( s_alchemyButton ) )
            startHandCraft( bag, _alchemyTool );
        if ( isPressed( s_forgeButton ) )
            startHandCraft( bag, _forgeTool );
        if ( isPressed( s_sharpenButton ) )
            startHandCraft( bag, _sharpenTool );

        const auto actIfPressed = [this, &bag, &isPressed]( const hashed_string& button, const hashed_string& action )
        {
            if ( isPressed( button ) )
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
        DefenseAttack attack{};
        attack._damage    = _foeDamage;
        attack._direction = direction;

        const DefenseResult result     = _defense.resolve( _defenseRules, attack, &_stamina );
        const float32       armorScale = ArmorLayerFragment::computeDamageScale( makeEquipment( bag.getCatalog() ), part, _foeKind );

        _damageTaken = MathUtil::roundToInt<int32>( _foeDamage * result._damageScale * armorScale );
        _lastDefense = static_cast<int32>( result._kind );
        if ( _damageTaken > 0 )
            addSurface( MedievalDemoComponentInternal::getBloodSurface(), 1.0f );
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
        DefenseAttack attack{};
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
        SaveGameSubsystem* const pSave = game::findSubsystem<SaveGameSubsystem>();
        return pSave != nullptr && pSave->isSaveBlocked() == false && pSave->save();
    }

    void MedievalDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( MedievalDemoComponentInternal::kStateFormat );
        (void)io.valueMade( _crafter, [this]() -> optional<Crafter>
        {
            if ( _pRecipes == nullptr )
                return nullopt; // 조합표 없이 연 상태는 읽지 않는다
            return Crafter{ *_pRecipes };
        } ); // 실패는 아카이브에 남는다
    }
} // namespace sw
