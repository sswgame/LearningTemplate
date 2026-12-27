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

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct RecipeCatalogInternal
        {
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

            /** @brief 재료 칸 @p lhs 를 @p rhs 보다 먼저 쓰는지입니다. 승계하는 레시피는 강화가 높고 개체 상태가 있는 것부터, 그 밖은 개체 상태가 없는 것부터 쓴다. */
            static bool isConsumedBefore( const RecipeDef& recipe, const InventorySlot& lhs, const InventorySlot& rhs )
            {
                if ( recipe._bInheritEnhance && lhs._enhanceLevel != rhs._enhanceLevel )
                    return lhs._enhanceLevel > rhs._enhanceLevel;
                if ( lhs.hasInstanceState() == rhs.hasInstanceState() )
                    return false;
                const bool bInherits = recipe._bInheritEnhance || recipe._bInheritSockets;
                return bInherits ? lhs.hasInstanceState() : rhs.hasInstanceState();
            }

            /** @brief 재료 줄 하나를 채울 수 있는 칸입니다. */
            struct MaterialSlot
            {
                int32 _slot{ 0 };
                int32 _lineCount{ 0 }; ///< 이 아이템이 맞는 재료 줄 수
                int32 _quality{ 0 };
            };

            /** @brief 태그 재료 @p input 에 칸 @p slot(아이템 정의 @p pDef)이 맞으면 true 입니다. 품질은 그 칸의 것이고, 카탈로그에 없는 아이템(nullptr)은 맞지 않습니다. */
            static bool matchesInput( const RecipeTagInputDef& input, const InventorySlot& slot, const ItemDef* pDef )
            {
                return pDef != nullptr && pDef->matchesTag( input._tag, input._minQuality, slot._quality );
            }

            /** @brief 칸 @p slot 이 맞는 @p recipe 의 재료 줄(id · 태그) 수입니다. */
            static int32 countMatchingLines( const RecipeDef& recipe, const InventorySlot& slot, const ItemDef* pDef )
            {
                int32 lineCount = recipe._inputs.hasItem( slot._itemID ) ? 1 : 0;
                for ( const RecipeTagInputDef& input : recipe._listTagInput )
                {
                    lineCount += matchesInput( input, slot, pDef ) ? 1 : 0;
                }
                return lineCount;
            }

            /**
             * @brief @p matches( 칸, 아이템 정의 ) 를 지난 칸에서 @p count 개를 꺼냅니다. 모자라면 false 입니다.
             * @details 같은 순위는 맞는 재료 줄이 적은 것(다른 줄 · 다음 횟수가 쓸 것을 남긴다), 품질이 낮은 것, 뒤쪽 칸(`Inventory::takeItem` 과 같다) 차례다.
             */
            template <typename TMatch>
            static bool takePieces( Inventory& inoutInventory, const RecipeDef& recipe, int32 count, const TMatch& matches, vector<InventorySlot>& outListTaken )
            {
                vector<MaterialSlot> listMaterial;
                for ( int32 slot = inoutInventory.getSlotCount() - 1; slot >= 0; --slot )
                {
                    const InventorySlot* pSlot = inoutInventory.findFilledSlot( slot );
                    if ( pSlot == nullptr || pSlot->isServerItem() )
                        continue;
                    const ItemDef* pDef = inoutInventory.getCatalog().find( pSlot->_itemID );
                    if ( matches( *pSlot, pDef ) )
                        listMaterial.push_back( MaterialSlot{ slot, countMatchingLines( recipe, *pSlot, pDef ), pDef != nullptr ? pDef->computeQuality( pSlot->_quality ) : pSlot->_quality } );
                }
                VectorUtil::sort<SortStability::Stable>( listMaterial, [&recipe, &inoutInventory]( const MaterialSlot& lhs, const MaterialSlot& rhs )
                {
                    const InventorySlot& lhsSlot = inoutInventory.getSlot( lhs._slot );
                    const InventorySlot& rhsSlot = inoutInventory.getSlot( rhs._slot );
                    if ( isConsumedBefore( recipe, lhsSlot, rhsSlot ) )
                        return true;
                    if ( isConsumedBefore( recipe, rhsSlot, lhsSlot ) )
                        return false;
                    return lhs._lineCount != rhs._lineCount ? lhs._lineCount < rhs._lineCount : lhs._quality < rhs._quality;
                } );
                int32 left = count;
                for ( const MaterialSlot& material : listMaterial )
                {
                    if ( left <= 0 )
                        break;
                    InventorySlot piece = inoutInventory.takeFromSlot( material._slot, left );
                    left -= piece._count;
                    outListTaken.push_back( std::move( piece ) );
                }
                return left <= 0;
            }

            /**
             * @brief 한 번 치 결과 @p inoutListOutput 에 재료 개체의 강화 단계 · 끼운 것을 잇습니다. 승계는 첫 장비 결과 하나가 받습니다.
             * @details 끼운 것은 플레이어의 아이템이라 사라지지 않는다 — 잇지 않는 레시피거나 맞는 칸이 없으면 결과에 덧붙여 가방에 돌려준다.
             */
            static void applyInheritance( const RecipeDef& recipe, const ItemCatalog& catalog, const vector<InventorySlot>& listInput, vector<InventorySlot>& inoutListOutput )
            {
                int32                 level = 0;
                vector<hashed_string> listSocketed;
                for ( const InventorySlot& input : listInput )
                {
                    level = MathUtil::max( level, input._enhanceLevel );
                    for ( const hashed_string& socketed : input._listSocketed )
                    {
                        if ( socketed.empty() == false )
                            listSocketed.push_back( socketed );
                    }
                }
                const bool bEnhance = recipe._bInheritEnhance && level > 0;
                if ( bEnhance == false && listSocketed.empty() )
                    return;

                for ( size_t outputIndex = 0; outputIndex < inoutListOutput.size(); ++outputIndex )
                {
                    const ItemDef* pDef = catalog.find( inoutListOutput[outputIndex]._itemID );
                    if ( pDef == nullptr || pDef->isEquipment() == false )
                        continue;
                    InventorySlot carrier = inoutListOutput[outputIndex];
                    carrier._count        = 1;
                    if ( bEnhance )
                        carrier._enhanceLevel = MathUtil::min( level, catalog.countEnhanceLevels( *pDef ) );
                    for ( int32 socket = 0; recipe._bInheritSockets && socket < static_cast<int32>( pDef->_listSocket.size() ); ++socket )
                    {
                        for ( size_t index = 0; index < listSocketed.size(); ++index )
                        {
                            const ItemDef* pSocketed = catalog.find( listSocketed[index] );
                            if ( pSocketed == nullptr || pDef->canSocket( socket, *pSocketed ) == false )
                                continue;
                            carrier.setSocketed( socket, listSocketed[index] );
                            VectorUtil::removeAt( listSocketed, index );
                            break;
                        }
                    }
                    if ( --inoutListOutput[outputIndex]._count <= 0 )
                        inoutListOutput[outputIndex] = carrier;
                    else
                        inoutListOutput.push_back( carrier );
                    break;
                }
                for ( const hashed_string& socketed : listSocketed )
                {
                    InventorySlot returned;
                    returned._itemID = socketed;
                    returned._count  = 1;
                    inoutListOutput.push_back( returned );
                }
            }

            static constexpr uint32 kJobMinBytes = 12; ///< 작업 하나 — 이름(4) + 남은 시간(4) + 개수(4)
        };
    } // namespace

    RecipeDef::RecipeDef()
        : _inputs{}
        , _tools{}
        , _outputs{}
        , _bStartsKnown{ SW_TRUE }
        , _bInheritEnhance{ SW_FALSE }
        , _bInheritSockets{ SW_FALSE }
    {
    }

    bool RecipeDef::hasInputs( const Inventory& inventory, int32 count ) const
    {
        for ( const ItemStack& item : _inputs.getItems() )
        {
            if ( static_cast<int64>( inventory.getItemCount( item._itemID ) ) < static_cast<int64>( item._count ) * count )
                return false;
        }
        if ( _listTagInput.empty() )
            return true;
        // 한 아이템이 여러 줄에 맞을 수 있어 줄마다 세면 같은 것을 두 번 센다. 사본에서 실제로 꺼내 본다
        Inventory             probe = inventory;
        vector<InventorySlot> listTaken;
        for ( int32 unit = 0; unit < count; ++unit )
        {
            if ( takeInputs( probe, listTaken ) == false )
                return false;
        }
        return true;
    }

    bool RecipeDef::takeInputs( Inventory& inoutInventory, vector<InventorySlot>& outListTaken ) const
    {
        for ( const ItemStack& item : _inputs.getItems() )
        {
            const bool bTaken = RecipeCatalogInternal::takePieces(
                inoutInventory, *this, item._count, [&item]( const InventorySlot& slot, const ItemDef* )
            { return slot._itemID == item._itemID; }, outListTaken );
            if ( bTaken == false )
                return false;
        }
        for ( const RecipeTagInputDef& input : _listTagInput )
        {
            const bool bTaken = RecipeCatalogInternal::takePieces(
                inoutInventory, *this, input._count, [&input]( const InventorySlot& slot, const ItemDef* pDef )
            { return RecipeCatalogInternal::matchesInput( input, slot, pDef ); }, outListTaken );
            if ( bTaken == false )
                return false;
        }
        return true;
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
        bValid                = recipe._inputs.readLines( node, "In", context ) && bValid;
        bValid                = GameDataXML::readChildrenInto( node, "InTag", context, recipe._listTagInput ) && bValid;
        bValid                = recipe._tools.readLines( node, "Tool", context ) && bValid;
        bValid                = recipe._outputs.readLines( node, "Out", context ) && bValid;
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
        if ( pRecipe->hasInputs( inventory, count ) == false )
            return CraftResult::MissingInputs;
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
        vector<InventorySlot>     listOutput;
        for ( int32 unit = 0; unit < count; ++unit )
        {
            vector<InventorySlot> listInput;
            (void)pRecipe->takeInputs( inventory, listInput ); // 재료는 evaluate 가 봤다
            vector<InventorySlot> listUnitOutput = RecipeCatalogInternal::makeStacks( pRecipe->_outputs, 1 );
            RecipeCatalogInternal::applyInheritance( *pRecipe, inventory.getCatalog(), listInput, listUnitOutput );
            listOutput.insert( listOutput.end(), listUnitOutput.begin(), listUnitOutput.end() );
        }
        if ( inventory.addStacks( listOutput ) == false )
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
            job._listUnitInput.push_back( vector<InventorySlot>{} );
            (void)pRecipe->takeInputs( inventory, job._listUnitInput.back() ); // 재료는 evaluate 가 봤다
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
            vector<InventorySlot> listOutput = RecipeCatalogInternal::makeStacks( pRecipe->_outputs, 1 );
            RecipeCatalogInternal::applyInheritance( *pRecipe, bag.getCatalog(), job._listUnitInput.front(), listOutput );
            Inventory probe = bag; // 결과 전부의 자리를 한꺼번에 본다(줄마다 보면 앞 줄이 뒤 줄의 자리를 먹는다)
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
        io.count( RecipeCatalogInternal::kJobMinBytes, jobCount );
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
            if ( io.validate( bJobValid ) == false )
                return;
            // 꺼낸 재료는 남은 횟수만큼 있다(`update` 가 하나 끝날 때마다 앞의 것을 지운다). 횟수마다 조각 수, 조각마다 슬롯 하나
            uint32 unitCount = static_cast<uint32>( job._listUnitInput.size() );
            io.count( sizeof( uint32 ), unitCount );
            if ( io.validate( unitCount == static_cast<uint32>( job._count ) ) == false )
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

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RecipeCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( RecipeCatalog, RecipeCatalog, SW_GAME_API, RecipeCatalog::kAssetType.withLoader( AssetTypeLoader::of<RecipeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
