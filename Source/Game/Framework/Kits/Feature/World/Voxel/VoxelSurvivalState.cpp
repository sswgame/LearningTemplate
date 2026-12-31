#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSurvivalState.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"

namespace sw
{
    namespace
    {
        constexpr Duration kMinMineDuration  = Duration::fromSeconds( 0.05 );
        constexpr float32  kWrongToolPenalty = 3.0f; ///< 등급이 모자란 도구로 캐면 이만큼 더 걸린다
        constexpr uint32   kRandomSeed       = 0x564F584Cu;

        /** @brief 제작 대기열이 끝난 결과를 가방에 넣는 받는 쪽입니다. */
        class VoxelBagReceiver final : public IItemCollector
        {
        public:
            explicit VoxelBagReceiver( Inventory& bag )
                : _bag{ bag }
            {
            }
            ItemGrantResult receiveItem( const hashed_string& item, int32 count ) override { return addItemToBag( &_bag, item, count ); }
            ItemGrantResult receiveStack( const InventorySlot& stack ) override { return addStackToBag( &_bag, stack ); }
            /** @brief 월드 아이템이 찾는 받는 쪽이 아니라 되감기로 거둘 일이 없다 — 거둘 수 없다고 답한다. */
            bool               removeStack( const InventorySlot& /*stack*/ ) override { return false; }
            int32              countItem( const hashed_string& item ) const override { return _bag.getItemCount( item ); }
            bool               consumeItem( const hashed_string& item, int32 count ) override { return _bag.consumeItem( item, count ); }
            ItemGrantResult    receiveStacks( const vector<InventorySlot>& listStack ) override { return addStacksToBag( &_bag, listStack ); }
            const ItemCatalog* findItemCatalog() const override { return &_bag.getCatalog(); }

        private:
            Inventory& _bag;
        };
    } // namespace

    VoxelSurvivalState::VoxelSurvivalState()
        : _bag{}
        , _crafter{}
        , _pItems{ nullptr }
        , _pRecipes{ nullptr }
        , _pNeeds{ nullptr }
        , _needs{}
        , _random{ kRandomSeed }
        , _recipeID{}
        , _selectedIndex{ 0 }
        , _bagCursor{ kHotbarSlotCount - 1 }
    {
    }

    void VoxelSurvivalState::initialize( const ItemCatalog& items, const RecipeCatalog& recipes, const NeedCatalog& needs )
    {
        *this     = VoxelSurvivalState{};
        _pItems   = &items;
        _pRecipes = &recipes;
        _bag.emplace( items, kSlotCount );
        _crafter.emplace( recipes );
        _pNeeds = &needs;
        _needs.reset( needs );
    }

    int32 VoxelSurvivalState::give( const hashed_string& itemID, int32 count )
    {
        return _bag.has_value() && count > 0 ? _bag->addItem( itemID, count ) : 0;
    }

    bool VoxelSurvivalState::consumeSelected()
    {
        return getSelectedSlot().isEmpty() == false && _bag->takeFromSlot( _selectedIndex, 1 ).isEmpty() == false;
    }

    void VoxelSurvivalState::select( int32 slotIndex )
    {
        _selectedIndex = MathUtil::clamp( slotIndex, 0, kHotbarSlotCount - 1 );
    }

    void VoxelSurvivalState::selectRelative( int32 offset )
    {
        _selectedIndex = MathUtil::wrapIndex( _selectedIndex + offset, kHotbarSlotCount );
    }

    bool VoxelSurvivalState::swapSelectedWithBag()
    {
        if ( _bag.has_value() == false )
            return false;
        constexpr int32 kStoredCount = kSlotCount - kHotbarSlotCount;
        for ( int32 step = 1; step <= kStoredCount; ++step )
        {
            const int32 slot = kHotbarSlotCount + MathUtil::wrapIndex( _bagCursor - kHotbarSlotCount + step, kStoredCount );
            if ( _bag->getSlot( slot ).isEmpty() )
                continue;
            if ( _bag->moveSlot( slot, _selectedIndex ) == false )
                return false;
            _bagCursor = slot;
            return true;
        }
        return false;
    }

    const InventorySlot& VoxelSurvivalState::getSelectedSlot() const
    {
        static const InventorySlot kEmpty{};
        return _bag.has_value() ? _bag->getSlot( _selectedIndex ) : kEmpty;
    }

    const ItemDef* VoxelSurvivalState::findHeldDef() const
    {
        const InventorySlot& slot = getSelectedSlot();
        return _pItems != nullptr && slot.isEmpty() == false ? _pItems->find( slot._itemID ) : nullptr;
    }

    int32 VoxelSurvivalState::countItem( const hashed_string& itemID ) const
    {
        return _bag.has_value() ? _bag->getItemCount( itemID ) : 0;
    }

    int32 VoxelSurvivalState::getAttackDamage() const
    {
        const ItemDef* const pHeld  = findHeldDef();
        const float32        attack = pHeld != nullptr ? pHeld->_stats.getValue( hashed_string( VoxelSurvivalState::kAttackStat ) ) : 0.0f;
        return MathUtil::max( 1, static_cast<int32>( attack ) );
    }

    VoxelSurvivalState::Mining VoxelSurvivalState::evaluateMining( const VoxelBlockDef& block ) const
    {
        const ItemDef* const pHeld      = findHeldDef();
        const bool           bRightTool = block._tool.empty() == false && pHeld != nullptr && pHeld->_category == block._tool;
        float32              speed      = 1.0f;
        float32              tier       = 0.0f;
        if ( bRightTool )
        {
            // 캐는 동안 프레임마다 돈다 — 이름은 한 번만 intern 한다
            static const hashed_string   s_speedStat( VoxelSurvivalState::kSpeedStat );
            static const hashed_string   s_tierStat( VoxelSurvivalState::kTierStat );
            const int32                  level  = getSelectedSlot()._enhanceLevel;
            const EnhanceLevelDef* const pLevel = level > 0 ? _pItems->findEnhanceLevel( *pHeld, level ) : nullptr;
            speed                               = pHeld->_stats.getValue( s_speedStat );
            if ( pLevel != nullptr )
                speed += pLevel->_stats.getValue( s_speedStat );
            speed = MathUtil::max( 1.0f, speed );
            tier  = pHeld->_stats.getValue( s_tierStat );
        }
        Mining mining;
        mining._bDrops          = block._toolTier <= 0 || ( bRightTool && tier >= static_cast<float32>( block._toolTier ) );
        mining._bUsesDurability = bRightTool && pHeld->_maxDurability > 0.0f;
        const float32 slow      = mining._bDrops ? 1.0f : kWrongToolPenalty;
        mining._seconds         = MathUtil::max( kMinMineDuration.toSecondsFloat32(), block._hardness * slow / speed );
        return mining;
    }

    void VoxelSurvivalState::applyMining( const Mining& mining, const hashed_string& dropID )
    {
        if ( _bag.has_value() == false )
            return;
        // 도구를 먼저 깎는다 — 얻은 것이 방금 빈 칸으로 들어와 고른 칸의 도구를 밀지 않게
        if ( mining._bUsesDurability )
            (void)_bag->reduceSlotDurability( _selectedIndex, 1.0f );
        if ( mining._bDrops && dropID.empty() == false )
            (void)_bag->addItem( dropID, 1 ); // 가득 찬 가방이면 버려진다
    }

    const RecipeDef* VoxelSurvivalState::findRecipe( const hashed_string& recipeID ) const
    {
        return _pRecipes != nullptr ? _pRecipes->find( recipeID ) : nullptr;
    }

    hashed_string VoxelSurvivalState::cycleRecipe( const hashed_string& station )
    {
        const hashed_string previous = _recipeID;
        _recipeID                    = hashed_string{};
        if ( _pRecipes == nullptr )
            return _recipeID;
        // 고른 것 다음의 것, 끝이면 그 자리의 첫 것
        hashed_string first{};
        bool          bPassed = false;
        for ( const RecipeDef& recipe : _pRecipes->getAll() )
        {
            if ( recipe._station == station )
            {
                if ( first.empty() )
                    first = recipe._id;
                if ( bPassed )
                {
                    _recipeID = recipe._id;
                    return _recipeID;
                }
            }
            bPassed = bPassed || recipe._id == previous;
        }
        _recipeID = first;
        return _recipeID;
    }

    CraftResult VoxelSurvivalState::craft( const hashed_string& station )
    {
        if ( _bag.has_value() == false )
            return CraftResult::UnknownRecipe;
        const RecipeDef* pRecipe = findRecipe( _recipeID );
        if ( pRecipe == nullptr || pRecipe->_station != station )
        {
            if ( cycleRecipe( station ).empty() )
                return CraftResult::WrongStation;
            pRecipe = findRecipe( _recipeID );
        }
        if ( pRecipe->_time > 0.0f )
            return _crafter->enqueue( _recipeID, *_bag, station, 0, 1 );
        return _crafter->craft( _recipeID, *_bag, station, 0, 1 );
    }

    void VoxelSurvivalState::update( float32 deltaTime )
    {
        if ( _bag.has_value() == false || _crafter->getQueue().empty() )
            return;
        VoxelBagReceiver      receiver( *_bag );
        vector<hashed_string> listFinished;
        _crafter->update( deltaTime, *_bag, receiver, listFinished );
    }

    int32 VoxelSurvivalState::getQueueSize() const
    {
        return _crafter.has_value() ? static_cast<int32>( _crafter->getQueue().size() ) : 0;
    }

    InventoryCommandResult VoxelSurvivalState::enchant()
    {
        if ( _bag.has_value() == false )
            return InventoryCommandResult::NotUsable;
        Equipment equipment{ *_pItems, "", nullptr, nullptr };
        for ( int32 slot = 0; slot < _bag->getSlotCount(); ++slot )
        {
            const InventorySlot& item = _bag->getSlot( slot );
            const ItemDef* const pDef = item.isEmpty() ? nullptr : _pItems->find( item._itemID );
            if ( pDef == nullptr || item._enhanceLevel >= _pItems->countEnhanceLevels( *pDef ) )
                continue;
            EnhanceResult result = EnhanceResult::None;
            return ItemWorkshop::enhance( *_bag, equipment, hashed_string{}, slot, _random, result );
        }
        return InventoryCommandResult::NotUsable;
    }

    void VoxelSurvivalState::advanceNeeds( float32 deltaTime )
    {
        if ( _pNeeds != nullptr )
            _needs.advance( *_pNeeds, deltaTime, NeedSet::Environment{} );
    }

    bool VoxelSurvivalState::eatSelected()
    {
        if ( _pNeeds == nullptr || getSelectedSlot().isEmpty() )
            return false;
        const hashed_string itemID = getSelectedSlot()._itemID;
        const bool          bFull  = _needs.getRatio( *_pNeeds, hashed_string( kHealthNeed ) ) >= 1.0f && _needs.getRatio( *_pNeeds, hashed_string( kHungerNeed ) ) >= 1.0f;
        const bool          bFood  = bFull == false && _pNeeds->findAction( itemID ) != nullptr;
        if ( bFood == false || consumeSelected() == false )
            return false;
        return _needs.applyAction( *_pNeeds, itemID );
    }

    void VoxelSurvivalState::damage( float32 amount )
    {
        if ( _pNeeds != nullptr && amount > 0.0f )
            (void)_needs.addValue( *_pNeeds, hashed_string( kHealthNeed ), -amount );
    }

    void VoxelSurvivalState::revive()
    {
        if ( _pNeeds != nullptr )
            _needs.reset( *_pNeeds );
    }

    float32 VoxelSurvivalState::getHealth() const
    {
        static const hashed_string s_healthNeed( kHealthNeed );
        return _needs.getValue( s_healthNeed );
    }

    float32 VoxelSurvivalState::getHunger() const
    {
        static const hashed_string s_hungerNeed( kHungerNeed );
        return _needs.getValue( s_hungerNeed );
    }

    void VoxelSurvivalState::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isReading() && io.validate( _bag.has_value() ) == false )
            return;
        if ( _bag.has_value() == false )
            return;
        io.value( *_bag );
        io.value( *_crafter );
        io.value( _random );
        io.value( _recipeID );
        io.value( _selectedIndex );
        io.value( _bagCursor );
        io.value( _needs );
        io.validate( _needs.isMatching( *_pNeeds ) );
        io.validate( 0 <= _selectedIndex && _selectedIndex < kHotbarSlotCount );
        io.validate( kHotbarSlotCount - 1 <= _bagCursor && _bagCursor < kSlotCount );
    }
} // namespace sw
