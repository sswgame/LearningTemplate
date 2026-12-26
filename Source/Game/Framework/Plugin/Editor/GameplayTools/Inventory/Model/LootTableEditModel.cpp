#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Inventory/Model/LootTableEditModel.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct LootTableEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`LootCatalog::loadTable`, `LootTableParams` · `LootEntryParams` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kTableElement    = "Table";
            static constexpr const utf8* kEntryElement    = "Entry";
            static constexpr const utf8* kAlwaysElement   = "Always";
            static constexpr const utf8* kWeightAttribute = "weight";
            static constexpr const utf8* kChanceAttribute = "chance";
            static constexpr const utf8* kNoneAttribute   = "none";
            static constexpr const utf8* kCurrencyLabel   = "currency: ";
            static constexpr const utf8* kTableLabel      = "table: ";

            static string makeLabel( const LootEntry& entry )
            {
                string label;
                if ( entry._currency.empty() == false )
                {
                    label = kCurrencyLabel;
                    label += entry._currency.c_str();
                }
                else if ( entry._tableID.empty() == false )
                {
                    label = kTableLabel;
                    label += entry._tableID.c_str();
                }
                else
                {
                    label = entry._itemID.c_str();
                }
                return label;
            }

            /** @brief 몫 @p share 인 줄이 @p table 을 한 번 굴릴 때 한 번이라도 뽑힐 확률입니다. 굴림 수는 런타임의 근사(`LootCatalog::computeDropChance`)와 같이 가운데 값이다. */
            static float32 computePickChance( const LootTableDef& table, float32 share )
            {
                const float32 rolls = 0.5f * static_cast<float32>( table._minRolls + table._maxRolls );
                return 1.0f - MathUtil::pow( 1.0f - MathUtil::saturate( share ), rolls );
            }
        };
    } // namespace

    LootTableEditModel::LootTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, LootCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _listTable{}
    {
    }

    bool LootTableEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void LootTableEditModel::rebuildRows()
    {
        using Internal = LootTableEditModelInternal;
        _listTable.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> listTable;
        collectChildren( getDocument().getParsed().getRootIndex(), Internal::kTableElement, listTable );
        if ( matchRuntimeCount( listTable.size(), _catalog.getCount() ) == false )
            return;
        _listTable.resize( listTable.size() );
        vector<int32> listEntry;
        vector<int32> listAlways;
        for ( size_t index = 0; index < listTable.size(); ++index )
        {
            const LootTableDef& def = _catalog.getAt( index );
            LootTableRow&       row = _listTable[index];
            row._element            = listTable[index];
            collectChildren( row._element, Internal::kEntryElement, listEntry );
            collectChildren( row._element, Internal::kAlwaysElement, listAlways );
            const bool bMatched = matchRuntimeCount( listEntry.size(), def._listEntry.size() ) && matchRuntimeCount( listAlways.size(), def._listAlways.size() );
            if ( bMatched == false )
            {
                _listTable.clear();
                return;
            }

            // 줄 것이 없는 테이블(가중치 합 0)은 런타임이 뽑기를 하지 않는다 — 몫이 모두 "없음" 이다
            float32 entryWeight = 0.0f;
            for ( const LootEntry& entry : def._listEntry )
            {
                entryWeight += entry._weight;
            }
            const float32 total = entryWeight > 0.0f ? entryWeight + def._noneWeight : 0.0f;
            row._noneShare      = total > 0.0f ? def._noneWeight / total : 1.0f;
            row._listEntry.reserve( listEntry.size() + listAlways.size() );
            for ( size_t entry = 0; entry < listEntry.size(); ++entry )
            {
                const LootEntry& item = def._listEntry[entry];
                LootEntryRow     entryRow;
                entryRow._label      = Internal::makeLabel( item );
                entryRow._value      = item._weight;
                entryRow._share      = total > 0.0f ? item._weight / total : 0.0f;
                entryRow._dropChance = item._itemID.empty() ? Internal::computePickChance( def, entryRow._share ) : _catalog.computeDropChance( def._id, item._itemID );
                entryRow._element    = listEntry[entry];
                row._listEntry.push_back( std::move( entryRow ) );
            }
            for ( size_t entry = 0; entry < listAlways.size(); ++entry )
            {
                const LootEntry& item = def._listAlways[entry];
                LootEntryRow     entryRow;
                entryRow._label      = Internal::makeLabel( item );
                entryRow._value      = item._chance;
                entryRow._share      = item._chance;
                entryRow._dropChance = item._itemID.empty() ? item._chance : _catalog.computeDropChance( def._id, item._itemID );
                entryRow._element    = listAlways[entry];
                entryRow._bAlways    = true;
                row._listEntry.push_back( std::move( entryRow ) );
            }
        }
    }

    bool LootTableEditModel::setEntryValue( uint32 table, uint32 entry, float32 value )
    {
        using Internal    = LootTableEditModelInternal;
        const bool bFound = table < _listTable.size() && entry < _listTable[table]._listEntry.size();
        if ( bFound == false )
            return false;
        const LootEntryRow& row = _listTable[table]._listEntry[entry];
        return value != row._value && setAttributes( row._element, { makeNumber( row._bAlways ? Internal::kChanceAttribute : Internal::kWeightAttribute, value ) } );
    }

    bool LootTableEditModel::setNoneWeight( uint32 table, float32 weight )
    {
        if ( table >= _listTable.size() || weight == _catalog.getAt( table )._noneWeight )
            return false;
        return setAttributes( _listTable[table]._element, { makeNumber( LootTableEditModelInternal::kNoneAttribute, weight ) } );
    }
} // namespace sw::editor
