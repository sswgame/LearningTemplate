#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Inventory/LootCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemStackList.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        /**
         * @brief `<Entry>` · `<Always>` 하나를 스키마(`LootEntryRowDef`)로 읽어 @p outEntry 를 채웁니다.
         * @return 모르는 속성 · 범위 밖 값 · `max` < `min` 이면 false 입니다(오류는 이름과 함께 남긴다).
         */
        [[nodiscard]] bool readLootEntry( const XMLNode& node, ValidationContext& context, LootEntry& outEntry )
        {
            LootEntryRowDef row;
            if ( XMLFields::readProperties( node, row, context ) == false )
                return false;
            const bool bHasMax = XMLFields::findFieldAttribute( node, row, row._max ) != nullptr;
            if ( bHasMax && row._max < row._min )
            {
                context.addError( "LootTable.MaxLessMin", "<%# max=\"%#\"> is less than min=\"%#\"", node.getName(), row._max, row._min );
                return false;
            }
            const int32 targetCount = ( row._item.empty() ? 0 : 1 ) + ( row._currency.empty() ? 0 : 1 ) + ( row._table.empty() ? 0 : 1 );
            if ( targetCount != 1 )
            {
                context.addError( "LootTable.EntryNeedsOneTarget", "<%#> needs exactly one of item=\"...\", currency=\"...\" and table=\"...\" (found %#)", node.getName(), targetCount );
                return false;
            }
            outEntry._itemID   = row._item.key();
            outEntry._currency = row._currency;
            outEntry._tableID  = row._table.empty() ? hashed_string{} : hashed_string( row._table );
            outEntry._weight   = row._weight;
            outEntry._chance   = row._chance;
            outEntry._minCount = row._min;
            outEntry._maxCount = bHasMax ? row._max : row._min;
            return true;
        }

        /** @brief 뽑기 줄의 가중치입니다. 음수는 고르기 · 확률 계산이 0 으로 친다(`GameRandom::sumWeights`). */
        float32 getEntryWeight( const LootEntry& entry )
        {
            return entry._weight > 0.0f ? entry._weight : 0.0f;
        }
    } // namespace
} // namespace sw

namespace sw
{
    uint32 LootCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<LootCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LootCatalog::loadTable>( "Table" ),
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
        for ( const LootTableDef& table : getAll() )
        {
            for ( const LootEntry& entry : table._listEntry )
            {
                if ( entry._tableID.empty() == false && find( entry._tableID ) == nullptr )
                    context.addWarning( "LootTable.TableRefersUnknownTable", "table '%#' refers to unknown table '%#'", table._id.c_str(), entry._tableID.c_str() );
            }
        }
        return result._loadedCount;
    }

    bool LootCatalog::loadTable( const XMLNode& node, ValidationContext& context )
    {
        // 테이블 판정은 문맥에 적는다.
        const utf8* pID = XMLReadUtil::findRequiredID( node, context );
        if ( pID == nullptr )
        {
            return false;
        }
        // 기본값 · 범위는 스키마(LootTableRowDef · LootEntryRowDef)가 정한다. 오류가 있는 테이블 · 항목은 넣지 않는다(오류는 readProperties 가 남긴다).
        LootTableRowDef row;
        if ( XMLFields::readProperties( node, row, context, { "id" } ) == false )
            return false;
        const bool bHasRollsMax = XMLFields::findFieldAttribute( node, row, row._rollsMax ) != nullptr;
        if ( bHasRollsMax && row._rollsMax < row._rolls )
        {
            context.addError( "LootTable.TableRollsMaxLessRolls", "table '%#' rollsMax=\"%#\" is less than rolls=\"%#\"", pID, row._rollsMax, row._rolls );
            return false;
        }
        LootTableDef table;
        table._id            = hashed_string( pID );
        table._minRolls      = row._rolls;
        table._maxRolls      = bHasRollsMax ? row._rollsMax : row._rolls;
        table._noneWeight    = row._none;
        const auto readEntry = [&]( const XMLNode& child, LootEntry& outEntry )
        { return readLootEntry( child, context, outEntry ); };
        (void)GameDataXML::readChildrenInto( node, "Entry", table._listEntry, readEntry );   // 틀린 줄은 읽기가 오류를 남기고 그 줄만 빠진다(테이블은 선다)
        (void)GameDataXML::readChildrenInto( node, "Always", table._listAlways, readEntry ); // 위와 같다
        add( table );
        return true;
    }

    bool LootCatalog::roll( const hashed_string& tableID, GameRandom& random, ItemStackList& outItems, Wallet& outWallet, float32 luck ) const
    {
        return rollInto( tableID, random, outItems, &outWallet, luck );
    }

    bool LootCatalog::roll( const hashed_string& tableID, GameRandom& random, ItemStackList& outItems, float32 luck ) const
    {
        return rollInto( tableID, random, outItems, nullptr, luck );
    }

    bool LootCatalog::rollInto( const hashed_string& tableID, GameRandom& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck ) const
    {
        const LootTableDef* pTable = find( tableID );
        if ( pTable == nullptr )
            return false;
        rollTable( *pTable, random, outItems, pOutWallet, MathUtil::max( 0.01f, luck ), 0 );
        return true;
    }

    void LootCatalog::giveEntry( const LootEntry& entry, GameRandom& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, int32 depth ) const
    {
        if ( entry._tableID.empty() == false )
        {
            const LootTableDef* pTable = find( entry._tableID );
            if ( pTable != nullptr && depth + 1 < kMaxDepth )
                rollTable( *pTable, random, outItems, pOutWallet, luck, depth + 1 );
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

    void LootCatalog::rollTable( const LootTableDef& table, GameRandom& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, int32 depth ) const
    {
        for ( const LootEntry& entry : table._listAlways )
        {
            if ( random.nextChance( MathUtil::saturate( entry._chance * luck ) ) )
                giveEntry( entry, random, outItems, pOutWallet, luck, depth );
        }
        if ( GameRandom::sumWeights( table._listEntry, getEntryWeight ) <= 0.0f )
            return; // 줄 것이 없다 — 굴림 수도 굴리지 않는다
        const int32 rollCount = random.nextInt( table._minRolls, table._maxRolls );
        for ( int32 rollIndex = 0; rollIndex < rollCount; ++rollIndex )
        {
            const optional<int32> index = random.pickWeightedIndex( table._listEntry, getEntryWeight, table._noneWeight / luck );
            if ( index.has_value() ) // 비면 "없음" 몫이다
                giveEntry( table._listEntry[static_cast<size_t>( *index )], random, outItems, pOutWallet, luck, depth );
        }
    }

    float32 LootCatalog::computeEntryChance( const LootEntry& entry, const hashed_string& itemID, int32 depth ) const
    {
        if ( entry._tableID.empty() == false )
        {
            const LootTableDef* pTable = find( entry._tableID );
            return pTable != nullptr && depth + 1 < kMaxDepth ? computeTableChance( *pTable, itemID, depth + 1 ) : 0.0f;
        }
        return entry._itemID.empty() == false && entry._itemID == itemID && entry._maxCount > 0 ? 1.0f : 0.0f; // 통화 줄은 아이템 id 가 비었다
    }

    float32 LootCatalog::computeTableChance( const LootTableDef& table, const hashed_string& itemID, int32 depth ) const
    {
        float32 missChance = 1.0f;
        for ( const LootEntry& entry : table._listAlways )
        {
            missChance *= 1.0f - entry._chance * computeEntryChance( entry, itemID, depth );
        }
        const float32 entryWeight = GameRandom::sumWeights( table._listEntry, getEntryWeight );
        if ( entryWeight > 0.0f )
        {
            const float32 totalWeight = entryWeight + table._noneWeight;
            float32       pickChance  = 0.0f;
            for ( const LootEntry& entry : table._listEntry )
            {
                pickChance += getEntryWeight( entry ) / totalWeight * computeEntryChance( entry, itemID, depth );
            }
            const float32 rolls = 0.5f * static_cast<float32>( table._minRolls + table._maxRolls );
            missChance *= MathUtil::pow( 1.0f - MathUtil::saturate( pickChance ), rolls );
        }
        return 1.0f - missChance;
    }

    float32 LootCatalog::computeDropChance( const hashed_string& tableID, const hashed_string& itemID ) const
    {
        const LootTableDef* pTable = find( tableID );
        return pTable != nullptr ? computeTableChance( *pTable, itemID, 0 ) : 0.0f;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LootCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( LootCatalog, LootCatalog, SW_GF_API, LootCatalog::kAssetType.withLoader( AssetTypeLoader::of<LootCatalog>( MemoryTag::Game ) ) );
} // namespace sw
