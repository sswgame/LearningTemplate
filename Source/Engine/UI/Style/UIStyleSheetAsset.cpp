#include "pch.h"

#include "Engine/UI/Style/UIStyleSheetAsset.h"

#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"
#include "Core/String/fixed_string.h"

#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct UIStyleSheetInternal
        {
            static constexpr utf8 kVariableElement[]  = "Variable";
            static constexpr utf8 kRuleElement[]      = "Rule";
            static constexpr utf8 kVariationElement[] = "TypeVariation";
            static constexpr utf8 kExtendsAttribute[] = "_extends";
            static constexpr utf8 kNameAttribute[]    = "_name";
            static constexpr utf8 kValueAttribute[]   = "_value";
            static constexpr utf8 kSelectorKey[]      = "_selector";
            static constexpr utf8 kVariablePrefix     = '$';

            /** @brief 특정도 항목(이름, 클래스와 상태, 타입)의 비트 이동량입니다. */
            static constexpr uint32 kNameShift  = 16;
            static constexpr uint32 kClassShift = 8;

            struct StateName
            {
                const utf8* _pName;
                uint32      _bit;
            };
            static constexpr StateName kArrStateName[] = {
                {        "hover",        UIStyleState::kHover},
                {      "pressed",      UIStyleState::kPressed},
                {        "focus",        UIStyleState::kFocus},
                {"focus-visible", UIStyleState::kFocusVisible},
                {     "disabled",     UIStyleState::kDisabled},
                {      "checked",      UIStyleState::kChecked},
                {     "selected",     UIStyleState::kSelected},
            };

            struct Variable
            {
                string _name;
                string _value;
            };

            /** @brief 파싱 한 번의 문맥입니다. */
            struct ParseContext
            {
                string_view        _text;
                string_view        _path;
                vector<Variable>   _listVariable;
                UIStyleSheetAsset* _pSheet;
                bool               _bFlattened; ///< 부모를 합친 글을 읽었다 — 노드의 위치가 @p _text 의 위치가 아니라 줄 번호를 적지 않는다

                uint32 findLine( const XMLNode& node ) const
                {
                    return _bFlattened ? 0u : XMLDocument::computeLineNumber( _text, node.getSourceOffset() );
                }

                /** @brief 읽기 오류 `경로:줄: 까닭` 을 @p context 에 적고 false 입니다. 오류는 모두 모아 `parse` 끝에서 한 번 돌려준다. */
                bool fail( ValidationContext& context, const XMLNode& node, string_view message ) const
                {
                    XMLDocument::addSourceError( context, "UIStyleSheet.Invalid", _path, findLine( node ), message );
                    return false;
                }

                /**
                 * @brief 형식 변형 하나를 규칙으로 풉니다. @p baseClass 를 쓰는 모든 규칙(`:hover` 같은 상태와 자손 선택자 포함)을 @p variationClass 로 바꿔 복제해 시트 맨 앞에 둡니다.
                 * @details 맨 앞이라 같은 특정도에서 시트에 적은 변형 자신의 규칙이 이긴다 — 차이만 적으면 된다(Godot Theme Type Variation 의 base type, USS 는 이 기능이 없어 클래스를 둘 다 적는다).
                 *          읽을 때 끝나므로 선택자 비교 · 위젯 쪽 코드가 변형을 모른다. 앞서 푼 변형의 복제도 다시 보므로 변형의 변형은 선언 순서대로 적는다.
                 * @return 부모 클래스를 쓰는 규칙이 없으면(철자 오류) 그 오류입니다.
                 */
                [[nodiscard]] bool expandTypeVariation( const XMLNode& element, ValidationContext& context ) const
                {
                    const utf8* pName    = element.findAttribute( kNameAttribute );
                    const utf8* pExtends = element.findAttribute( kExtendsAttribute );
                    if ( StringUtil::isNullOrEmpty( pName ) || StringUtil::isNullOrEmpty( pExtends ) || StringUtil::equals( pName, pExtends ) )
                        return fail( context, element, "TypeVariation needs _name and a different _extends" );
                    const hashed_string variationClass( pName );
                    const hashed_string baseClass( pExtends );
                    vector<UIStyleRule> listRule;
                    for ( const UIStyleRule& rule : _pSheet->_listRule )
                    {
                        UIStyleRule clone = rule;
                        bool        bUses{ false };
                        for ( UIStyleSelectorPart& part : clone._selector._listPart )
                        {
                            for ( hashed_string& className : part._listClass )
                            {
                                if ( className == baseClass )
                                {
                                    className = variationClass;
                                    bUses     = true;
                                }
                            }
                        }
                        if ( bUses )
                            listRule.push_back( std::move( clone ) );
                    }
                    if ( listRule.empty() )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "TypeVariation '%#' extends class '%#' that no rule uses", pName, pExtends );
                        return fail( context, element, message );
                    }
                    for ( UIStyleRule& rule : _pSheet->_listRule )
                    {
                        listRule.push_back( std::move( rule ) );
                    }
                    _pSheet->_listRule = std::move( listRule );
                    return true;
                }

                /** @brief 값 텍스트의 `$변수` 를 해석합니다. 모르는 변수면 false 입니다. */
                [[nodiscard]] bool resolveValue( const utf8* pValue, string& outText ) const
                {
                    if ( pValue == nullptr || pValue[0] != kVariablePrefix )
                    {
                        outText = pValue != nullptr ? pValue : "";
                        return true;
                    }
                    const string_view name( pValue + 1 );
                    for ( const Variable& variable : _listVariable )
                    {
                        if ( variable._name == name )
                        {
                            outText = variable._value;
                            return true;
                        }
                    }
                    return false;
                }

                /** @brief 필드 하나를 만들고 값이 그 타입으로 읽히는지 확인합니다(빈 스타일에 써 봅니다). */
                [[nodiscard]] bool addAssignment( const XMLNode& node, UIStyleRule& inoutRule, UIStyleField field, const PropertyInfo& property, const TypeInfo* pNestedType,
                                                  const PropertyInfo* pNested, const utf8* pName, const utf8* pValue, ValidationContext& context ) const
                {
                    UIStyleAssignment assignment{};
                    assignment._field    = field;
                    assignment._property = PropertyHandle::of( *WidgetStyle::StaticType(), property );
                    if ( pNested != nullptr )
                        assignment._nestedProperty = PropertyHandle::of( *pNestedType, *pNested );
                    if ( resolveValue( pValue, assignment._text ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "Rule uses unknown variable '%#'", pValue );
                        return fail( context, node, message );
                    }
                    WidgetStyle scratch{};
                    void*       pTarget = pNested != nullptr ? property.getRawPointer( &scratch ) : &scratch;
                    const bool  bRead   = PropertySerializer::applyPropertyText( pNested != nullptr ? *pNested : property, MutableObjectAddress{ pTarget }, assignment._text, SerializeContext::getDefault( SerializePurpose::Authoring ) );
                    if ( bRead == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "Rule value '%#' cannot be read as '%#'", assignment._text, pName );
                        return fail( context, node, message );
                    }
                    if ( field == UIStyleField::Transition )
                    {
                        UIStyleTransition    styleTransition{};
                        const expected<void> transition = UIStyleTransition::parse( assignment._text, styleTransition );
                        if ( transition.has_value() == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            formatstring( message.data(), message.capacity(), "Rule _transition: %# '%#'", transition.error().message(), transition.error().detail() );
                            return fail( context, node, message );
                        }
                    }
                    inoutRule._listAssignment.push_back( std::move( assignment ) );
                    return true;
                }

                /** @brief 변수 원소 하나를 읽습니다. */
                [[nodiscard]] bool readVariable( const XMLNode& element, ValidationContext& context )
                {
                    const utf8* pName  = element.findAttribute( kNameAttribute );
                    const utf8* pValue = element.findAttribute( kValueAttribute );
                    if ( StringUtil::isNullOrEmpty( pName ) || pValue == nullptr )
                        return fail( context, element, "Variable needs _name and _value" );
                    _listVariable.push_back( Variable{ string( pName ), string( pValue ) } );
                    return true;
                }

                /** @brief 규칙 원소 하나를 읽습니다. */
                [[nodiscard]] bool readRule( const XMLNode& element, ValidationContext& context ) const
                {
                    UIStyleRule rule{};
                    rule._sourceLine      = findLine( element );
                    const utf8* pSelector = element.findAttribute( kSelectorKey );
                    if ( StringUtil::isNullOrEmpty( pSelector ) )
                        return fail( context, element, "Rule needs _selector" );
                    const expected<void> selector = UIStyleSelector::parse( pSelector, rule._selector );
                    if ( selector.has_value() == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "%# '%#'", selector.error().message(), selector.error().detail() );
                        return fail( context, element, message );
                    }

                    const TypeInfo& styleType = *WidgetStyle::StaticType();
                    for ( XMLAttribute attribute = element.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                    {
                        const utf8* pName = attribute.getName();
                        if ( XMLNode::isSameName( pName, kSelectorKey ) )
                            continue;
                        UIStyleField        field{};
                        const PropertyInfo* pProperty = styleType.findPropertyByNameText( pName );
                        if ( pProperty == nullptr || UIStyleFieldTable::tryFindField( pName, field ) == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            formatstring( message.data(), message.capacity(), "Rule has unknown style property '%#'", pName );
                            return fail( context, element, message );
                        }
                        if ( addAssignment( element, rule, field, *pProperty, nullptr, nullptr, pName, attribute.getValue(), context ) == false )
                            return false;
                    }
                    for ( XMLNode child = element.findChild(); child.isValid(); child = child.findNextSibling() )
                    {
                        const utf8*         pName = child.getName();
                        UIStyleField        field{};
                        const PropertyInfo* pProperty = styleType.findPropertyByNameText( pName );
                        const TypeInfo*     pNested   = pProperty != nullptr ? ValueSerializer::findNestedObjectType( pProperty->_typeName, pProperty->findValueBinding(), SerializeContext::getDefault( SerializePurpose::Authoring ) ) : nullptr;
                        if ( pNested == nullptr || UIStyleFieldTable::tryFindField( pName, field ) == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            formatstring( message.data(), message.capacity(), "Rule has unknown style element <%#>", pName );
                            return fail( context, child, message );
                        }
                        for ( XMLAttribute attribute = child.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                        {
                            const PropertyInfo* pInner = pNested->findPropertyByNameText( attribute.getName() );
                            if ( pInner == nullptr )
                            {
                                fixed_string<constant::buffer::kMax256> message;
                                formatstring( message.data(), message.capacity(), "<%#> has unknown attribute '%#'", pName, attribute.getName() );
                                return fail( context, child, message );
                            }
                            if ( addAssignment( child, rule, field, *pProperty, pNested, pInner, attribute.getName(), attribute.getValue(), context ) == false )
                                return false;
                        }
                    }
                    _pSheet->_listRule.push_back( std::move( rule ) );
                    return true;
                }
            };

            /** @brief 선택자의 이름 글자를 읽습니다(CSS 처럼 `-` 를 받는다). 하나도 없으면 빈 글입니다. */
            static string_view readIdentifier( TextCursor& cursor )
            {
                return cursor.readWhile( []( utf8 ch )
                { return CharUtil::isIdentifierChar( ch ) || ch == '-'; } );
            }

            /** @brief 복합 선택자 하나를 읽습니다. */
            [[nodiscard]] static expected<void> parsePart( string_view text, UIStyleSelectorPart& outPart, uint32& inoutSpecificity )
            {
                TextCursor cursor{ text };
                if ( CharUtil::isAlpha( cursor.peek() ) )
                {
                    outPart._typeName = hashed_string( readIdentifier( cursor ) );
                    inoutSpecificity += 1;
                }
                while ( cursor.isAtEnd() == false )
                {
                    const utf8 marker = cursor.peek();
                    cursor.advance();
                    const string_view identifier = readIdentifier( cursor );
                    if ( identifier.empty() || ( marker != '.' && marker != '#' && marker != ':' ) )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "a selector has unsupported syntax", text } );
                    if ( marker == '.' )
                    {
                        outPart._listClass.push_back( hashed_string( identifier ) );
                        inoutSpecificity += 1u << kClassShift;
                    }
                    else if ( marker == '#' )
                    {
                        if ( outPart._name.empty() == false )
                            return unexpected( Error{ ErrorKind::InvalidArgument, "a selector has two names", text } );
                        outPart._name = hashed_string( identifier );
                        inoutSpecificity += 1u << kNameShift;
                    }
                    else
                    {
                        uint32 bit{ 0 };
                        for ( const StateName& state : kArrStateName )
                        {
                            if ( StringUtil::equals( identifier, string_view( state._pName ) ) )
                                bit = state._bit;
                        }
                        if ( bit == 0 )
                            return unexpected( Error{ ErrorKind::NotFound, "a selector has an unknown state", text }.appendDetail( " :" ).appendDetail( identifier ) );
                        outPart._stateMask |= bit;
                        inoutSpecificity += 1u << kClassShift;
                    }
                }
                return {};
            }

            /** @brief 위젯의 스타일 클래스(공백으로 나눈 이름들)에 @p className 이 있으면 true 입니다. */
            static bool hasStyleClass( const string& styleClass, const hashed_string& className )
            {
                const string_view wanted( className.c_str() );
                size_t            position = 0;
                while ( position < styleClass.size() )
                {
                    while ( position < styleClass.size() && styleClass[position] == ' ' )
                    {
                        ++position;
                    }
                    const size_t start = position;
                    while ( position < styleClass.size() && styleClass[position] != ' ' )
                    {
                        ++position;
                    }
                    if ( position > start && string_view( styleClass ).substr( start, position - start ) == wanted )
                        return true;
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> UIStyleSelector::parse( string_view text, UIStyleSelector& outSelector )
    {
        outSelector     = UIStyleSelector{};
        size_t position = 0;
        while ( position < text.size() )
        {
            while ( position < text.size() && text[position] == ' ' )
            {
                ++position;
            }
            const size_t start = position;
            while ( position < text.size() && text[position] != ' ' )
            {
                ++position;
            }
            if ( position == start )
                break;
            UIStyleSelectorPart part{};
            expected<void>      parsed = UIStyleSheetInternal::parsePart( text.substr( start, position - start ), part, outSelector._specificity );
            if ( parsed.has_value() == false )
                return parsed;
            outSelector._listPart.push_back( std::move( part ) );
        }
        if ( outSelector._listPart.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "selector is empty" } );
        return {};
    }

    bool UIStyleSelector::matchesPart( const UIStyleSelectorPart& part, const Widget& widget, bool bNavigationMode )
    {
        if ( part._typeName.empty() == false )
        {
            const TypeInfo* pType = widget.getTypeInfo();
            if ( pType == nullptr || pType->_name != part._typeName )
                return false;
        }
        if ( part._name.empty() == false && widget.getName() != part._name )
            return false;
        for ( const hashed_string& className : part._listClass )
        {
            if ( UIStyleSheetInternal::hasStyleClass( widget.getStyleClass(), className ) == false )
                return false;
        }
        if ( part._stateMask == 0 )
            return true;
        uint32 states = widget.computeStyleStates();
        if ( bNavigationMode && ( states & UIStyleState::kFocus ) != 0 )
            states |= UIStyleState::kFocusVisible;
        return ( states & part._stateMask ) == part._stateMask;
    }

    bool UIStyleSelector::matches( const Widget& widget, bool bNavigationMode ) const
    {
        if ( _listPart.empty() || matchesPart( _listPart.back(), widget, bNavigationMode ) == false )
            return false;
        const Widget* pAncestor = widget.getParent();
        for ( size_t index = _listPart.size() - 1; index > 0; --index )
        {
            const UIStyleSelectorPart& part = _listPart[index - 1];
            while ( pAncestor != nullptr && matchesPart( part, *pAncestor, bNavigationMode ) == false )
            {
                pAncestor = pAncestor->getParent();
            }
            if ( pAncestor == nullptr )
                return false;
            pAncestor = pAncestor->getParent();
        }
        return true;
    }

    expected<void> UIStyleSheetAsset::parse( string_view text, string_view path, const AssetComposeContext& composeContext, UIStyleSheetAsset& outSheet )
    {
        using Internal = UIStyleSheetInternal;
        UIStyleSheetAsset sheet{};
        sheet._path = PathText::normalizePath( path ).str();
        XMLDocument document;
        // 부모(`_base`)는 데이터 읽기가 펼친다 — 규칙은 `Content/engine/settings/datacataloginheritance.xml` 한 줄이고 합치기 코드는 여기 없다.
        if ( document.parseComposed( text, path, composeContext ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI style sheet is not well-formed XML", document.getLastError() } );
        Internal::ParseContext context{ text, path, {}, &sheet, text.find( DataInheritance::kBaseAttribute ) != string_view::npos };
        const XMLNode          root = document.getRoot();
        if ( root.isValid() == false || root.isNamed( UIStyleSheetAsset::kRootElementName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI style sheet is invalid", XMLDocument::makeSourceError( path, 1, "the root element must be <UIStyleSheet>" ) } );
        ValidationContext issues;
        bool              bVersioned{ false };
        for ( XMLAttribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( attribute.isNamed( sw::kSchemaVersionKey ) == false )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "UIStyleSheet has unknown attribute '%#'", attribute.getName() );
                context.fail( issues, root, message );
                continue;
            }
            int32 version{ 0 };
            if ( StringUtil::parseInt( string( attribute.getValue() ), version ) == false || version != static_cast<int32>( UIStyleSheetAsset::kVersion ) )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#%#' is not supported (expected %#)", string( "_schemaVersion '" ), attribute.getValue(), UIStyleSheetAsset::kVersion );
                context.fail( issues, root, textBuilder.view() );
            }
            bVersioned = true;
        }
        if ( bVersioned == false )
            context.fail( issues, root, "UIStyleSheet needs _schemaVersion" );

        // 변수는 시트 안 어디에 적든 쓸 수 있으므로 먼저 모은다.
        for ( XMLNode child = root.findChild( Internal::kVariableElement ); child.isValid(); child = child.findNextSibling( Internal::kVariableElement ) )
        {
            (void)context.readVariable( child, issues );
        }
        for ( XMLNode child = root.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            const utf8* pName = child.getName();
            if ( XMLNode::isSameName( pName, Internal::kVariableElement ) || XMLNode::isSameName( pName, Internal::kVariationElement ) )
                continue;
            if ( XMLNode::isSameName( pName, Internal::kRuleElement ) == false )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "UIStyleSheet has unknown element <%#>", pName );
                context.fail( issues, child, message );
                continue;
            }
            (void)context.readRule( child, issues );
        }
        // 변형은 시트의 규칙이 다 모인 뒤에 푼다 — 시트 어디에 적든 같다.
        for ( XMLNode child = root.findChild( Internal::kVariationElement ); child.isValid(); child = child.findNextSibling( Internal::kVariationElement ) )
        {
            (void)context.expandTypeVariation( child, issues );
        }
        if ( issues.hasError() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI style sheet is invalid", issues.joinMessages() } );
        outSheet = std::move( sheet );
        return {};
    }

    void UIStyleSheetAsset::applyAssignment( const UIStyleAssignment& assignment, WidgetStyle& inoutStyle )
    {
        // 스타일 타입이 다시 등록됐으면(핫 리로드) 참조가 낡았다 — 시트를 다시 읽을 때까지 그 필드는 쓰지 않는다(매달린 포인터로 쓰지 않는다).
        const PropertyInfo* pProperty = assignment._property.find();
        if ( pProperty == nullptr )
            return;
        if ( assignment._nestedProperty.isSet() == false )
        {
            (void)PropertySerializer::applyPropertyText( *pProperty, MutableObjectAddress{ &inoutStyle }, assignment._text, SerializeContext::getDefault( SerializePurpose::Authoring ) ); // 읽을 때 이미 확인했다
            return;
        }
        const PropertyInfo* pNestedProperty = assignment._nestedProperty.find();
        if ( pNestedProperty == nullptr )
            return;
        void* pNested = pProperty->getRawPointer( &inoutStyle );
        (void)PropertySerializer::applyPropertyText( *pNestedProperty, MutableObjectAddress{ pNested }, assignment._text, SerializeContext::getDefault( SerializePurpose::Authoring ) ); // 읽을 때 이미 확인했다
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( UIStyleSheetAsset, UIStyleSheetAsset::kAssetType );
} // namespace sw
