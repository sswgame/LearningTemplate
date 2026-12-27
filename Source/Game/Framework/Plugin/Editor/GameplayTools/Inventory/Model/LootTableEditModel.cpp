#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Inventory/Model/LootTableEditModel.h"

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
        };
    } // namespace

    LootTableEditModel::LootTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, LootCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _tables{}
    {
    }

    bool LootTableEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void LootTableEditModel::rebuildRows()
    {
        using Internal = LootTableEditModelInternal;
        _tables.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> tables;
        collectChildren( getDocument().getParsed().getRootIndex(), Internal::kTableElement, tables );
        if ( matchRuntimeCount( tables.size(), _catalog.getCount() ) == false )
            return;
        _tables.resize( tables.size() );
        vector<int32> entries;
        vector<int32> alwaysList;
        for ( size_t index = 0; index < tables.size(); ++index )
        {
            const LootTableDef& def = _catalog.getAt( index );
            LootTableRow&       row = _tables[index];
            row._element            = tables[index];
            collectChildren( row._element, Internal::kEntryElement, entries );
            collectChildren( row._element, Internal::kAlwaysElement, alwaysList );
            const bool bMatched = matchRuntimeCount( entries.size(), def._entryList.size() ) && matchRuntimeCount( alwaysList.size(), def._alwaysList.size() );
            if ( bMatched == false )
            {
                _tables.clear();
                return;
            }

            // 줄 것이 없는 테이블(가중치 합 0)은 런타임이 뽑기를 하지 않는다 — 몫이 모두 "없음" 이다
            float32 entryWeight = 0.0f;
            for ( const LootEntry& entry : def._entryList )
            {
                entryWeight += entry._weight;
            }
            const float32 total = entryWeight > 0.0f ? entryWeight + def._noneWeight : 0.0f;
            row._noneShare      = total > 0.0f ? def._noneWeight / total : 1.0f;
            row._entryList.reserve( entries.size() + alwaysList.size() );
            for ( size_t entry = 0; entry < entries.size(); ++entry )
            {
                const LootEntry& item = def._entryList[entry];
                LootEntryRow     entryRow;
                entryRow._label      = Internal::makeLabel( item );
                entryRow._value      = item._weight;
                entryRow._share      = total > 0.0f ? item._weight / total : 0.0f;
                entryRow._dropChance = item._itemID.empty() ? 1.0f - LootCatalog::computeMissChance( def, entryRow._share ) : _catalog.computeDropChance( def._id, item._itemID );
                entryRow._element    = entries[entry];
                row._entryList.push_back( std::move( entryRow ) );
            }
            for ( size_t entry = 0; entry < alwaysList.size(); ++entry )
            {
                const LootEntry& item = def._alwaysList[entry];
                LootEntryRow     entryRow;
                entryRow._label      = Internal::makeLabel( item );
                entryRow._value      = item._chance;
                entryRow._share      = item._chance;
                entryRow._dropChance = item._itemID.empty() ? item._chance : _catalog.computeDropChance( def._id, item._itemID );
                entryRow._element    = alwaysList[entry];
                entryRow._bAlways    = true;
                row._entryList.push_back( std::move( entryRow ) );
            }
        }
    }

    bool LootTableEditModel::setEntryValue( uint32 table, uint32 entry, float32 value )
    {
        using Internal    = LootTableEditModelInternal;
        const bool bFound = table < _tables.size() && entry < _tables[table]._entryList.size();
        if ( bFound == false )
            return false;
        const LootEntryRow& row = _tables[table]._entryList[entry];
        return value != row._value && setAttributes( row._element, { makeNumber( row._bAlways ? Internal::kChanceAttribute : Internal::kWeightAttribute, value ) } );
    }

    bool LootTableEditModel::setNoneWeight( uint32 table, float32 weight )
    {
        if ( table >= _tables.size() || weight == _catalog.getAt( table )._noneWeight )
            return false;
        return setAttributes( _tables[table]._element, { makeNumber( LootTableEditModelInternal::kNoneAttribute, weight ) } );
    }
} // namespace sw::editor
