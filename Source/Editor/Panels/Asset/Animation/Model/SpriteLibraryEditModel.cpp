#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/SpriteLibraryEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/World/TileMap/TileGridUtil.h"

namespace sw::editor
{
    namespace
    {
        struct SpriteLibraryEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 정의(`SpriteLibrary` · `SpriteLibraryCategory` · `SpriteLibraryLabel`)의 이름이다. `_name` 은 분류 · 라벨이 함께 쓴다.
            static constexpr const utf8* kCategoryContainer = SW_PROPERTY_NAME_TEXT( SpriteLibrary, _listCategory );
            static constexpr const utf8* kCategoryElement   = "SpriteLibraryCategory";
            static constexpr const utf8* kLabelContainer    = SW_PROPERTY_NAME_TEXT( SpriteLibraryCategory, _listLabel );
            static constexpr const utf8* kLabelElement      = "SpriteLibraryLabel";
            static constexpr const utf8* kNameAttribute     = SW_PROPERTY_NAME_TEXT( SpriteLibraryLabel, _name );
            static constexpr const utf8* kRectAttribute     = SW_PROPERTY_NAME_TEXT( SpriteLibraryLabel, _uvRect );

            static constexpr const utf8* kNewCategory = "Category"; ///< 더한 분류의 이름(겹치면 번호가 붙는다)
            static constexpr const utf8* kNewLabel    = "Label";    ///< 더한 라벨의 이름

            /** @brief 원문 고치기의 결과 @p edited 를 @p inoutText 에 넣고 다시 훑습니다. */
            [[nodiscard]] static expected<void> acceptEdit( string& inoutText, CatalogXMLText& inoutDraft, expected<string> edited )
            {
                if ( edited.has_value() == false )
                    return unexpected( edited.error() );
                inoutText = std::move( *edited );
                return inoutDraft.parse( inoutText );
            }

            /**
             * @brief @p parent 의 자식 가운데 이름이 @p element 이고 `_name` 이 @p key 인 원소의 번호입니다. 없으면 끝에 더하고 @p inoutText · @p inoutDraft 를 고친 원문으로 바꿉니다.
             * @details 목록을 담는 원소(`_listLabel`)는 `_name` 이 없다 — @p key 를 비워 부른다.
             *          부모의 원소를 뺀 것(`_op="Remove"`)이면 `_op="Replace"` 로 바꾼다 — 뺀 이름으로 다시 더하는 것은 새 원소이고, 뺀 표시를 남기면 더한 것이 보이지 않는다.
             */
            [[nodiscard]] static expected<int32> openChild( string& inoutText, CatalogXMLText& inoutDraft, int32 parent, string_view element, string_view key )
            {
                for ( const int32 child : inoutDraft.getElement( parent )._listChild )
                {
                    const CatalogXMLElement& candidate = inoutDraft.getElement( child );
                    if ( candidate._name != element || candidate.getAttributeValue( kNameAttribute ) != key )
                        continue;
                    if ( candidate.getAttributeValue( DataInheritance::kOpAttribute ) == DataInheritance::kOpRemove )
                    {
                        const expected<void> replaced = acceptEdit( inoutText, inoutDraft, CatalogXMLText::setAttributeValue( inoutText, candidate, DataInheritance::kOpAttribute, DataInheritance::kOpReplace ) );
                        if ( replaced.has_value() == false )
                            return unexpected( replaced.error() );
                    }
                    return child;
                }
                vector<CatalogXMLNewAttribute> listAttribute;
                if ( key.empty() == false )
                    listAttribute.push_back( CatalogXMLNewAttribute{ kNameAttribute, string( key ) } );
                const expected<void> added = acceptEdit( inoutText, inoutDraft, CatalogXMLText::appendChildElement( inoutText, inoutDraft.getElement( parent ), inoutDraft.getElements(), element, listAttribute ) );
                if ( added.has_value() == false )
                    return unexpected( added.error() );
                return inoutDraft.getElement( parent )._listChild.back(); // 부모는 더한 원소보다 앞이라 번호가 그대로다
            }

            /** @brief 분류 @p category 의 원소를 엽니다(없으면 목록 원소와 함께 더한다 — `openChild`). */
            [[nodiscard]] static expected<int32> openCategory( string& inoutText, CatalogXMLText& inoutDraft, string_view category )
            {
                const expected<int32> categoryList = openChild( inoutText, inoutDraft, inoutDraft.getRootIndex(), kCategoryContainer, {} );
                if ( categoryList.has_value() == false )
                    return unexpected( categoryList.error() );
                return openChild( inoutText, inoutDraft, *categoryList, kCategoryElement, category );
            }

            /** @brief 분류 @p category 의 라벨 @p label 의 원소를 엽니다(없으면 분류 · 목록 원소와 함께 더한다 — `openChild`). */
            [[nodiscard]] static expected<int32> openLabel( string& inoutText, CatalogXMLText& inoutDraft, string_view category, string_view label )
            {
                const expected<int32> categoryElement = openCategory( inoutText, inoutDraft, category );
                if ( categoryElement.has_value() == false )
                    return unexpected( categoryElement.error() );
                const expected<int32> labelList = openChild( inoutText, inoutDraft, *categoryElement, kLabelContainer, {} );
                if ( labelList.has_value() == false )
                    return unexpected( labelList.error() );
                return openChild( inoutText, inoutDraft, *labelList, kLabelElement, label );
            }

            /**
             * @brief 부모에도 있는 분류 · 라벨의 원소 @p element 를 뺀 표시(`_op="Remove"`) 하나로 바꾼 원문입니다.
             * @details 적은 칸과 아래 원소는 함께 버린다 — 남기면 뺀 이름으로 다시 더할 때 되살아난다.
             */
            [[nodiscard]] static expected<string> makeTextWithRemoval( string text, CatalogXMLText& inoutDraft, int32 element )
            {
                const string                         elementName = inoutDraft.getElement( element )._name;
                const int32                          list        = *inoutDraft.getElement( element )._parent; // 지운 원소보다 앞이라 번호가 그대로다
                const vector<CatalogXMLNewAttribute> listAttribute{
                    CatalogXMLNewAttribute{               kNameAttribute, string( inoutDraft.getElement( element ).getAttributeValue( kNameAttribute ) )},
                    CatalogXMLNewAttribute{DataInheritance::kOpAttribute,                                                     DataInheritance::kOpRemove}
                };
                const expected<void> dropped = acceptEdit( text, inoutDraft, CatalogXMLText::removeElement( text, inoutDraft.getElement( element ) ) );
                if ( dropped.has_value() == false )
                    return unexpected( dropped.error() );
                return CatalogXMLText::appendChildElement( text, inoutDraft.getElement( list ), inoutDraft.getElements(), elementName, listAttribute );
            }
        };
    } // namespace

    SpriteLibraryEditModel::SpriteLibraryEditModel( CommandStack& stack )
        : CatalogRuntimeEditModel<SpriteLibrary>{ stack, {}, CatalogFieldNaming::Member }
        , _listRow{}
    {
    }

    void SpriteLibraryEditModel::rebuildRows()
    {
        using Internal = SpriteLibraryEditModelInternal;
        _listRow.clear();
        if ( isRuntimeLoaded() == false )
        {
            _runtime.clear();
            return;
        }
        for ( uint32 category = 0; category < static_cast<uint32>( _runtime._listCategory.size() ); ++category )
        {
            for ( uint32 label = 0; label < static_cast<uint32>( _runtime._listCategory[category]._listLabel.size() ); ++label )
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
        const expected<int32> labelElement = Internal::openLabel( text, draft, category, label );
        if ( labelElement.has_value() == false )
            return unexpected( labelElement.error() );
        return CatalogXMLText::setAttributeValue( text, draft.getElement( *labelElement ), Internal::kRectAttribute, makeRectText( uvRect ) );
    }

    expected<string> SpriteLibraryEditModel::makeTextWithoutLabel( const SpriteLibraryRow& row ) const
    {
        using Internal            = SpriteLibraryEditModelInternal;
        string               text = getDocument().getText();
        CatalogXMLText       draft;
        const expected<void> parsed = draft.parse( text );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        if ( row._element.has_value() == false )
        {
            const expected<int32> labelElement = Internal::openLabel( text, draft, getCategory( row )._name, getLabel( row )._name );
            if ( labelElement.has_value() == false )
                return unexpected( labelElement.error() );
            return CatalogXMLText::setAttributeValue( text, draft.getElement( *labelElement ), DataInheritance::kOpAttribute, DataInheritance::kOpRemove );
        }
        // 비게 되는 목록 · 분류까지 올라간다. 부모의 것을 대신한 원소(`_op="Replace"`)를 지우면 부모의 것이 되살아나므로 거기서 멈춰 뺀 표시로 바꾼다
        int32 removed = *row._element;
        while ( draft.getElement( removed ).getAttributeValue( DataInheritance::kOpAttribute ) != DataInheritance::kOpReplace )
        {
            const int32 parent = *draft.getElement( removed )._parent;
            if ( parent == draft.getRootIndex() || draft.getElement( parent )._listChild.size() > 1 )
                return CatalogXMLText::removeElement( text, draft.getElement( removed ) );
            removed = parent;
        }
        return Internal::makeTextWithRemoval( std::move( text ), draft, removed );
    }

    expected<string> SpriteLibraryEditModel::makeTextWithoutInheritedCategory( string text, string_view category )
    {
        using Internal = SpriteLibraryEditModelInternal;
        CatalogXMLText       draft;
        const expected<void> parsed = draft.parse( text );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        // 원소가 없으면 열어서 곧 뺀다(목록 원소를 얻는 길이 하나다)
        const expected<int32> written = Internal::openCategory( text, draft, category );
        if ( written.has_value() == false )
            return unexpected( written.error() );
        return Internal::makeTextWithRemoval( std::move( text ), draft, *written );
    }

    optional<uint32> SpriteLibraryEditModel::addCategory()
    {
        using Internal = SpriteLibraryEditModelInternal;
        vector<string_view> listUsed;
        listUsed.reserve( _runtime._listCategory.size() );
        for ( const SpriteLibraryCategory& category : _runtime._listCategory )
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
        if ( row >= _listRow.size() )
            return false;
        const SpriteLibraryCategory& category = getCategory( _listRow[row] );
        expected<string>             edited   = makeTextWithoutLabel( _listRow[row] );
        if ( edited.has_value() && category._listLabel.size() == 1 )
        {
            // 마지막 라벨이다. 덮어쓴 것이면 부모의 라벨이 드러나고, 아니면 분류가 빈다 — 어느 쪽인지는 합쳐 읽은 결과만 안다
            SpriteLibrary merged;
            const bool    bLoaded  = merged.loadFromDetachedText( *edited, getSession().getTypeLabel() );
            const auto*   pEmptied = bLoaded ? VectorUtil::findBy<&SpriteLibraryCategory::_name>( merged._listCategory, category._name ) : nullptr;
            if ( pEmptied != nullptr && pEmptied->_listLabel.empty() )
                edited = makeTextWithoutInheritedCategory( std::move( *edited ), category._name );
        }
        return commitEdit( edited );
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
