#include "pch.h"

#include "Editor/Panels/Catalog/Model/CatalogChildDraft.h"

#include "Editor/Panels/Catalog/Model/CatalogInheritanceView.h"

#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    CatalogChildDraft::CatalogChildDraft( string_view text, int32 rowIndex, CatalogDocument& document )
        : _text{ text }
        , _parsed{}
        , _rowIndex{ rowIndex }
        , _document{ document }
    {
        (void)_parsed.parse( _text ); // 문서가 이미 훑은 글이다
    }

    optional<int32> CatalogChildDraft::find( const CatalogChildPath& path ) const
    {
        optional<int32> index = _rowIndex;
        for ( const CatalogChildStep& step : path )
        {
            index = CatalogInheritanceView::findWrittenChild( _parsed, index, step );
        }
        return index;
    }

    optional<int32> CatalogChildDraft::ensure( const CatalogChildPath& path )
    {
        int32 index = _rowIndex;
        for ( const CatalogChildStep& step : path )
        {
            const optional<int32> written = CatalogInheritanceView::findWrittenChild( _parsed, index, step );
            if ( written.has_value() )
            {
                index = *written;
                continue;
            }
            vector<CatalogXMLNewAttribute> listAttribute;
            if ( step._keyAttribute.empty() == false )
                listAttribute.push_back( CatalogXMLNewAttribute{ step._keyAttribute, step._key } );
            if ( appendChild( index, step._name, listAttribute ) == false )
                return nullopt;
            index = get( index )._listChild.back();
        }
        return index;
    }

    bool CatalogChildDraft::appendChild( int32 ownerIndex, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        return accept( CatalogXMLText::appendChildElement( _text, get( ownerIndex ), _parsed.getElements(), name, listAttribute ) );
    }

    bool CatalogChildDraft::moveToEnd( int32 elementIndex )
    {
        const CatalogXMLElement& element    = get( elementIndex );
        const int32              ownerIndex = element._parent.value(); // 자식 경로의 원소라 루트가 아니다
        if ( get( ownerIndex )._listChild.back() == elementIndex )
            return true;
        const string raw{ string_view( _text ).substr( element._begin, element._end - element._begin ) };
        if ( accept( CatalogXMLText::removeElement( _text, element ) ) == false )
            return false;
        return accept( CatalogXMLText::appendChildText( _text, get( ownerIndex ), _parsed.getElements(), raw ) );
    }

    bool CatalogChildDraft::setAttribute( int32 elementIndex, string_view name, string_view value )
    {
        return accept( CatalogXMLText::setAttributeValue( _text, get( elementIndex ), name, value ) );
    }

    bool CatalogChildDraft::removeAttribute( int32 elementIndex, string_view name )
    {
        if ( get( elementIndex ).findAttribute( name ).has_value() == false )
            return true;
        return accept( CatalogXMLText::removeAttribute( _text, get( elementIndex ), name ) );
    }

    bool CatalogChildDraft::removeElement( int32 elementIndex )
    {
        const optional<int32> ownerIndex = get( elementIndex )._parent;
        if ( accept( CatalogXMLText::removeElement( _text, get( elementIndex ) ) ) == false )
            return false;
        const CatalogXMLElement& owner = get( *ownerIndex ); // 지웠으니 루트가 아니었다
        if ( owner._bSelfClosing || owner._listChild.empty() == false )
            return true;
        const string_view text  = _text;
        const string_view inner = text.substr( owner._startTagEnd, owner._closeBegin - owner._startTagEnd );
        if ( inner.find_first_not_of( " \t\r\n" ) != string_view::npos )
            return true;
        string collapsed{ text.substr( 0, static_cast<size_t>( owner._startTagEnd ) - 1 ) };
        collapsed += "/>";
        const string_view tail = text.substr( owner._end );
        collapsed.append( tail.data(), tail.size() );
        return accept( std::move( collapsed ) );
    }

    bool CatalogChildDraft::removeGroup( int32 ownerIndex, string_view name )
    {
        for ( ;; )
        {
            optional<int32> found;
            for ( const int32 childIndex : get( ownerIndex )._listChild )
            {
                if ( string_view( get( childIndex )._name ) == name )
                    found = childIndex;
            }
            if ( found.has_value() == false )
                return true;
            if ( removeElement( *found ) == false )
                return false;
        }
    }

    bool CatalogChildDraft::copyNode( int32 ownerIndex, const XMLNode& node )
    {
        const utf8* pText = node.getText();
        if ( pText != nullptr && pText[0] != '\0' )
        {
            _document.setError( "an element with text cannot be overridden here - edit the raw text" );
            return false;
        }
        vector<CatalogXMLNewAttribute> listAttribute;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            listAttribute.push_back( CatalogXMLNewAttribute{ string( attribute.getName() ), string( attribute.getValue() ) } );
        }
        if ( appendChild( ownerIndex, node.getName(), listAttribute ) == false )
            return false;
        const int32 copied = get( ownerIndex )._listChild.back();
        for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            const bool bNamed = child.getName() != nullptr && child.getName()[0] != '\0';
            if ( bNamed && copyNode( copied, child ) == false )
                return false;
        }
        return true;
    }

    bool CatalogChildDraft::accept( expected<string>&& edited )
    {
        if ( edited.has_value() == false )
        {
            _document.setError( edited.error() );
            return false;
        }
        return accept( std::move( *edited ) );
    }

    bool CatalogChildDraft::accept( string&& edited )
    {
        _text                       = std::move( edited );
        const expected<void> parsed = _parsed.parse( _text );
        if ( parsed.has_value() == false )
            _document.setError( parsed.error() );
        return parsed.has_value();
    }
} // namespace sw::editor
