#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Land/Model/AreaGraphEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        struct AreaGraphEditModelInternal
        {
            // 원소 이름은 런타임 로더(`AreaGraph::loadRoot`)가 읽는 철자다.
            static constexpr const utf8* kAreaElement = "Area";
            static constexpr const utf8* kLinkElement = "Link";

            static constexpr const utf8* kNewLinkType = "Passage"; ///< 새 연결의 종류 — 조건 없이 지나는 통로다(실제 방 그래프 넷이 모두 이 이름을 쓴다)
            static constexpr float32     kNewAreaSize = 8.0f;      ///< 새 방의 한 변(m)

            static float32 snap( float32 value ) { return MathUtil::round( value / AreaGraphEditModel::kSnapStep ) * AreaGraphEditModel::kSnapStep; }
        };
    } // namespace

    AreaGraphEditModel::AreaGraphEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<AreaGraph>{ stack, std::move( readInteraction ) }
        , _areas{}
        , _linkList{}
    {
    }

    void AreaGraphEditModel::rebuildRows()
    {
        using Internal = AreaGraphEditModelInternal;
        _areas.clear();
        _linkList.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         elements;
        collectChildren( parsed.getRootIndex(), Internal::kAreaElement, elements );
        const string idName     = XMLFields::getFieldAttributeName( &AreaDef::_id );
        const string nameName   = XMLFields::getFieldAttributeName( &AreaDef::_name );
        const string regionName = XMLFields::getFieldAttributeName( &AreaDef::_region );
        for ( const int32 element : elements )
        {
            const CatalogXMLElement& area = parsed.getElement( element );
            const string_view        id   = area.getAttributeValue( idName );
            // 값은 런타임이 읽은 것이다(적지 않은 크기의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const AreaDef* pDef = _runtime.findArea( hashed_string( id ) );
            if ( pDef == nullptr )
                continue;
            AreaRow row;
            row._id      = string( id );
            row._name    = string( area.getAttributeValue( nameName ) );
            row._region  = string( area.getAttributeValue( regionName ) );
            row._min     = float2{ pDef->_x, pDef->_y };
            row._max     = float2{ pDef->_x + pDef->_width, pDef->_y + pDef->_height };
            row._element = element;
            _areas.push_back( std::move( row ) );
        }
        collectChildren( parsed.getRootIndex(), Internal::kLinkElement, elements );
        const string fromName     = XMLFields::getFieldAttributeName( &AreaLinkParams::_from );
        const string toName       = XMLFields::getFieldAttributeName( &AreaLinkParams::_to );
        const string typeName     = XMLFields::getFieldAttributeName( &AreaLinkParams::_type );
        const string requiresName = XMLFields::getFieldAttributeName( &AreaLinkParams::_requires );
        const string oneWayName   = XMLFields::getFieldAttributeName( &AreaLinkParams::_bOneWay );
        for ( const int32 element : elements )
        {
            const CatalogXMLElement& link = parsed.getElement( element );
            const optional<uint32>   from = findArea( link.getAttributeValue( fromName ) );
            const optional<uint32>   to   = findArea( link.getAttributeValue( toName ) );
            if ( from.has_value() == false || to.has_value() == false )
                continue; // 모르는 방을 잇는 연결이 있는 파일은 로더가 읽지 않는다(행이 비어 있다)
            AreaLinkRow row;
            row._type     = string( link.getAttributeValue( typeName ) );
            row._requires = string( link.getAttributeValue( requiresName ) );
            row._from     = *from;
            row._to       = *to;
            row._element  = element;
            (void)StringUtil::tryParseBool( link.getAttributeValue( oneWayName ), row._bOneWay ); // 적지 않으면 양방향이다
            _linkList.push_back( std::move( row ) );
        }
    }

    optional<uint32> AreaGraphEditModel::findArea( string_view id ) const
    {
        return VectorUtil::findIndexIf<uint32>( _areas, [id]( const AreaRow& area )
        { return string_view( area._id ) == id; } );
    }

    bool AreaGraphEditModel::isTouching( const AreaLinkRow& link ) const
    {
        const AreaRow& from     = _areas[link._from];
        const AreaRow& to       = _areas[link._to];
        const float32  overlapX = MathUtil::min( from._max._x, to._max._x ) - MathUtil::max( from._min._x, to._min._x );
        const float32  overlapY = MathUtil::min( from._max._y, to._max._y ) - MathUtil::max( from._min._y, to._min._y );
        // 한 축은 맞닿고(0) 다른 축은 겹쳐야(> 0) 지날 문이 선다. 모서리 점 하나만 닿은 두 방은 지날 폭이 없다.
        return overlapX >= 0.0f && overlapY >= 0.0f && overlapX + overlapY > 0.0f;
    }

    bool AreaGraphEditModel::moveArea( uint32 area, const float2& corner )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( area >= _areas.size() )
            return false;
        const AreaRow&                 row = _areas[area];
        const float2                   snapped{ Internal::snap( corner._x ), Internal::snap( corner._y ) };
        vector<CatalogXMLNewAttribute> attributes;
        if ( snapped._x != row._min._x )
            attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_x ), snapped._x ) );
        if ( snapped._y != row._min._y )
            attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_y ), snapped._y ) );
        return attributes.empty() == false && setAttributes( row._element, attributes );
    }

    bool AreaGraphEditModel::resizeArea( uint32 area, const float2& corner )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( area >= _areas.size() )
            return false;
        const AreaRow&                 row = _areas[area];
        const float2                   snapped{ MathUtil::max( Internal::snap( corner._x ), row._min._x + kSnapStep ), MathUtil::max( Internal::snap( corner._y ), row._min._y + kSnapStep ) };
        vector<CatalogXMLNewAttribute> attributes;
        if ( snapped._x != row._max._x )
            attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_width ), snapped._x - row._min._x ) );
        if ( snapped._y != row._max._y )
            attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_height ), snapped._y - row._min._y ) );
        return attributes.empty() == false && setAttributes( row._element, attributes );
    }

    bool AreaGraphEditModel::setAreaName( uint32 area, string_view name )
    {
        return area < _areas.size() && setText( _areas[area]._element, XMLFields::getFieldAttributeName( &AreaDef::_name ), name );
    }

    bool AreaGraphEditModel::setAreaRegion( uint32 area, string_view region )
    {
        return area < _areas.size() && setText( _areas[area]._element, XMLFields::getFieldAttributeName( &AreaDef::_region ), region );
    }

    optional<uint32> AreaGraphEditModel::addArea( uint32 neighbor )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( isRuntimeLoaded() == false )
            return nullopt;
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = _areas.size() + 1;; ++number )
        {
            formatstring( id, "area%#", number );
            if ( findArea( id.c_str() ).has_value() == false )
                break;
        }
        // 모든 방의 오른쪽 끝에 놓아 어느 방과도 겹치지 않는다(겹치면 `findAreaAt` 이 앞 방만 준다)
        float2 corner{ _areas.empty() ? 0.0f : _areas.front()._max._x, 0.0f };
        for ( const AreaRow& row : _areas )
        {
            corner._x = MathUtil::max( corner._x, row._max._x );
        }
        const AreaRow* pNeighbor = neighbor < _areas.size() ? &_areas[neighbor] : nullptr;
        if ( pNeighbor != nullptr )
            corner._y = pNeighbor->_min._y;
        vector<CatalogXMLNewAttribute> attributes{
            CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &AreaDef::_id ), id.c_str() }
        };
        if ( pNeighbor != nullptr && pNeighbor->_region.empty() == false )
            attributes.push_back( CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &AreaDef::_region ), pNeighbor->_region } );
        attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_x ), corner._x ) );
        attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_y ), corner._y ) );
        attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_width ), Internal::kNewAreaSize ) );
        attributes.push_back( makeNumber( XMLFields::getFieldAttributeName( &AreaDef::_height ), Internal::kNewAreaSize ) );
        if ( addElement( getDocument().getParsed().getRootIndex(), Internal::kAreaElement, attributes ) == false )
            return nullopt;
        return findArea( id.c_str() );
    }

    bool AreaGraphEditModel::removeArea( uint32 area )
    {
        if ( area >= _areas.size() )
            return false;
        vector<int32> elements{ _areas[area]._element };
        for ( const AreaLinkRow& link : _linkList )
        {
            if ( link._from == area || link._to == area )
                elements.push_back( link._element );
        }
        return editElements( {}, std::move( elements ) );
    }

    bool AreaGraphEditModel::addLink( uint32 from, uint32 to )
    {
        using Internal            = AreaGraphEditModelInternal;
        const bool bTwoAreas      = from < _areas.size() && to < _areas.size() && from != to;
        const bool bAlreadyLinked = ContainerUtil::containsIf( _linkList, [from, to]( const AreaLinkRow& link )
        { return ( link._from == from && link._to == to ) || ( link._from == to && link._to == from ); } );
        if ( bTwoAreas == false || bAlreadyLinked )
            return false;
        return addElement( getDocument().getParsed().getRootIndex(), Internal::kLinkElement,
                           {
                               CatalogXMLNewAttribute{XMLFields::getFieldAttributeName( &AreaLinkParams::_from ),       _areas[from]._id},
                               CatalogXMLNewAttribute{  XMLFields::getFieldAttributeName( &AreaLinkParams::_to ),         _areas[to]._id},
                               CatalogXMLNewAttribute{XMLFields::getFieldAttributeName( &AreaLinkParams::_type ), Internal::kNewLinkType}
        } );
    }

    bool AreaGraphEditModel::removeLink( uint32 link )
    {
        return link < _linkList.size() && removeElement( _linkList[link]._element );
    }

    bool AreaGraphEditModel::setLinkType( uint32 link, string_view type )
    {
        return link < _linkList.size() && setText( _linkList[link]._element, XMLFields::getFieldAttributeName( &AreaLinkParams::_type ), type );
    }

    bool AreaGraphEditModel::setLinkCondition( uint32 link, string_view condition )
    {
        return link < _linkList.size() && setText( _linkList[link]._element, XMLFields::getFieldAttributeName( &AreaLinkParams::_requires ), condition );
    }

    bool AreaGraphEditModel::setLinkOneWay( uint32 link, bool bOneWay )
    {
        if ( link >= _linkList.size() || _linkList[link]._bOneWay == bOneWay )
            return false;
        return setText( _linkList[link]._element, XMLFields::getFieldAttributeName( &AreaLinkParams::_bOneWay ), bOneWay ? string_view( "true" ) : string_view{} );
    }
} // namespace sw::editor
