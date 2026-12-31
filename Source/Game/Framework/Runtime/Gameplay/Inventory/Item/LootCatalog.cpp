#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 굴리기 한 번에 남은 판정 수입니다(`kMaxRollSteps`). */
    struct LootCatalog::RollSteps
    {
        const GameplayContext* _pContext{ nullptr }; ///< 줄 조건을 보는 문맥(한 번 굴리는 동안 같다)
        int32                  _left{ kMaxRollSteps };
        bool                   _bExceeded{ false }; ///< 다 쓰고도 더 판정하려 했다

        /** @brief 판정 하나를 씁니다. 남은 것이 없으면 넘쳤다고 적고 false 입니다. */
        [[nodiscard]] bool spend()
        {
            _bExceeded = _bExceeded || _left <= 0;
            if ( _bExceeded )
                return false;
            --_left;
            return true;
        }
    };

    namespace
    {
        constexpr float32 kMinLootLuck = 0.01f;

        /**
         * @brief 읽은 줄(`<Entry>` · `<Always>`, 이름은 @p pElement)들을 @p outListEntry 로 옮깁니다.
         * @return `max` < `min` 이거나 주는 것이 하나가 아닌 줄이 있으면 false 입니다(줄마다 오류를 남긴다).
         */
        [[nodiscard]] bool convertEntries( const vector<LootEntryParams>& listRow, const utf8* pElement, vector<LootEntry>& outListEntry, ValidationContext& context )
        {
            bool bValid = true;
            for ( const LootEntryParams& row : listRow )
            {
                if ( row._max.has_value() && *row._max < row._min )
                {
                    context.addError( "LootTable.MaxLessMin", "<%# max=\"%#\"> is less than min=\"%#\"", pElement, *row._max, row._min );
                    bValid = false;
                    continue;
                }
                const int32 targetCount = ( row._item.empty() ? 0 : 1 ) + ( row._currency.empty() ? 0 : 1 ) + ( row._table.empty() ? 0 : 1 );
                if ( targetCount != 1 )
                {
                    context.addError( "LootTable.EntryNeedsOneTarget", "<%#> needs exactly one of item=\"...\", currency=\"...\" and table=\"...\" (found %#)", pElement, targetCount );
                    bValid = false;
                    continue;
                }
                LootEntry entry;
                entry._itemID   = row._item.key();
                entry._currency = row._currency;
                entry._tableID  = row._table.empty() ? hashed_string{} : hashed_string( row._table );
                entry._weight   = row._weight;
                entry._chance   = row._chance;
                entry._minCount = row._min;
                entry._maxCount = row._max.value_or( row._min );
                if ( ConditionExpr::compile( row._when, context.getSourceLabel(), entry._when, GameFlags::makeNameResolver() ) == false )
                {
                    context.addError( "LootTable.BadWhen", "<%# when=\"%#\"> does not compile (see the error above)", pElement, row._when.c_str() );
                    bValid = false;
                    continue;
                }
                outListEntry.push_back( std::move( entry ) );
            }
            return bValid;
        }
    } // namespace

    bool LootCatalog::isOpen( const LootEntry& entry, const GameplayContext* pContext )
    {
        return entry._when.isEmpty() || ( pContext != nullptr && entry._when.evaluate( *pContext ) );
    }

    float32 LootCatalog::getOpenWeight( const LootEntry& entry, const GameplayContext* pContext )
    {
        return entry._weight > 0.0f && isOpen( entry, pContext ) ? entry._weight : 0.0f;
    }

    XMLElementReadResult LootCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<LootCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LootCatalog::loadTable>( LootCatalog::kTableElement ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        for ( const LootTableDef& table : getAll() )
        {
            for ( const LootEntry& entry : table._listEntry )
            {
                if ( entry._tableID.empty() == false && find( entry._tableID ) == nullptr )
                    context.addWarning( "LootTable.TableRefersUnknownTable", "table '%#' refers to unknown table '%#'", table._id.c_str(), entry._tableID.c_str() );
            }
        }
        return result;
    }

    bool LootCatalog::loadTable( const XMLNode& node, ValidationContext& context )
    {
        // 기본값 · 범위는 스키마(LootTableParams · LootEntryParams)가 정한다. 오류가 있는 테이블 · 항목은 넣지 않는다(오류는 readProperties 가 남긴다).
        auto [row, bRowRead] = XMLFields::readProperties<LootTableParams>( node, context );
        if ( bRowRead == false )
            return false;
        if ( row._rollsMax.has_value() && *row._rollsMax < row._rolls )
        {
            context.addError( "LootTable.TableRollsMaxLessRolls", "table '%#' rollsMax=\"%#\" is less than rolls=\"%#\"", row._id.c_str(), *row._rollsMax, row._rolls );
            return false;
        }
        LootTableDef table;
        table._id         = row._id;
        table._minRolls   = row._rolls;
        table._maxRolls   = row._rollsMax.value_or( row._rolls );
        table._noneWeight = row._none;
        // 두 목록을 다 옮겨 틀린 줄을 한 번에 알리고, 하나라도 틀리면 테이블을 넣지 않는다(줄이 빠진 테이블은 확률이 바뀐다).
        bool bEntriesRead = convertEntries( row._listEntry, XMLFields::getFieldAttributeName( &LootTableParams::_listEntry ).c_str(), table._listEntry, context );
        bEntriesRead      = convertEntries( row._listAlways, XMLFields::getFieldAttributeName( &LootTableParams::_listAlways ).c_str(), table._listAlways, context ) && bEntriesRead;
        return bEntriesRead && GameDataXML::addUnique( table, context, *this );
    }

    bool LootCatalog::roll( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, Wallet& outWallet, float32 luck ) const
    {
        return rollInto( tableID, pContext, random, outItems, &outWallet, luck );
    }

    bool LootCatalog::roll( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, float32 luck ) const
    {
        return rollInto( tableID, pContext, random, outItems, nullptr, luck );
    }

    bool LootCatalog::isContextMissing( const LootTableDef& table, const GameplayContext* pContext ) const
    {
        RollSteps steps;
        if ( pContext != nullptr || hasCondition( table, 0, steps ) == false )
            return false;
        SW_LOG_ERROR_ID( "LootTable.ContextMissing", "loot table '%#' has lines with `when` but the caller gave no gameplay context - nothing is given", table._id.c_str() );
        return true;
    }

    bool LootCatalog::hasCondition( const LootTableDef& table, uint32 depth, RollSteps& inoutSteps ) const
    {
        for ( const vector<LootEntry>* pList : { &table._listAlways, &table._listEntry } )
        {
            for ( const LootEntry& entry : *pList )
            {
                if ( entry._when.isEmpty() == false )
                    return true;
                const bool bFollow = entry._tableID.empty() == false && depth + 1 < kDepthLimits._maxDepth;
                if ( bFollow == false || inoutSteps.spend() == false )
                    continue;
                const LootTableDef* pInner = find( entry._tableID );
                if ( pInner != nullptr && hasCondition( *pInner, depth + 1, inoutSteps ) )
                    return true;
            }
        }
        return false;
    }

    bool LootCatalog::rollInto( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck ) const
    {
        const LootTableDef* pTable = find( tableID );
        if ( pTable == nullptr || isContextMissing( *pTable, pContext ) )
            return false;
        RollSteps steps{ pContext };
        rollTable( *pTable, random, outItems, pOutWallet, MathUtil::max( kMinLootLuck, luck ), 0, steps );
        if ( steps._bExceeded )
            SW_LOG_ERROR_ID( "LootTable.RollStepLimit", "rolling loot table '%#' needed more than %# entry rolls - the rest is not given (lower rolls or break the table loop)", tableID.c_str(), kMaxRollSteps );
        return true;
    }

    void LootCatalog::giveEntry( const LootEntry& entry, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, uint32 depth, RollSteps& inoutSteps ) const
    {
        if ( entry._tableID.empty() == false )
        {
            const LootTableDef* pTable = find( entry._tableID );
            if ( pTable != nullptr && depth + 1 < kDepthLimits._maxDepth )
                rollTable( *pTable, random, outItems, pOutWallet, luck, depth + 1, inoutSteps );
            return;
        }
        const int32 count = random.nextInt( entry._minCount, entry._maxCount );
        if ( count <= 0 )
            return;
        if ( entry._currency.empty() == false )
        {
            if ( pOutWallet != nullptr )
                pOutWallet->add( entry._currency, count );
            else
                SW_LOG_ERROR_ID( "LootTable.CurrencyWithoutWallet", "loot gives currency '%#' but the caller rolled without a wallet - the amount %# is not given", entry._currency.c_str(), count );
            return;
        }
        outItems.addItem( entry._itemID, count );
    }

    void LootCatalog::rollTable( const LootTableDef& table, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, uint32 depth, RollSteps& inoutSteps ) const
    {
        for ( const LootEntry& entry : table._listAlways )
        {
            if ( isOpen( entry, inoutSteps._pContext ) == false )
                continue;
            if ( inoutSteps.spend() == false )
                return;
            if ( random.nextChance( MathUtil::saturate( entry._chance * luck ) ) )
                giveEntry( entry, random, outItems, pOutWallet, luck, depth, inoutSteps );
        }
        const auto getWeight = [pContext = inoutSteps._pContext]( const LootEntry& entry )
        { return getOpenWeight( entry, pContext ); };
        if ( DeterministicRandom32::sumWeights( table._listEntry, getWeight ) <= 0.0f )
            return; // 줄 것이 없다 — 굴림 수도 굴리지 않는다
        const int32 rollCount = random.nextInt( table._minRolls, table._maxRolls );
        for ( int32 rollIndex = 0; rollIndex < rollCount; ++rollIndex )
        {
            if ( inoutSteps.spend() == false )
                return;
            const optional<int32> index = random.pickWeightedIndex( table._listEntry, getWeight, table._noneWeight / luck );
            if ( index.has_value() ) // 비면 "없음" 몫이다
                giveEntry( table._listEntry[static_cast<size_t>( *index )], random, outItems, pOutWallet, luck, depth, inoutSteps );
        }
    }

    float32 LootCatalog::computeEntryChance( const LootEntry& entry, const hashed_string& itemID, uint32 depth, RollSteps& inoutSteps ) const
    {
        if ( entry._tableID.empty() == false )
        {
            const LootTableDef* pTable = find( entry._tableID );
            return pTable != nullptr && depth + 1 < kDepthLimits._maxDepth && inoutSteps.spend() ? computeTableChance( *pTable, itemID, depth + 1, inoutSteps ) : 0.0f;
        }
        return entry._itemID.empty() == false && entry._itemID == itemID && entry._maxCount > 0 ? 1.0f : 0.0f; // 통화 줄은 아이템 id 가 비었다
    }

    float32 LootCatalog::computeTableChance( const LootTableDef& table, const hashed_string& itemID, uint32 depth, RollSteps& inoutSteps ) const
    {
        float32 missChance = 1.0f;
        for ( const LootEntry& entry : table._listAlways )
        {
            if ( isOpen( entry, inoutSteps._pContext ) )
                missChance *= 1.0f - entry._chance * computeEntryChance( entry, itemID, depth, inoutSteps );
        }
        const auto getWeight = [pContext = inoutSteps._pContext]( const LootEntry& entry )
        { return getOpenWeight( entry, pContext ); };
        const float32 entryWeight = DeterministicRandom32::sumWeights( table._listEntry, getWeight );
        if ( entryWeight > 0.0f )
        {
            const float32 totalWeight = entryWeight + table._noneWeight;
            float32       pickChance  = 0.0f;
            for ( const LootEntry& entry : table._listEntry )
            {
                const float32 weight = getWeight( entry );
                if ( weight > 0.0f )
                    pickChance += weight / totalWeight * computeEntryChance( entry, itemID, depth, inoutSteps );
            }
            missChance *= computeMissChance( table, pickChance );
        }
        return 1.0f - missChance;
    }

    float32 LootCatalog::computeMissChance( const LootTableDef& table, float32 share )
    {
        const float32 rolls = 0.5f * static_cast<float32>( table._minRolls + table._maxRolls );
        return MathUtil::pow( 1.0f - MathUtil::saturate( share ), rolls );
    }

    float32 LootCatalog::computeDropChance( const hashed_string& tableID, const hashed_string& itemID, const GameplayContext* pContext ) const
    {
        const LootTableDef* pTable = find( tableID );
        if ( pTable == nullptr || isContextMissing( *pTable, pContext ) )
            return 0.0f;
        RollSteps     steps{ pContext };
        const float32 chance = computeTableChance( *pTable, itemID, 0, steps );
        if ( steps._bExceeded )
        {
            SW_LOG_ERROR_ID( "LootTable.DropChanceStepLimit", "drop chance of '%#' in loot table '%#' visited more than %# inner tables - deeper tables count as no drop (break the table loop)",
                             itemID.c_str(), tableID.c_str(), kMaxRollSteps );
        }
        return chance;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LootCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( LootCatalog, LootCatalog, SW_GAME_API, LootCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<LootCatalog>( MemoryTag::Game ) ) );
} // namespace sw
