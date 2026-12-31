#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Inventory/Model/LootTableEditModel.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

namespace sw::editor
{
    namespace
    {
        constexpr const utf8* kCurrencyLabel = "currency: ";
        constexpr const utf8* kTableLabel    = "table: ";

        string makeLootEntryLabel( const LootEntry& entry )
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
    } // namespace

    LootTableEditModel::LootTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<LootCatalog>{ stack, std::move( readInteraction ) }
        , _listTable{}
    {
    }

    void LootTableEditModel::rebuildRows()
    {
        _listTable.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> listTable;
        collectChildren( getDocument().getParsed().getRootIndex(), LootCatalog::kTableElement, listTable );
        if ( matchRuntimeCount( listTable.size(), _runtime.getCount() ) == false )
            return;
        _listTable.resize( listTable.size() );
        vector<int32> listEntry;
        vector<int32> listAlways;
        const string  entryName  = XMLFields::getFieldAttributeName( &LootTableParams::_listEntry );
        const string  alwaysName = XMLFields::getFieldAttributeName( &LootTableParams::_listAlways );
        for ( size_t index = 0; index < listTable.size(); ++index )
        {
            const LootTableDef& def = _runtime.getAt( index );
            Row&                row = _listTable[index];
            row._element            = listTable[index];
            collectChildren( row._element, entryName, listEntry );
            collectChildren( row._element, alwaysName, listAlways );
            const bool bMatched = matchRuntimeCount( listEntry.size(), def._listEntry.size() ) && matchRuntimeCount( listAlways.size(), def._listAlways.size() );
            if ( bMatched == false )
            {
                _listTable.clear();
                return;
            }

            // 줄 조건은 새 게임 상태(플래그 · 평판이 빈 문맥)로 본다. 줄 것이 없는 테이블(가중치 합 0)은 런타임이 뽑기를 하지 않는다 — 몫이 모두 "없음" 이다
            const GameplayContext newGame{};
            float32               entryWeight = 0.0f;
            for ( const LootEntry& entry : def._listEntry )
            {
                entryWeight += LootCatalog::getOpenWeight( entry, &newGame );
            }
            const float32 total = entryWeight > 0.0f ? entryWeight + def._noneWeight : 0.0f;
            row._noneShare      = total > 0.0f ? def._noneWeight / total : 1.0f;
            row._listEntry.reserve( listEntry.size() + listAlways.size() );
            for ( size_t entry = 0; entry < listEntry.size(); ++entry )
            {
                const LootEntry& item = def._listEntry[entry];
                Row::EntryRow    entryRow;
                entryRow._label      = makeLootEntryLabel( item );
                entryRow._value      = item._weight;
                entryRow._share      = total > 0.0f ? LootCatalog::getOpenWeight( item, &newGame ) / total : 0.0f;
                entryRow._dropChance = item._itemID.empty() ? 1.0f - LootCatalog::computeMissChance( def, entryRow._share ) : _runtime.computeDropChance( def._id, item._itemID, &newGame );
                entryRow._element    = listEntry[entry];
                row._listEntry.push_back( std::move( entryRow ) );
            }
            for ( size_t entry = 0; entry < listAlways.size(); ++entry )
            {
                const LootEntry& item = def._listAlways[entry];
                Row::EntryRow    entryRow;
                entryRow._label          = makeLootEntryLabel( item );
                entryRow._value          = item._chance;
                entryRow._share          = item._chance;
                const float32 openChance = LootCatalog::isOpen( item, &newGame ) ? item._chance : 0.0f;
                entryRow._dropChance     = item._itemID.empty() ? openChance : _runtime.computeDropChance( def._id, item._itemID, &newGame );
                entryRow._element        = listAlways[entry];
                entryRow._bAlways        = true;
                row._listEntry.push_back( std::move( entryRow ) );
            }
        }
    }

    bool LootTableEditModel::setEntryValue( uint32 table, uint32 entry, float32 value )
    {
        const bool bFound = table < _listTable.size() && entry < _listTable[table]._listEntry.size();
        if ( bFound == false )
            return false;
        const Row::EntryRow& row  = _listTable[table]._listEntry[entry];
        const string         name = row._bAlways ? XMLFields::getFieldAttributeName( &LootEntryParams::_chance ) : XMLFields::getFieldAttributeName( &LootEntryParams::_weight );
        return value != row._value && setAttributes( row._element, { makeNumber( name, value ) } );
    }

    bool LootTableEditModel::setNoneWeight( uint32 table, float32 weight )
    {
        if ( table >= _listTable.size() || weight == _runtime.getAt( table )._noneWeight )
            return false;
        return setAttributes( _listTable[table]._element, { makeNumber( XMLFields::getFieldAttributeName( &LootTableParams::_none ), weight ) } );
    }
} // namespace sw::editor
