#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Land/Model/AreaGraphEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

namespace sw::editor
{
    namespace
    {
        struct AreaGraphEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`AreaGraph::loadRoot`, `AreaDef` · `AreaLinkParams` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kAreaElement       = "Area";
            static constexpr const utf8* kLinkElement       = "Link";
            static constexpr const utf8* kIDAttribute       = "id";
            static constexpr const utf8* kNameAttribute     = "name";
            static constexpr const utf8* kRegionAttribute   = "region";
            static constexpr const utf8* kXAttribute        = "x";
            static constexpr const utf8* kYAttribute        = "y";
            static constexpr const utf8* kWidthAttribute    = "w";
            static constexpr const utf8* kHeightAttribute   = "h";
            static constexpr const utf8* kFromAttribute     = "from";
            static constexpr const utf8* kToAttribute       = "to";
            static constexpr const utf8* kKindAttribute     = "kind";
            static constexpr const utf8* kRequiresAttribute = "requires";
            static constexpr const utf8* kOneWayAttribute   = "oneWay";

            static constexpr const utf8* kNewLinkKind = "Passage"; ///< 새 연결의 종류 — 조건 없이 지나는 통로다(실제 방 그래프 넷이 모두 이 이름을 쓴다)
            static constexpr float32     kNewAreaSize = 8.0f;      ///< 새 방의 한 변(m)

            static float32 snap( float32 value ) { return MathUtil::round( value / AreaGraphEditModel::kSnapStep ) * AreaGraphEditModel::kSnapStep; }
        };
    } // namespace

    AreaGraphEditModel::AreaGraphEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, AreaGraph::kAssetType, std::move( readInteraction ) }
        , _graph{}
        , _listArea{}
        , _listLink{}
    {
    }

    bool AreaGraphEditModel::loadRuntime( string_view text )
    {
        return _graph.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void AreaGraphEditModel::rebuildRows()
    {
        using Internal = AreaGraphEditModelInternal;
        _listArea.clear();
        _listLink.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listElement;
        collectChildren( parsed.getRootIndex(), Internal::kAreaElement, listElement );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement& area = parsed.getElement( element );
            const string_view        id   = area.getAttributeValue( Internal::kIDAttribute );
            // 값은 런타임이 읽은 것이다(적지 않은 크기의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const AreaDef* pDef = _graph.findArea( hashed_string( id ) );
            if ( pDef == nullptr )
                continue;
            AreaRow row;
            row._id      = string( id );
            row._name    = string( area.getAttributeValue( Internal::kNameAttribute ) );
            row._region  = string( area.getAttributeValue( Internal::kRegionAttribute ) );
            row._min     = float2{ pDef->_x, pDef->_y };
            row._max     = float2{ pDef->_x + pDef->_width, pDef->_y + pDef->_height };
            row._element = element;
            _listArea.push_back( std::move( row ) );
        }
        collectChildren( parsed.getRootIndex(), Internal::kLinkElement, listElement );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement& link = parsed.getElement( element );
            const optional<uint32>   from = findArea( link.getAttributeValue( Internal::kFromAttribute ) );
            const optional<uint32>   to   = findArea( link.getAttributeValue( Internal::kToAttribute ) );
            if ( from.has_value() == false || to.has_value() == false )
                continue; // 모르는 방을 잇는 연결이 있는 파일은 로더가 읽지 않는다(행이 비어 있다)
            AreaLinkRow row;
            row._kind     = string( link.getAttributeValue( Internal::kKindAttribute ) );
            row._requires = string( link.getAttributeValue( Internal::kRequiresAttribute ) );
            row._from     = *from;
            row._to       = *to;
            row._element  = element;
            (void)StringUtil::tryParseBool( link.getAttributeValue( Internal::kOneWayAttribute ), row._bOneWay ); // 적지 않으면 양방향이다
            _listLink.push_back( std::move( row ) );
        }
    }

    optional<uint32> AreaGraphEditModel::findArea( string_view id ) const
    {
        for ( uint32 area = 0; area < static_cast<uint32>( _listArea.size() ); ++area )
        {
            if ( string_view( _listArea[area]._id ) == id )
                return area;
        }
        return nullopt;
    }

    bool AreaGraphEditModel::isTouching( const AreaLinkRow& link ) const
    {
        const AreaRow& from     = _listArea[link._from];
        const AreaRow& to       = _listArea[link._to];
        const float32  overlapX = MathUtil::min( from._max._x, to._max._x ) - MathUtil::max( from._min._x, to._min._x );
        const float32  overlapY = MathUtil::min( from._max._y, to._max._y ) - MathUtil::max( from._min._y, to._min._y );
        // 한 축은 맞닿고(0) 다른 축은 겹쳐야(> 0) 지날 문이 선다. 모서리 점 하나만 닿은 두 방은 지날 폭이 없다.
        return overlapX >= 0.0f && overlapY >= 0.0f && overlapX + overlapY > 0.0f;
    }

    bool AreaGraphEditModel::moveArea( uint32 area, const float2& corner )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( area >= _listArea.size() )
            return false;
        const AreaRow&                 row = _listArea[area];
        const float2                   snapped{ Internal::snap( corner._x ), Internal::snap( corner._y ) };
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( snapped._x != row._min._x )
            listAttribute.push_back( makeNumber( Internal::kXAttribute, snapped._x ) );
        if ( snapped._y != row._min._y )
            listAttribute.push_back( makeNumber( Internal::kYAttribute, snapped._y ) );
        return listAttribute.empty() == false && setAttributes( row._element, listAttribute );
    }

    bool AreaGraphEditModel::resizeArea( uint32 area, const float2& corner )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( area >= _listArea.size() )
            return false;
        const AreaRow&                 row = _listArea[area];
        const float2                   snapped{ MathUtil::max( Internal::snap( corner._x ), row._min._x + kSnapStep ), MathUtil::max( Internal::snap( corner._y ), row._min._y + kSnapStep ) };
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( snapped._x != row._max._x )
            listAttribute.push_back( makeNumber( Internal::kWidthAttribute, snapped._x - row._min._x ) );
        if ( snapped._y != row._max._y )
            listAttribute.push_back( makeNumber( Internal::kHeightAttribute, snapped._y - row._min._y ) );
        return listAttribute.empty() == false && setAttributes( row._element, listAttribute );
    }

    bool AreaGraphEditModel::setText( int32 element, string_view name, string_view value )
    {
        const CatalogXMLElement& row = getDocument().getParsed().getElement( element );
        if ( row.getAttributeValue( name ) == value )
            return false;
        if ( value.empty() )
            return removeAttribute( element, name );
        return setAttributes( element, {
                                           CatalogXMLNewAttribute{ string( name ), string( value ) }
        } );
    }

    bool AreaGraphEditModel::setAreaName( uint32 area, string_view name )
    {
        return area < _listArea.size() && setText( _listArea[area]._element, AreaGraphEditModelInternal::kNameAttribute, name );
    }

    bool AreaGraphEditModel::setAreaRegion( uint32 area, string_view region )
    {
        return area < _listArea.size() && setText( _listArea[area]._element, AreaGraphEditModelInternal::kRegionAttribute, region );
    }

    optional<uint32> AreaGraphEditModel::addArea( uint32 neighbor )
    {
        using Internal = AreaGraphEditModelInternal;
        if ( isRuntimeLoaded() == false )
            return nullopt;
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = _listArea.size() + 1;; ++number )
        {
            formatstring( id, "area%#", number );
            if ( findArea( id.c_str() ).has_value() == false )
                break;
        }
        // 모든 방의 오른쪽 끝에 놓아 어느 방과도 겹치지 않는다(겹치면 `findAreaAt` 이 앞 방만 준다)
        float2 corner{ _listArea.empty() ? 0.0f : _listArea.front()._max._x, 0.0f };
        for ( const AreaRow& row : _listArea )
        {
            corner._x = MathUtil::max( corner._x, row._max._x );
        }
        const AreaRow* pNeighbor = neighbor < _listArea.size() ? &_listArea[neighbor] : nullptr;
        if ( pNeighbor != nullptr )
            corner._y = pNeighbor->_min._y;
        vector<CatalogXMLNewAttribute> listAttribute{
            CatalogXMLNewAttribute{ Internal::kIDAttribute, id.c_str() }
        };
        if ( pNeighbor != nullptr && pNeighbor->_region.empty() == false )
            listAttribute.push_back( CatalogXMLNewAttribute{ Internal::kRegionAttribute, pNeighbor->_region } );
        listAttribute.push_back( makeNumber( Internal::kXAttribute, corner._x ) );
        listAttribute.push_back( makeNumber( Internal::kYAttribute, corner._y ) );
        listAttribute.push_back( makeNumber( Internal::kWidthAttribute, Internal::kNewAreaSize ) );
        listAttribute.push_back( makeNumber( Internal::kHeightAttribute, Internal::kNewAreaSize ) );
        if ( addElement( getDocument().getParsed().getRootIndex(), Internal::kAreaElement, listAttribute ) == false )
            return nullopt;
        return findArea( id.c_str() );
    }

    bool AreaGraphEditModel::removeArea( uint32 area )
    {
        if ( area >= _listArea.size() )
            return false;
        vector<int32> listElement{ _listArea[area]._element };
        for ( const AreaLinkRow& link : _listLink )
        {
            if ( link._from == area || link._to == area )
                listElement.push_back( link._element );
        }
        return editElements( {}, std::move( listElement ) );
    }

    bool AreaGraphEditModel::addLink( uint32 from, uint32 to )
    {
        using Internal            = AreaGraphEditModelInternal;
        const bool bTwoAreas      = from < _listArea.size() && to < _listArea.size() && from != to;
        const bool bAlreadyLinked = ContainerUtil::containsIf( _listLink, [from, to]( const AreaLinkRow& link )
        { return ( link._from == from && link._to == to ) || ( link._from == to && link._to == from ); } );
        if ( bTwoAreas == false || bAlreadyLinked )
            return false;
        return addElement( getDocument().getParsed().getRootIndex(), Internal::kLinkElement,
                           {
                               CatalogXMLNewAttribute{Internal::kFromAttribute,    _listArea[from]._id},
                               CatalogXMLNewAttribute{  Internal::kToAttribute,      _listArea[to]._id},
                               CatalogXMLNewAttribute{Internal::kKindAttribute, Internal::kNewLinkKind}
        } );
    }

    bool AreaGraphEditModel::removeLink( uint32 link )
    {
        return link < _listLink.size() && removeElement( _listLink[link]._element );
    }

    bool AreaGraphEditModel::setLinkKind( uint32 link, string_view kind )
    {
        return link < _listLink.size() && setText( _listLink[link]._element, AreaGraphEditModelInternal::kKindAttribute, kind );
    }

    bool AreaGraphEditModel::setLinkCondition( uint32 link, string_view condition )
    {
        return link < _listLink.size() && setText( _listLink[link]._element, AreaGraphEditModelInternal::kRequiresAttribute, condition );
    }

    bool AreaGraphEditModel::setLinkOneWay( uint32 link, bool bOneWay )
    {
        if ( link >= _listLink.size() || _listLink[link]._bOneWay == bOneWay )
            return false;
        return setText( _listLink[link]._element, AreaGraphEditModelInternal::kOneWayAttribute, bOneWay ? string_view( "true" ) : string_view{} );
    }
} // namespace sw::editor
