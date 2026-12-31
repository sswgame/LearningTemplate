#include "pch.h"

#include "Engine/UI/Style/UIStyleSheetAsset.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/UI/Style/UIStyleTransitionState.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief `<Variable _name _value/>` 입니다. */
    REFLECT()
    struct UIStyleVariableDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "_name" )
        string _name{};
        PROPERTY( Required, Name = "_value" )
        string _value{}; ///< 빈 글도 값이다
    };

    /** @brief `<TypeVariation _name _extends/>` 입니다. */
    REFLECT()
    struct UIStyleTypeVariationDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "_name" )
        hashed_string _name{};
        PROPERTY( Required, Name = "_extends" )
        hashed_string _extends{};
    };

    /** @brief `<Rule _selector …>` 입니다. 선택자 밖의 속성은 스타일 필드라 열린 이름 목록이 받는다. */
    REFLECT()
    struct UIStyleRuleDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "_selector" )
        string _selector{};
        PROPERTY()
        ExtraAttributeList<NamedText> _listEntry{};
    };

    /** @brief `<Rule>` 의 자식 원소(구조체 스타일 필드 하나)입니다. 속성은 그 구조체의 칸이라 열린 이름 목록이 받는다. */
    REFLECT()
    struct UIStyleNestedDef
    {
        REFLECT_BODY();

        PROPERTY()
        ExtraAttributeList<NamedText> _listEntry{};
    };

    namespace
    {
        struct UIStyleSheetAssetInternal
        {
            static constexpr utf8 kVariableElement[]  = "Variable";
            static constexpr utf8 kRuleElement[]      = "Rule";
            static constexpr utf8 kVariationElement[] = "TypeVariation";
            static constexpr utf8 kVariablePrefix     = '$';

            /** @brief 특정도 항목(이름, 클래스와 상태, 타입)의 비트 이동량입니다. */
            static constexpr uint32 kNameShift  = 16;
            static constexpr uint32 kClassShift = 8;

            static constexpr const utf8* kLogID = "UIStyleSheet.Invalid";

            /** @brief 파싱 한 번의 문맥입니다. */
            struct ParseContext : XMLSourceReporter
            {
                vector<UIStyleVariableDef> _listVariable;
                UIStyleSheetAsset*         _pSheet;

                /**
                 * @brief 형식 변형 하나를 규칙으로 풉니다. `_extends` 클래스를 쓰는 모든 규칙(`:hover` 같은 상태와 자손 선택자 포함)을 `_name` 클래스로 바꿔 복제해 시트 맨 앞에 둡니다.
                 * @details 맨 앞이라 같은 특정도에서 시트에 적은 변형 자신의 규칙이 이긴다 — 차이만 적으면 된다(Godot Theme Type Variation 의 base type, USS 는 이 기능이 없어 클래스를 둘 다 적는다).
                 *          읽을 때 끝나므로 선택자 비교 · 위젯 쪽 코드가 변형을 모른다. 앞서 푼 변형의 복제도 다시 보므로 변형의 변형은 선언 순서대로 적는다.
                 * @return 부모 클래스를 쓰는 규칙이 없으면(철자 오류) 그 오류입니다.
                 */
                [[nodiscard]] bool expandTypeVariation( const XMLNode& element, ValidationContext& context ) const
                {
                    const auto [def, bRead] = XMLFields::readProperties<UIStyleTypeVariationDef>( element, _source, context );
                    if ( bRead == false )
                        return false;
                    if ( def._name == def._extends )
                        return fail( context, element, "TypeVariation needs _name and a different _extends" );
                    vector<UIStyleRule> listRule;
                    for ( const UIStyleRule& rule : _pSheet->_listRule )
                    {
                        UIStyleRule clone = rule;
                        bool        bUses{ false };
                        for ( UIStyleRule::Selector::Part& part : clone._selector._listPart )
                        {
                            for ( hashed_string& className : part._listClass )
                            {
                                if ( className == def._extends )
                                {
                                    className = def._name;
                                    bUses     = true;
                                }
                            }
                        }
                        if ( bUses )
                            listRule.push_back( std::move( clone ) );
                    }
                    if ( listRule.empty() )
                        return failFormat( context, element, "TypeVariation '%#' extends class '%#' that no rule uses", def._name.c_str(), def._extends.c_str() );
                    for ( UIStyleRule& rule : _pSheet->_listRule )
                    {
                        listRule.push_back( std::move( rule ) );
                    }
                    _pSheet->_listRule = std::move( listRule );
                    return true;
                }

                /** @brief 값 텍스트의 `$변수` 를 해석합니다. 모르는 변수면 false 입니다. */
                [[nodiscard]] bool tryResolveValue( const utf8* pValue, string& outText ) const
                {
                    if ( pValue == nullptr || pValue[0] != kVariablePrefix )
                    {
                        outText = pValue != nullptr ? pValue : "";
                        return true;
                    }
                    const string_view name( pValue + 1 );
                    for ( const UIStyleVariableDef& variable : _listVariable )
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
                [[nodiscard]] bool addAssignment( const XMLNode& node, UIStyleRule& inoutRule, UIStyleField field, const TypeInfo* pNestedType,
                                                  const PropertyInfo* pNested, const utf8* pName, const utf8* pValue, ValidationContext& context ) const
                {
                    // 같은 원소를 두 번 적으면(`<_font …/><_font …/>`) 뒤의 값이 앞의 값을 말없이 덮는다.
                    const bool bRepeated = ContainerUtil::containsIf( inoutRule._listAssignment, [field, pNested]( const UIStyleAssignment& written )
                    { return written._field == field && written._nestedProperty.find() == pNested; } );
                    if ( bRepeated )
                        return failFormat( context, node, "Rule writes '%#' twice", pName );
                    const PropertyInfo& property = UIStyleFieldTable::getProperty( field );
                    UIStyleAssignment   assignment{};
                    assignment._field    = field;
                    assignment._property = PropertyHandle::of( *WidgetStyle::StaticType(), property );
                    if ( pNested != nullptr )
                        assignment._nestedProperty = PropertyHandle::of( *pNestedType, *pNested );
                    if ( tryResolveValue( pValue, assignment._text ) == false )
                        return failFormat( context, node, "Rule uses unknown variable '%#'", pValue );
                    WidgetStyle scratch{};
                    void*       pTarget = pNested != nullptr ? property.getRawPointer( &scratch ) : &scratch;
                    const bool  bRead   = PropertySerializer::applyPropertyText( pNested != nullptr ? *pNested : property, MutableObjectAddress{ pTarget }, assignment._text, SerializeContext::getDefault( SerializePurpose::Authoring ) );
                    if ( bRead == false )
                        return failFormat( context, node, "Rule value '%#' cannot be read as '%#'", assignment._text, pName );
                    if ( field == UIStyleFieldTable::of<&WidgetStyle::_transition>() )
                    {
                        UIStyleTransition    styleTransition{};
                        const expected<void> transition = UIStyleTransition::parse( assignment._text, styleTransition );
                        if ( transition.has_value() == false )
                            return failFormat( context, node, "Rule _transition: %#", transition.error() );
                    }
                    inoutRule._listAssignment.push_back( std::move( assignment ) );
                    return true;
                }

                /** @brief 변수 원소 하나를 읽습니다. */
                [[nodiscard]] bool readVariable( const XMLNode& element, ValidationContext& context )
                {
                    auto [variable, bRead] = XMLFields::readProperties<UIStyleVariableDef>( element, _source, context );
                    if ( bRead == false )
                        return false;
                    if ( variable._name.empty() )
                        return fail( context, element, "Variable needs a non-empty _name" );
                    if ( VectorUtil::findBy<&UIStyleVariableDef::_name>( _listVariable, variable._name ) != nullptr )
                        return failFormat( context, element, "Variable '%#' is written twice", variable._name );
                    _listVariable.push_back( std::move( variable ) );
                    return true;
                }

                /** @brief 규칙 원소 하나를 읽습니다. */
                [[nodiscard]] bool readRule( const XMLNode& element, ValidationContext& context ) const
                {
                    UIStyleRule rule{};
                    rule._sourceLine = findLine( element );
                    // 선택자 밖의 속성은 스타일 필드라 열린 이름 목록(`UIStyleRuleDef::_listEntry`)이 받는다.
                    const auto [def, bRead] = XMLFields::readProperties<UIStyleRuleDef>( element, _source, context, &XMLFields::isChildReadByCaller );
                    if ( bRead == false )
                        return false;
                    if ( def._selector.empty() )
                        return fail( context, element, "Rule needs _selector" );
                    const expected<void> selector = UIStyleSheetAssetInternal::parse( def._selector, rule._selector );
                    if ( selector.has_value() == false )
                        return failFormat( context, element, "%#", selector.error() );

                    for ( const NamedText& entry : def._listEntry )
                    {
                        const utf8*  pName = entry._name.c_str();
                        UIStyleField field{};
                        if ( UIStyleFieldTable::tryGetField( pName, field ) == false )
                            return failFormat( context, element, "Rule has unknown style property '%#'", pName );
                        if ( addAssignment( element, rule, field, nullptr, nullptr, pName, entry._value.c_str(), context ) == false )
                            return false;
                    }
                    for ( const XMLNode child : element.children() )
                    {
                        const utf8*         pName = child.getName();
                        UIStyleField        field{};
                        const PropertyInfo* pProperty = UIStyleFieldTable::tryGetField( pName, field ) ? &UIStyleFieldTable::getProperty( field ) : nullptr;
                        const TypeInfo*     pNested   = pProperty != nullptr ? ValueSerializer::findNestedObjectType( pProperty->_typeName, pProperty->findValueBinding(), SerializeContext::getDefault( SerializePurpose::Authoring ) ) : nullptr;
                        if ( pNested == nullptr )
                            return failFormat( context, child, "Rule has unknown style element <%#>", pName );
                        const auto [nested, bNestedRead] = XMLFields::readProperties<UIStyleNestedDef>( child, _source, context );
                        if ( bNestedRead == false )
                            return false;
                        for ( const NamedText& entry : nested._listEntry )
                        {
                            const PropertyInfo* pInner = pNested->findPropertyByNameText( entry._name.c_str() );
                            if ( pInner == nullptr )
                                return failFormat( context, child, "<%#> has unknown attribute '%#'", pName, entry._name.c_str() );
                            if ( addAssignment( child, rule, field, pNested, pInner, entry._name.c_str(), entry._value.c_str(), context ) == false )
                                return false;
                        }
                    }
                    _pSheet->_listRule.push_back( std::move( rule ) );
                    return true;
                }
            };

            /** @brief 종류의 로더입니다(카탈로그 편집기 · 맵 검사의 검증). 화면은 `UITextAssetCache` 가 같은 문맥과 같은 `parse` 로 읽는다. */
            [[nodiscard]] static bool loadSheet( const AssetID& assetID, UIStyleSheetAsset& outSheet )
            {
                string text;
                if ( AssetIO::readTextAssetOrLog( assetID, "UI 스타일 시트", text ) == false )
                    return false;
                const expected<void> parsed = UIStyleSheetAsset::parse( text, assetID.view(), AssetComposer::forDocument().withAsset( assetID ), outSheet );
                if ( parsed.has_value() == false )
                    SW_LOG_ERROR_ID( "UIStyleSheet.LoadFailed", "[UI] 스타일 시트가 올바르지 않습니다: %#", parsed.error() );
                return parsed.has_value();
            }

            /** @brief 선택자의 이름 글자를 읽습니다(CSS 처럼 `-` 를 받는다). 하나도 없으면 빈 글입니다. */
            static string_view readIdentifier( TextCursor& cursor )
            {
                return cursor.readWhile( []( utf8 ch )
                { return CharUtil::isIdentifierChar( ch ) || ch == '-'; } );
            }

            /** @brief 복합 선택자 하나를 읽습니다. */
            [[nodiscard]] static expected<void> parsePart( string_view text, UIStyleRule::Selector::Part& outPart, uint32& inoutSpecificity )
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
                    const string_view identifier   = readIdentifier( cursor );
                    const bool        bKnownMarker = marker == '.' || marker == '#' || marker == ':';
                    if ( identifier.empty() || bKnownMarker == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a selector has unsupported syntax", text } );
                    if ( marker == '.' )
                    {
                        outPart._listClass.push_back( hashed_string( identifier ) );
                        inoutSpecificity += 1u << kClassShift;
                    }
                    else if ( marker == '#' )
                    {
                        if ( outPart._name.empty() == false )
                            return unexpected( Error{ Error::Type::InvalidArgument, "a selector has two names", text } );
                        outPart._name = hashed_string( identifier );
                        inoutSpecificity += 1u << kNameShift;
                    }
                    else
                    {
                        UIStyleState state{ UIStyleState::None };
                        for ( const UIStyleStateName& row : kArrUIStyleStateName )
                        {
                            if ( StringUtil::equals( identifier, string_view( row._pName ) ) )
                                state = row._state;
                        }
                        if ( state == UIStyleState::None )
                            return unexpected( Error{ Error::Type::NotFound, "a selector has an unknown state", text }.appendDetail( " :" ).appendDetail( identifier ) );
                        outPart._stateMask |= state;
                        inoutSpecificity += 1u << kClassShift;
                    }
                }
                return {};
            }

            /** @brief 위젯의 스타일 클래스(공백으로 나눈 이름들)에 @p className 이 있으면 true 입니다. */
            static bool hasStyleClass( const string& styleClass, const hashed_string& className )
            {
                // 고르기마다 불려 할당하지 않는 토큰 순회를 쓴다.
                const string_view wanted = className.view(); // c_str 로 만들면 선택자 비교마다 길이를 다시 센다
                bool              bFound = false;
                StringUtil::forEachToken( styleClass, " ", [&wanted, &bFound]( string_view token )
                {
                    bFound = token == wanted;
                    return bFound == false;
                } );
                return bFound;
            }

            /** @brief 선택자 문자열을 읽습니다. 모르는 문법이나 상태 이름이면 그 이유입니다. */
            static expected<void> parse( string_view text, UIStyleRule::Selector& outSelector )
            {
                outSelector = UIStyleRule::Selector{};
                for ( const string_view token : StringUtil::split( text, " ", StringUtil::kSplitDropEmpty ) )
                {
                    UIStyleRule::Selector::Part part{};
                    expected<void>              parsed = UIStyleSheetAssetInternal::parsePart( token, part, outSelector._specificity );
                    if ( parsed.has_value() == false )
                        return parsed;
                    outSelector._listPart.push_back( std::move( part ) );
                }
                if ( outSelector._listPart.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "selector is empty" } );
                return {};
            }
        };
    } // namespace

    bool UIStyleRule::Selector::matchesPart( const Part& part, const Widget& widget, bool bNavigationMode )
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
            if ( UIStyleSheetAssetInternal::hasStyleClass( widget.getStyleClass(), className ) == false )
                return false;
        }
        if ( part._stateMask == UIStyleState::None )
            return true;
        UIStyleState states = widget.computeStyleStates();
        if ( bNavigationMode && EnumUtil::hasAnyFlag( states, UIStyleState::Focus ) )
            states |= UIStyleState::FocusVisible;
        return EnumUtil::hasFlag( states, part._stateMask );
    }

    bool UIStyleRule::Selector::matches( const Widget& widget, bool bNavigationMode ) const
    {
        if ( _listPart.empty() || matchesPart( _listPart.back(), widget, bNavigationMode ) == false )
            return false;
        const Widget* pAncestor = widget.getParent();
        for ( size_t index = _listPart.size() - 1; index > 0; --index )
        {
            const Part& part = _listPart[index - 1];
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

    expected<void> UIStyleSheetAsset::parse( string_view text, string_view path, const AssetComposer& composeContext, UIStyleSheetAsset& outSheet )
    {
        using Internal = UIStyleSheetAssetInternal;
        UIStyleSheetAsset sheet{};
        sheet._path = PathUtil::normalizePath( path ).str();
        XMLDocument document;
        // 부모(`_base`)는 데이터 읽기가 펼친다 — 규칙은 `Content/engine/resource/settings/data_catalog_inheritance.xml` 한 줄이고 합치기 코드는 여기 없다.
        if ( DataDocumentUtil::parseComposed( document, text, path, composeContext ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the UI style sheet is not well-formed XML", document.getLastError() } );
        Internal::ParseContext context{
            { XMLSourceText{ path, document.getSourceText() }, Internal::kLogID }, // 부모를 합친 글이면 원문이 비어 줄을 적지 않는다
            {},
            &sheet
        };
        const XMLNode root = document.getRoot();
        if ( root.isValid() == false || root.isNamed( UIStyleSheetAsset::kRootElementName ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the UI style sheet is invalid", XMLDocument::makeSourceError( path, 1, "the root element must be <UIStyleSheet>" ) } );
        ValidationContext issues;
        (void)context.validateSchemaVersion( issues, root, UIStyleSheetAsset::kVersion );

        // 표 순서로 읽는다. 변수는 시트 어디에 적든 쓰므로 먼저 모으고, 변형은 규칙이 다 모인 뒤에 푼다.
        using Element                          = XMLElementRow<Internal::ParseContext>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::ParseContext::readVariable>( Internal::kVariableElement ),
            Element::of<&Internal::ParseContext::readRule>( Internal::kRuleElement ),
            Element::of<&Internal::ParseContext::expandTypeVariation>( Internal::kVariationElement ),
        };
        XMLElementReadResult::readChildrenInTableOrder( context, root, issues, kArrElement, context._source ).relayTo( issues );
        if ( issues.hasError() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the UI style sheet is invalid", issues.joinMessages() } );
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

    SW_ASSET_TYPE( UIStyleSheetAsset, UIStyleSheetAsset::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::with<UIStyleSheetAsset, &UIStyleSheetAssetInternal::loadSheet>( MemoryTag::UI ) ) );
} // namespace sw

#include "UIStyleSheetAsset.cpp.gen.inl"
