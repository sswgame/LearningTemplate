#include "pch.h"

#include "Editor/Panels/Animation/Model/SpriteLibraryEditModel.h"

#include "Core/Math/VectorMath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/TileMap/TileGridUtil.h"

namespace sw::editor
{
    namespace
    {
        struct SpriteLibraryEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 정의(`SpriteLibrary` · `SpriteLibraryCategory` · `SpriteLibraryLabel`)의 이름이다.
            static constexpr const utf8* kCategoryContainer = "_listCategory";
            static constexpr const utf8* kCategoryElement   = "SpriteLibraryCategory";
            static constexpr const utf8* kLabelContainer    = "_listLabel";
            static constexpr const utf8* kLabelElement      = "SpriteLibraryLabel";
            static constexpr const utf8* kNameAttribute     = "_name";
            static constexpr const utf8* kRectAttribute     = "_uvRect";

            static constexpr const utf8* kNewCategory = "Category"; ///< 더한 분류의 이름(겹치면 번호가 붙는다)
            static constexpr const utf8* kNewLabel    = "Label";    ///< 더한 라벨의 이름

            /**
             * @brief @p parent 의 자식 가운데 이름이 @p element 이고 `_name` 이 @p key 인 원소의 번호입니다. 없으면 끝에 더하고 @p inoutText · @p inoutDraft 를 고친 원문으로 바꿉니다.
             * @details 목록을 담는 원소(`_listLabel`)는 `_name` 이 없다 — @p key 를 비워 부른다.
             */
            [[nodiscard]] static expected<int32> openChild( string& inoutText, CatalogXMLText& inoutDraft, int32 parent, string_view element, string_view key )
            {
                for ( const int32 child : inoutDraft.getElement( parent )._listChild )
                {
                    const CatalogXMLElement& candidate = inoutDraft.getElement( child );
                    if ( candidate._name == element && candidate.getAttributeValue( kNameAttribute ) == key )
                        return child;
                }
                vector<CatalogXMLNewAttribute> listAttribute;
                if ( key.empty() == false )
                    listAttribute.push_back( CatalogXMLNewAttribute{ kNameAttribute, string( key ) } );
                expected<string> added = CatalogXMLText::appendChildElement( inoutText, inoutDraft.getElement( parent ), inoutDraft.getElements(), element, listAttribute );
                if ( added.has_value() == false )
                    return unexpected( added.error() );
                inoutText                   = std::move( *added );
                const expected<void> parsed = inoutDraft.parse( inoutText );
                if ( parsed.has_value() == false )
                    return unexpected( parsed.error() );
                return inoutDraft.getElement( parent )._listChild.back(); // 부모는 더한 원소보다 앞이라 번호가 그대로다
            }
        };
    } // namespace

    SpriteLibraryEditModel::SpriteLibraryEditModel( CommandStack& stack )
        : CatalogDomainEditModel{ stack, SpriteLibrary::kAssetType, {}, CatalogFieldNaming::Member }
        , _library{}
        , _listRow{}
    {
    }

    bool SpriteLibraryEditModel::loadRuntime( string_view text )
    {
        return _library.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void SpriteLibraryEditModel::rebuildRows()
    {
        using Internal = SpriteLibraryEditModelInternal;
        _listRow.clear();
        if ( isRuntimeLoaded() == false )
        {
            _library.clear();
            return;
        }
        for ( uint32 category = 0; category < static_cast<uint32>( _library._listCategory.size() ); ++category )
        {
            for ( uint32 label = 0; label < static_cast<uint32>( _library._listCategory[category]._listLabel.size() ); ++label )
            {
                _listRow.push_back( SpriteLibraryRow{ category, label, nullopt } );
            }
        }
        // 합친 목록과 이 파일의 원소는 수와 차례가 다르다 — 번호가 아니라 이름으로 짝짓는다
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listCategoryElement;
        vector<int32>         listLabelElement;
        collectItems( parsed.getRootIndex(), Internal::kCategoryContainer, listCategoryElement );
        for ( const int32 categoryElement : listCategoryElement )
        {
            const string_view category = parsed.getElement( categoryElement ).getAttributeValue( Internal::kNameAttribute );
            collectItems( categoryElement, Internal::kLabelContainer, listLabelElement );
            for ( const int32 labelElement : listLabelElement )
            {
                const optional<uint32> row = findRow( category, parsed.getElement( labelElement ).getAttributeValue( Internal::kNameAttribute ) );
                if ( row.has_value() )
                    _listRow[*row]._element = labelElement;
            }
        }
    }

    optional<uint32> SpriteLibraryEditModel::findRow( string_view category, string_view label ) const
    {
        for ( uint32 row = 0; row < static_cast<uint32>( _listRow.size() ); ++row )
        {
            if ( getCategory( _listRow[row] )._name == category && getLabel( _listRow[row] )._name == label )
                return row;
        }
        return nullopt;
    }

    optional<int32> SpriteLibraryEditModel::findCategoryElement( uint32 row ) const
    {
        if ( row >= _listRow.size() || _listRow[row]._element.has_value() == false )
            return nullopt;
        const CatalogXMLText& parsed = getDocument().getParsed();
        return parsed.getElement( *parsed.getElement( *_listRow[row]._element )._parent )._parent; // 라벨 → 라벨 목록 → 분류
    }

    expected<string> SpriteLibraryEditModel::makeTextWithLabel( string_view category, string_view label, const float4& uvRect ) const
    {
        using Internal            = SpriteLibraryEditModelInternal;
        string               text = getDocument().getText();
        CatalogXMLText       draft;
        const expected<void> parsed = draft.parse( text );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        const expected<int32> categoryList = Internal::openChild( text, draft, draft.getRootIndex(), Internal::kCategoryContainer, {} );
        if ( categoryList.has_value() == false )
            return unexpected( categoryList.error() );
        const expected<int32> categoryElement = Internal::openChild( text, draft, *categoryList, Internal::kCategoryElement, category );
        if ( categoryElement.has_value() == false )
            return unexpected( categoryElement.error() );
        const expected<int32> labelList = Internal::openChild( text, draft, *categoryElement, Internal::kLabelContainer, {} );
        if ( labelList.has_value() == false )
            return unexpected( labelList.error() );
        const expected<int32> labelElement = Internal::openChild( text, draft, *labelList, Internal::kLabelElement, label );
        if ( labelElement.has_value() == false )
            return unexpected( labelElement.error() );
        return CatalogXMLText::setAttributeValue( text, draft.getElement( *labelElement ), Internal::kRectAttribute, makeRectText( uvRect ) );
    }

    optional<uint32> SpriteLibraryEditModel::addCategory()
    {
        using Internal = SpriteLibraryEditModelInternal;
        vector<string_view> listUsed;
        listUsed.reserve( _library._listCategory.size() );
        for ( const SpriteLibraryCategory& category : _library._listCategory )
        {
            listUsed.push_back( category._name );
        }
        const string name = makeUniqueName( listUsed, Internal::kNewCategory );
        if ( commitEdit( makeTextWithLabel( name, Internal::kNewLabel, SpriteLibraryLabel{}._uvRect ) ) == false )
            return nullopt;
        return findRow( name, Internal::kNewLabel );
    }

    optional<uint32> SpriteLibraryEditModel::addLabel( uint32 row )
    {
        if ( row >= _listRow.size() )
            return nullopt;
        // 명령이 라이브러리를 다시 읽으므로 이름은 사본으로 든다
        const string        category = getCategory( _listRow[row] )._name;
        vector<string_view> listUsed;
        for ( const SpriteLibraryLabel& label : getCategory( _listRow[row] )._listLabel )
        {
            listUsed.push_back( label._name );
        }
        const string name = makeUniqueName( listUsed, SpriteLibraryEditModelInternal::kNewLabel );
        if ( commitEdit( makeTextWithLabel( category, name, getLabel( _listRow[row] )._uvRect ) ) == false )
            return nullopt;
        return findRow( category, name );
    }

    bool SpriteLibraryEditModel::removeLabel( uint32 row )
    {
        if ( row >= _listRow.size() || _listRow[row]._element.has_value() == false )
            return false;
        const CatalogXMLText& parsed  = getDocument().getParsed();
        int32                 removed = *_listRow[row]._element;
        for ( int32 parent = *parsed.getElement( removed )._parent; parent != parsed.getRootIndex(); parent = *parsed.getElement( parent )._parent )
        {
            if ( parsed.getElement( parent )._listChild.size() > 1 )
                break;
            removed = parent;
        }
        return removeElement( removed );
    }

    bool SpriteLibraryEditModel::setLabelRect( uint32 row, const float4& uvRect )
    {
        if ( row >= _listRow.size() )
            return false;
        const SpriteLibraryRow& target = _listRow[row];
        if ( target._element.has_value() )
            return setText( *target._element, SpriteLibraryEditModelInternal::kRectAttribute, makeRectText( uvRect ) );
        return commitEdit( makeTextWithLabel( getCategory( target )._name, getLabel( target )._name, uvRect ) );
    }

    bool SpriteLibraryEditModel::pickCell( uint32 row, float32 u, float32 v, int32 columnCount, int32 rowCount )
    {
        const optional<int32> cell = TileGridUtil::findCellAtUV( u, v, columnCount, rowCount );
        return cell.has_value() && setLabelRect( row, TileGridUtil::computeCellUVRect( *cell, columnCount, rowCount ) );
    }

    string SpriteLibraryEditModel::makeRectText( const float4& uvRect )
    {
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%#,%#,%#,%#", makeNumber( {}, uvRect._x )._value, makeNumber( {}, uvRect._y )._value, makeNumber( {}, uvRect._z )._value, makeNumber( {}, uvRect._w )._value );
        return text.toString();
    }
} // namespace sw::editor
