#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartItemTableEditModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kKartItemTableEditModelField{};
        template <>
        constexpr PrivateField<&KartItemCatalog::_listRankTable> kKartItemTableEditModelField<struct ListRankTable>{};

        // 원소 이름은 런타임 로더(`KartItemCatalog::loadRankTable`)가 읽는 철자다.
        constexpr const utf8* kRankElement  = "RankTable";
        constexpr const utf8* kEntryElement = "Entry";
    } // namespace

    KartItemTableEditModel::KartItemTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<KartItemCatalog>{ stack, std::move( readInteraction ) }
        , _listRank{}
    {
    }

    void KartItemTableEditModel::rebuildRows()
    {
        _listRank.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> listRank;
        collectChildren( getDocument().getParsed().getRootIndex(), kRankElement, listRank );
        // 로더는 `<RankTable>` 을 문서 순서로 모두 넣는다(하나라도 틀리면 표 전체가 실패한다) — 번호로 짝짓는다
        if ( matchRuntimeCount( listRank.size(), kKartItemTableEditModelField<ListRankTable>.read( _runtime ).size() ) == false )
            return;
        _listRank.resize( listRank.size() );
        for ( size_t index = 0; index < listRank.size(); ++index )
        {
            _listRank[index]._element = listRank[index];
            collectChildren( listRank[index], kEntryElement, _listRank[index]._listEntry );
        }
    }

    KartRankRangeDef KartItemTableEditModel::makeRange( uint32 rank ) const
    {
        KartRankRangeDef range;
        if ( rank < _listRank.size() )
        {
            range._fromPlace = kKartItemTableEditModelField<ListRankTable>.read( _runtime )[rank]._fromPlace;
            range._toPlace   = kKartItemTableEditModelField<ListRankTable>.read( _runtime )[rank]._toPlace;
        }
        return range;
    }

    optional<int32> KartItemTableEditModel::findEntryElement( uint32 rank, uint32 entry ) const
    {
        if ( rank >= _listRank.size() || entry >= _listRank[rank]._listEntry.size() )
            return nullopt;
        return _listRank[rank]._listEntry[entry];
    }

    string_view KartItemTableEditModel::getEntryItem( uint32 rank, uint32 entry ) const
    {
        const optional<int32> element = findEntryElement( rank, entry );
        if ( element.has_value() == false )
            return {};
        return getDocument().getParsed().getElement( *element ).getAttributeValue( XMLFields::getFieldAttributeName( &WeightedItemParams::_itemID ) );
    }

    float32 KartItemTableEditModel::computeEntryChance( uint32 rank, uint32 entry ) const
    {
        const string_view item = getEntryItem( rank, entry );
        if ( item.empty() )
            return 0.0f;
        return _runtime.computeTableChance( kKartItemTableEditModelField<ListRankTable>.read( _runtime )[rank], hashed_string( item ) );
    }

    bool KartItemTableEditModel::addRank( uint32 rank )
    {
        if ( rank >= _listRank.size() )
            return false;
        int32 lastPlace = 0;
        for ( const KartRankTable& table : kKartItemTableEditModelField<ListRankTable>.read( _runtime ) )
        {
            lastPlace = MathUtil::max( lastPlace, table._toPlace );
        }
        return duplicateElement( _listRank[rank]._element, { makeInteger( XMLFields::getFieldAttributeName( &KartRankRangeDef::_fromPlace ), lastPlace + 1 ),
                                                             makeInteger( XMLFields::getFieldAttributeName( &KartRankRangeDef::_toPlace ), lastPlace + 1 ) } );
    }

    bool KartItemTableEditModel::removeRank( uint32 rank )
    {
        const bool bRemovable = rank < _listRank.size() && _listRank.size() > 1;
        return bRemovable && removeElement( _listRank[rank]._element );
    }

    bool KartItemTableEditModel::addEntry( uint32 rank, uint32 entry )
    {
        const optional<int32> element = findEntryElement( rank, entry );
        return element.has_value() && duplicateElement( *element, {} );
    }

    bool KartItemTableEditModel::removeEntry( uint32 rank, uint32 entry )
    {
        const optional<int32> element = findEntryElement( rank, entry );
        return element.has_value() && removeElement( *element );
    }
} // namespace sw::editor
