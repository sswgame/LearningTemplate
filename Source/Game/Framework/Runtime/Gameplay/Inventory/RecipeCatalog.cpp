#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct CraftingInternal
        {
            /** @brief @p pChildName 줄들을 읽습니다. `item` 은 필수, `count` 는 1 이상이고 깨지면 오류와 false 입니다(그 줄은 넣지 않는다). */
            [[nodiscard]] static bool readItems( const XMLNode& node, const utf8* pChildName, ItemStackList& outItems, ValidationContext& context )
            {
                bool bValid = true;
                for ( const XMLNode child : node.children( pChildName ) )
                {
                    auto [line, bLineRead] = XMLFields::readProperties<ItemStackParams>( child, context ); // item 필수 · count >= 1(적지 않으면 한 개)은 PROPERTY 가 본다
                    if ( bLineRead )
                        outItems.addItem( line._item.key(), line._count );
                    else
                        bValid = false;
                }
                return bValid;
            }

            /** @brief 줄마다 @p count 번 치 새 조각을 만듭니다. 결과 줄이 둘 이상이어도 자리 판정과 넣기가 `Inventory::addStacks` 한 번으로 같은 목록을 본다. */
            static vector<InventorySlot> makeStacks( const ItemStackList& items, int32 count )
            {
                vector<InventorySlot> listStack;
                for ( const ItemStack& item : items.getItems() )
                {
                    InventorySlot stack;
                    stack._itemID = item._itemID;
                    stack._count  = item._count * count;
                    listStack.push_back( stack );
                }
                return listStack;
            }

            /** @brief 한 번 치 재료를 꺼내 조각으로 돌려줍니다. 재료 수는 `evaluate` 가 미리 확인했다. */
            static vector<InventorySlot> takeUnit( Inventory& inventory, const ItemStackList& items )
            {
                vector<InventorySlot> listTaken;
                for ( const ItemStack& item : items.getItems() )
                {
                    (void)inventory.takeItem( item._itemID, item._count, listTaken );
                }
                return listTaken;
            }

            static constexpr uint32 kJobMinBytes = 12; ///< 작업 하나 — 이름(4) + 남은 시간(4) + 개수(4)
        };
    } // namespace

} // namespace sw

namespace sw
{
    RecipeDef::RecipeDef()
        : _inputs{}
        , _tools{}
        , _outputs{}
        , _bStartsKnown{ SW_TRUE }
    {
    }

    // ------------------------------------------------------------------------------
    // RecipeCatalog
    // ------------------------------------------------------------------------------

    XMLElementReadResult RecipeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<RecipeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RecipeCatalog::loadRecipe>( "Recipe" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool RecipeCatalog::loadRecipe( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 RecipeDef 의 초기값이다. 깨진 값 · 범위 밖 값은 그 레시피를 넣지 않는 오류다(자르지 않는다).
        auto [recipe, bValid] = XMLFields::readProperties<RecipeDef>( node, context );
        const utf8* const pID = recipe._id.c_str();
        bValid                = CraftingInternal::readItems( node, "In", recipe._inputs, context ) && bValid;
        bValid                = CraftingInternal::readItems( node, "Tool", recipe._tools, context ) && bValid;
        bValid                = CraftingInternal::readItems( node, "Out", recipe._outputs, context ) && bValid;
        if ( bValid == false )
        {
            context.addError( "Crafting.RecipeInvalidFieldsSkipped", "recipe '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( recipe, context, *this );
    }

    // ------------------------------------------------------------------------------
    // Crafter
    // ------------------------------------------------------------------------------
    Crafter::Crafter( const RecipeCatalog& catalog )
        : _pCatalog{ &catalog }
        , _uniqueLearnedRecipe{}
        , _listJob{}
    {
    }

    bool Crafter::isLearned( const hashed_string& recipeID ) const
    {
        const RecipeDef* pRecipe = _pCatalog->find( recipeID );
        return pRecipe != nullptr && ( pRecipe->_bStartsKnown == SW_TRUE || _uniqueLearnedRecipe.find( recipeID ) != _uniqueLearnedRecipe.end() );
    }

    CraftResult Crafter::evaluate( const hashed_string& recipeID, const Inventory& inventory, const hashed_string& station, int32 level, int32 count ) const
    {
        if ( count <= 0 || count > kMaxBatch )
            return CraftResult::InvalidCount;
        const RecipeDef* pRecipe = _pCatalog->find( recipeID );
        if ( pRecipe == nullptr )
            return CraftResult::UnknownRecipe;
        if ( isLearned( recipeID ) == false )
            return CraftResult::NotLearned;
        if ( pRecipe->_station.empty() == false && pRecipe->_station != station )
            return CraftResult::WrongStation;
        if ( level < pRecipe->_requiredLevel )
            return CraftResult::LevelTooLow;
        if ( inventory.hasItems( pRecipe->_tools ) == false )
            return CraftResult::MissingTools;
        for ( const ItemStack& item : pRecipe->_inputs.getItems() )
        {
            if ( static_cast<int64>( inventory.getItemCount( item._itemID ) ) < static_cast<int64>( item._count ) * count )
                return CraftResult::MissingInputs;
        }
        for ( const ItemStack& item : pRecipe->_outputs.getItems() )
        {
            // 결과는 `item._count * count`(int32)로 넣는다 — 넘치면 음수 개수라 재료만 가져가고 아무것도 주지 않는다
            if ( static_cast<int64>( item._count ) * count > std::numeric_limits<int32>::max() )
                return CraftResult::InvalidCount;
        }
        return CraftResult::Ok;
    }

    CraftResult Crafter::craft( const hashed_string& recipeID, Inventory& inventory, const hashed_string& station, int32 level, int32 count )
    {
        const CraftResult result = evaluate( recipeID, inventory, station, level, count );
        if ( result != CraftResult::Ok )
            return result;
        const RecipeDef*          pRecipe = _pCatalog->find( recipeID );
        ScopedRollback<Inventory> rollback{ inventory }; // 자리가 없으면 꺼낸 재료를 개체 상태째 되돌린다
        for ( int32 unit = 0; unit < count; ++unit )
        {
            (void)CraftingInternal::takeUnit( inventory, pRecipe->_inputs );
        }
        if ( inventory.addStacks( CraftingInternal::makeStacks( pRecipe->_outputs, count ) ) == false )
            return CraftResult::NoRoom;
        rollback.commit();
        return CraftResult::Ok;
    }

    CraftResult Crafter::enqueue( const hashed_string& recipeID, Inventory& inventory, const hashed_string& station, int32 level, int32 count )
    {
        const CraftResult result = evaluate( recipeID, inventory, station, level, count );
        if ( result != CraftResult::Ok )
            return result;
        const RecipeDef* pRecipe = _pCatalog->find( recipeID );
        CraftJob         job;
        for ( int32 unit = 0; unit < count; ++unit )
        {
            job._listUnitInput.push_back( CraftingInternal::takeUnit( inventory, pRecipe->_inputs ) );
        }
        job._recipeID  = recipeID;
        job._remaining = pRecipe->_time;
        job._count     = count;
        _listJob.push_back( job );
        return CraftResult::Ok;
    }

    bool Crafter::cancel( size_t index, Inventory& inventory )
    {
        if ( index >= _listJob.size() )
            return false;
        vector<InventorySlot> listPiece;
        for ( const vector<InventorySlot>& listUnitPiece : _listJob[index]._listUnitInput )
        {
            listPiece.insert( listPiece.end(), listUnitPiece.begin(), listUnitPiece.end() );
        }
        if ( inventory.addStacks( listPiece ) == false )
            return false;
        VectorUtil::removeAt( _listJob, static_cast<size_t>( index ) );
        return true;
    }

    void Crafter::update( float32 deltaTime, const Inventory& bag, IItemCollector& receiver, vector<hashed_string>& outListFinished )
    {
        float32 timeLeft = MathUtil::max( 0.0f, deltaTime );
        while ( _listJob.empty() == false )
        {
            CraftJob&        job     = _listJob.front();
            const RecipeDef* pRecipe = _pCatalog->find( job._recipeID );
            if ( pRecipe == nullptr )
            {
                _listJob.pop_front();
                continue;
            }
            if ( job._remaining > 0.0f )
            {
                const float32 used = MathUtil::min( timeLeft, job._remaining );
                job._remaining -= used;
                timeLeft -= used;
                if ( job._remaining > 0.0f )
                    return;
            }
            const bool bSameBlock = _blockedBag == bag.getIdentity() && _blockedRevision == bag.getRevision() && _blockedRecipeID == job._recipeID;
            if ( bSameBlock )
                return; // 가방이 그대로라 자리 판정도 그대로다
            const vector<InventorySlot> listOutput = CraftingInternal::makeStacks( pRecipe->_outputs, 1 );
            Inventory                   probe      = bag; // 결과 전부의 자리를 한꺼번에 본다(줄마다 보면 앞 줄이 뒤 줄의 자리를 먹는다)
            if ( probe.addStacks( listOutput ) == false )
            {
                _blockedBag      = bag.getIdentity(); // 공간이 생길 때까지 기다린다. 가방이 바뀔 때만 다시 본다
                _blockedRevision = bag.getRevision();
                _blockedRecipeID = job._recipeID;
                return;
            }
            for ( const InventorySlot& output : listOutput )
            {
                (void)receiver.receiveStack( output ); // 자리는 위에서 봤다
            }
            outListFinished.push_back( job._recipeID );
            job._listUnitInput.erase( job._listUnitInput.begin() ); // 이 한 번의 재료는 다 썼다(작업마다 남은 횟수만큼 있다, 읽기가 확인한다)
            if ( --job._count > 0 )
                job._remaining = pRecipe->_time; // 남은 횟수가 있으면 다음 것을 이어서 만든다
            else
                _listJob.pop_front();
        }
    }

    void Crafter::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        vector<hashed_string> listLearned( _uniqueLearnedRecipe.begin(), _uniqueLearnedRecipe.end() );
        VectorUtil::sort( listLearned, HashedStringLexicalLess{} );
        io.list( listLearned );
        if ( io.isReading() )
        {
            _uniqueLearnedRecipe.clear();
            for ( const hashed_string& recipeID : listLearned )
            {
                _uniqueLearnedRecipe.insert( recipeID );
            }
        }
        uint32 jobCount = static_cast<uint32>( _listJob.size() );
        io.count( CraftingInternal::kJobMinBytes, jobCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _listJob.clear();
        for ( uint32 index = 0; index < jobCount; ++index )
        {
            CraftJob job = io.isWriting() ? _listJob[index] : CraftJob{};
            io.value( job._recipeID );
            io.value( job._remaining );
            io.value( job._count );
            const bool bJobValid = job._recipeID.empty() == false && 0.0f <= job._remaining && 0 < job._count;
            if ( io.check( bJobValid ) == false )
                return;
            // 꺼낸 재료는 남은 횟수만큼 있다(`update` 가 하나 끝날 때마다 앞의 것을 지운다). 횟수마다 조각 수, 조각마다 슬롯 하나
            uint32 unitCount = static_cast<uint32>( job._listUnitInput.size() );
            io.count( sizeof( uint32 ), unitCount );
            if ( io.check( unitCount == static_cast<uint32>( job._count ) ) == false )
                return;
            if ( io.isReading() )
                job._listUnitInput.assign( unitCount, vector<InventorySlot>{} );
            for ( vector<InventorySlot>& listPiece : job._listUnitInput )
            {
                uint32 pieceCount = static_cast<uint32>( listPiece.size() );
                io.count( Inventory::kSlotStateMinBytes, pieceCount );
                if ( io.isOk() == false )
                    return;
                if ( io.isReading() )
                    listPiece.assign( pieceCount, InventorySlot{} );
                for ( InventorySlot& piece : listPiece )
                {
                    Inventory::serializeSlot( io, piece );
                    if ( io.isOk() == false )
                        return;
                }
            }
            if ( io.isReading() )
                _listJob.push_back( job );
        }
    }

} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RecipeCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( RecipeCatalog, RecipeCatalog, SW_GAME_API, RecipeCatalog::kAssetType.withLoader( AssetTypeLoader::of<RecipeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
