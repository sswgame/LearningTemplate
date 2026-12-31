#include "pch.h"

#include "Dev/Tools/Cook/DataCatalogKeyTable.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/ClosestName.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementPath.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "CatalogKeyTable.gen.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDataCatalogRuleField{};
        template <>
        constexpr PrivateField<&DataCatalogReferenceRules::_listRule> kDataCatalogRuleField<struct Rules>{};
        template <>
        constexpr PrivateField<&DataCatalogReferenceRules::_listCookedRoot> kDataCatalogRuleField<struct CookedRoots>{};

        struct DataCatalogKeyTableInternal
        {
            /** @brief 칸 값 글이 빈 키인지 봅니다 — 키는 `hashed_string` 이라 "None" 철자(대소문자 무시)도 빈 이름으로 읽힌다(쌓인 데이터). */
            static bool isEmptyKeyText( string_view value ) { return value.empty() || StringUtil::equals( value, "None", TextCase::IgnoreCase ); }

            /** @brief 칸 주인 원소 @p owner 의 칸 @p field 값(속성 하나, 또는 같은 이름 자식 원소의 `<item>` · `<entry>` 글)을 @p visit 에 넘깁니다. 빈 키는 적지 않은 것이다. */
            template <typename TVisit>
            static void visitFieldValues( const XMLNode& owner, string_view field, const TVisit& visit )
            {
                const string      name( field ); // XML 이름은 널로 끝나야 하고, `children` 은 도는 동안 이 글을 가리킨다
                const string_view attributeValue = StringUtil::trim( owner.getAttributeText( name.c_str() ) );
                if ( isEmptyKeyText( attributeValue ) == false )
                    visit( attributeValue );
                for ( const XMLNode list : owner.children( name.c_str() ) )
                {
                    for ( const utf8* const pElementName : { kXMLItemTag, kXMLEntryTag } )
                    {
                        for ( const XMLNode item : list.children( pElementName ) )
                        {
                            const string_view value = StringUtil::trim( string_view( item.getText() ) );
                            if ( isEmptyKeyText( value ) == false )
                                visit( value );
                        }
                    }
                }
            }

            /** @brief 글 @p text 에 원소 `<name` 이 적혔으면 true 입니다(뒤가 이름의 끝인 자리만). */
            static bool isElementMentioned( string_view text, string_view name )
            {
                StringBuilder<constant::buffer::kMax128> openingBuilder;
                openingBuilder.appendFormat( "<%#", name );
                const string_view opening = openingBuilder.view();
                for ( size_t at = text.find( opening ); at != string_view::npos; at = text.find( opening, at + 1 ) )
                {
                    const size_t after = at + opening.size();
                    if ( after >= text.size() )
                        return false;
                    const utf8 next     = text[after];
                    const bool bNameEnd = next == '>' || next == '/' || next == ' ' || next == '\t' || next == '\r' || next == '\n';
                    if ( bNameEnd )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // DataCatalogKeyTable
    // ------------------------------------------------------------------------------
    DataCatalogKeyTable DataCatalogKeyTable::makeBuilt()
    {
        return DataCatalogKeyTable{ config::kCatalogKeyRows };
    }

    const DataCatalogKeyDerived* DataCatalogKeyTable::findKeyDerived( string_view type ) const
    {
        return VectorUtil::findIf( _rows._listDerived, [type]( const DataCatalogKeyDerived& row )
        { return row._type == type; } );
    }

    string DataCatalogKeyTable::findElementAttribute( const DataCatalogKeyField& field )
    {
        // 이 표는 리플렉션 없이 만든 것이지만 철자 규칙은 `XMLFields::getAttributeName` 이 부르는 Core 함수 하나다. 표 줄이 리플렉션과 맞는지는 FieldTableMatchesReflection 이 본다.
        return ReflectionNameUtil::makePropertyAttributeName( field._field );
    }

    void DataCatalogKeyTable::collectEntryIDs( const XMLNode& root, const DataCatalogKeyTarget& target, vector<string_view>& inoutListID )
    {
        const vector<string> listPath = XMLElementPath::split( target._entry );
        if ( listPath.empty() )
            return;
        const string targetKey( target._targetKey );
        // 항목 하나짜리 파일(루트가 항목 원소 — 에디터가 내보낸 `*.appearance.xml`, 런타임 `AppearanceDatabase::loadPresetFile` 이 읽는 꼴)도 그 항목을 정의한다.
        // 카탈로그 루트만 보면 에디터 콤보 · 쿠커 키 검사가 런타임이 읽는 항목을 모른다.
        if ( listPath.size() == 1 && listPath[0] == string_view( root.getName() ) )
        {
            const string_view id = root.getAttributeText( targetKey.c_str() );
            if ( id.empty() == false )
                inoutListID.push_back( id );
            return;
        }
        if ( target._catalog != root.getName() )
            return;
        XMLElementPath::visit( root, listPath, 0, [&]( const XMLNode& entry )
        {
            // 틀은 실행 중에 없는 항목이라 키가 가리킬 수 없다. 덮어쓰기 층 파일은 펼치지 않은 원문으로 온다.
            if ( entry.hasAttribute( DataCatalogInheritance::kAbstractAttribute ) )
                return;
            const string_view id = entry.getAttributeText( targetKey.c_str() );
            if ( id.empty() == false )
                inoutListID.push_back( id );
        } );
    }

    const DataCatalogKeyTarget* DataCatalogKeyTable::findKeyTarget( string_view tag ) const
    {
        return VectorUtil::findIf( _rows._listTarget, [tag]( const DataCatalogKeyTarget& target )
        { return target._tag == tag; } );
    }

    void DataCatalogKeyTable::collectKeyUses( const XMLNode& root, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        const string_view rootName = root.getName();
        // 카탈로그 정의의 키 칸(무기 → 탄)은 정의 원소(`DataCatalogKeyElement`)에서 속성으로 찾는다.
        for ( const DataCatalogKeyElement& element : _rows._listElement )
        {
            if ( element._catalog != rootName )
                continue;
            const vector<string> listPath = XMLElementPath::split( element._path );
            if ( listPath.empty() == false )
            {
                XMLElementPath::visit( root, listPath, 0, [&]( const XMLNode& node )
                { collectTypedUses( node, element._type, true, inoutListUse ); } );
            }
        }
        collectUses( root, inoutListUse );
    }

    void DataCatalogKeyTable::collectUses( const XMLNode& node, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        collectTypedUses( node, node.getName(), false, inoutListUse );
        for ( XMLNode::Attribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            collectActionUses( node, attribute.getValue(), inoutListUse );
        }
        collectActionUses( node, node.getText(), inoutListUse );
        for ( const XMLNode child : node.children() )
        {
            if ( child.isElement() )
                collectUses( child, inoutListUse );
        }
    }

    void DataCatalogKeyTable::collectTypedUses( const XMLNode& node, string_view typeName, bool bCatalogElement, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        using Internal           = DataCatalogKeyTableInternal;
        const size_t ownerOffset = node.getSourceOffset().value_or( string_view::npos );
        for ( const DataCatalogKeyField& field : _rows._listField )
        {
            if ( field._owner != typeName )
                continue;
            const auto addUse = [&]( string_view id )
            {
                if ( Internal::isEmptyKeyText( id ) == false )
                    inoutListUse.push_back( DataCatalogKeyUse{ &field, ownerOffset, id, bCatalogElement } );
            };
            if ( bCatalogElement )
            {
                const string attribute = findElementAttribute( field );
                StringUtil::forEachToken( node.getAttributeText( attribute.c_str() ), XMLReadUtil::kListSeparators, addUse ); // `XMLFields` 목록은 쉼표 목록이다
            }
            else
            {
                Internal::visitFieldValues( node, field._field, addUse );
            }
        }
        // 물려받은 형식이면 바탕의 칸 줄도 이 원소의 것이다(원소 이름은 가장 아래 형식이다).
        const DataCatalogKeyDerived* pDerived = findKeyDerived( typeName );
        if ( pDerived != nullptr )
            collectTypedUses( node, pDerived->_base, bCatalogElement, inoutListUse );
        // 구조체 칸 하나는 칸 이름의 원소로 적힌다. 일반 순회는 원소 이름이 칸 이름이라 주인을 못 찾으므로 그 원소를 칸 형식으로 다시 본다.
        if ( bCatalogElement )
            return;
        for ( const DataCatalogKeyStruct& row : _rows._listStruct )
        {
            if ( row._owner != typeName )
                continue;
            const string fieldName( row._field );
            for ( const XMLNode child : node.children( fieldName.c_str() ) )
            {
                collectTypedUses( child, row._type, false, inoutListUse );
            }
        }
    }

    void DataCatalogKeyTable::collectActionUses( const XMLNode& node, string_view text, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        for ( const DataCatalogKeyAction& row : _rows._listAction )
        {
            if ( StringUtil::contains( text, row._action, TextCase::IgnoreCase ) == false )
                continue; // 거의 모든 글은 행동이 아니다 — 나누기 전에 거른다
            const auto addUse = [&]( string_view param, string_view value )
            {
                const DataCatalogKeyField* const pField = VectorUtil::findIf( _rows._listField, [&row, param]( const DataCatalogKeyField& field )
                { return field._owner == row._type && findElementAttribute( field ) == param; } );
                const string_view                id     = StringUtil::trimQuotes( StringUtil::trim( value ) );
                if ( pField != nullptr && DataCatalogKeyTableInternal::isEmptyKeyText( id ) == false )
                    inoutListUse.push_back( DataCatalogKeyUse{ pField, node.getSourceOffset().value_or( string_view::npos ), id, true } );
            };
            const vector<string_view> listParam = StringUtil::split( row._paramText, "," );
            for ( const string_view callText : GameActionCall::splitCallList( text ) )
            {
                if ( StringUtil::equals( GameActionCall::getCallName( callText ), row._action, TextCase::IgnoreCase ) == false )
                    continue;
                const size_t open = callText.find( '(' );
                if ( open == string_view::npos )
                {
                    for ( const string_view param : listParam )
                    {
                        addUse( param, node.getAttributeText( string( param ).c_str() ) );
                    }
                    continue;
                }
                const size_t close = callText.rfind( ')' );
                if ( close == string_view::npos || close < open )
                    continue; // 깨진 글은 그 칸을 읽는 런타임이 오류를 낸다
                // 인자를 칸에 잇는 규칙은 `InstancedStructText::read` 와 같다: 이름을 적었으면 그 칸, 아니면 차례의 칸이고 남은 글은 끝의 목록 칸 몫이다.
                size_t position = 0;
                for ( const string_view token : InstancedStructText::splitList( callText.substr( open + 1, close - open - 1 ), ',' ) )
                {
                    const size_t equalPosition = token.find( '=' );
                    const bool   bNamed        = equalPosition != string_view::npos && equalPosition < token.find( InstancedStructText::kQuote );
                    if ( bNamed )
                        addUse( StringUtil::trim( token.substr( 0, equalPosition ) ), token.substr( equalPosition + 1 ) );
                    else
                        addUse( listParam[MathUtil::min( position++, listParam.size() - 1 )], token );
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // DataCatalogTextFilter
    // ------------------------------------------------------------------------------
    bool DataCatalogTextFilter::isCookedRootMentioned( const DataCatalogReferenceRules& rules, string_view text )
    {
        return ContainerUtil::containsIf( kDataCatalogRuleField<CookedRoots>.read( rules ), [text]( const string& root )
        { return DataCatalogKeyTableInternal::isElementMentioned( text, root ); } );
    }

    bool DataCatalogTextFilter::isRootMentioned( const DataCatalogReferenceRules& rules, string_view text )
    {
        using Internal = DataCatalogKeyTableInternal;
        return ContainerUtil::containsIf( kDataCatalogRuleField<Rules>.read( rules ), [text]( const DataCatalogReferenceRule& rule )
        {
            // 루트를 가리지 않는 줄은 루트 이름으로 거를 수 없다 — 그 줄이 보는 항목 원소가 적힌 글을 고른다.
            return Internal::isElementMentioned( text, rule._rootName == DataCatalogReferenceRule::kAnyRoot ? rule._listOwnerPath[0] : rule._rootName );
        } );
    }

    // ------------------------------------------------------------------------------
    // DataCatalogKeyCheck
    // ------------------------------------------------------------------------------
    DataCatalogKeyCheck::DataCatalogKeyCheck( const DataCatalogKeyTable& table )
        : _table{ table }
        , _mapTagID{}
        , _listUse{}
    {
    }

    bool DataCatalogKeyCheck::isMentioned( string_view text ) const
    {
        // 표마다 이름 칸만 다르다 — 칸 포인터를 받아 한 식으로 훑는다.
        const auto isMentionedIn = [text]( const auto& listRow, const auto pNameField )
        {
            return ContainerUtil::containsIf( listRow, [text, pNameField]( const auto& row )
            { return DataCatalogKeyTableInternal::isElementMentioned( text, row.*pNameField ); } );
        };
        const DataCatalogKeyRows& rows             = _table.getRows();
        const bool                bActionMentioned = ContainerUtil::containsIf( rows._listAction, [text]( const DataCatalogKeyAction& row )
        { return StringUtil::contains( text, row._action, TextCase::IgnoreCase ); } );
        return bActionMentioned || isMentionedIn( rows._listTarget, &DataCatalogKeyTarget::_catalog ) || isMentionedIn( rows._listField, &DataCatalogKeyField::_owner ) || isMentionedIn( rows._listStruct, &DataCatalogKeyStruct::_owner ) || isMentionedIn( rows._listDerived, &DataCatalogKeyDerived::_type ) || isMentionedIn( rows._listElement, &DataCatalogKeyElement::_catalog );
    }

    void DataCatalogKeyCheck::addDocument( const XMLNode& root, string_view sourceName )
    {
        vector<string_view> listID;
        for ( const DataCatalogKeyTarget& target : _table.getRows()._listTarget )
        {
            listID.clear();
            DataCatalogKeyTable::collectEntryIDs( root, target, listID );
            unordered_set<string>& uniqueID = _mapTagID[target._tag];
            for ( const string_view id : listID )
            {
                uniqueID.insert( string( id ) );
            }
        }
        vector<DataCatalogKeyUse> listUse;
        _table.collectKeyUses( root, listUse );
        for ( const DataCatalogKeyUse& use : listUse )
        {
            _listUse.push_back( KeyUse{ use._pField, string( use._id ), string( sourceName ) } );
        }
    }

    bool DataCatalogKeyCheck::validate() const
    {
        bool bValid = true;
        for ( const KeyUse& use : _listUse )
        {
            const auto mapIter = _mapTagID.find( use._pField->_tag );
            if ( mapIter != _mapTagID.end() && ContainerUtil::contains( mapIter->second, use._id ) )
                continue;
            const DataCatalogKeyTarget* pTarget = _table.findKeyTarget( use._pField->_tag ); // 칸 줄의 종류는 늘 줄이 있다(생성기가 칸에서 종류 줄을 만든다)
            const string                hint    = mapIter != _mapTagID.end() ? ClosestName::makeHintFrom( use._id, mapIter->second ) : string();
            SW_LOG_ERROR_ID( "DataCatalogKey.UnknownEntry", "%#: <%#> %#=\"%#\" (CatalogKey<%#>) names no <%#> in any <%#> being cooked%#", use._sourceName, use._pField->_owner, use._pField->_field,
                             use._id, use._pField->_tag, pTarget != nullptr ? pTarget->_entry : string_view( "?" ), pTarget != nullptr ? pTarget->_catalog : string_view( "?" ), hint );
            bValid = false;
        }
        return bValid;
    }
} // namespace sw
