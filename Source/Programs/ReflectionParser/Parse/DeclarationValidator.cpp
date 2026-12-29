#include "pch.h"

#include "Programs/ReflectionParser/Parse/DeclarationValidator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    namespace
    {
        struct DeclarationValidatorInternal
        {
            /** @brief 받는 단위 철자를 `a, b, c` 꼴 한 줄로 씁니다(오류 글). */
            static string makeUnitList()
            {
                string text;
                StringUtil::appendJoined( text, kArrReflectUnit, ", ", []( const ReflectUnit& unit )
                { return unit._pName; } );
                return text;
            }

            /** @brief 검증 함수(`void fn( ValidationContext& )`)가 그 이름으로 선언됐는지 봅니다. */
            static bool isValidatorDeclared( const vector<ParsedMethodSignature>& listMethodSignature, const string_view name )
            {
                for ( const ParsedMethodSignature& signature : listMethodSignature )
                {
                    const bool bMatchesValidationSignature = signature._name == name && signature._listParameterTypeName.size() == 1 &&
                                                             signature._listParameterTypeName[0] == annotation::kValidationContextTypeName;
                    if ( bMatchesValidationSignature )
                        return true;
                }
                return false;
            }

            /** @brief 이름이 같은 메서드 중 인자 수가 @p maxParameterCount 이하인 첫 것입니다. 없으면 nullptr 입니다. */
            static const ParsedMethodSignature* findMethodSignature( const vector<ParsedMethodSignature>& listMethodSignature, const string_view name, const size_t maxParameterCount )
            {
                for ( const ParsedMethodSignature& signature : listMethodSignature )
                {
                    if ( signature._name == name && signature._listParameterTypeName.size() <= maxParameterCount )
                        return &signature;
                }
                return nullptr;
            }

            /** @brief 칸의 값(컨테이너면 원소)이 시간 길이(`sw::Duration`)인지 형식의 정체로 봅니다. */
            static bool isDurationValue( const ParsedPropertyInfo& prop, const CXType valueType )
            {
                const string identity = prop._container._bIsContainer == SW_TRUE ? prop._container._elementIdentity : CursorReader::getTypeIdentity( valueType );
                return identity == typeidentity::kDuration;
            }

            /** @brief 열거자 목록에서 이름(대소문자 무시)이 같은 열거자입니다. 없으면 nullptr 입니다. */
            static const ParsedEnumeratorInfo* findEnumeratorIgnoreCase( const ParsedEnumInfo& enumInfo, const string_view name )
            {
                for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
                {
                    if ( StringUtil::equals( enumerator._name, name, TextCase::IgnoreCase ) )
                        return &enumerator;
                }
                return nullptr;
            }

            /** @brief `name` · `!name` · `name == Value` · `name != Value` 꼴인지 봅니다(값은 식별자 · 정수 · `Enum::Value`). */
            static bool isEditConditionWellFormed( const string_view text )
            {
                const ParsedEditCondition condition = ParsedEditCondition::split( text );
                if ( condition.isComparison() == false )
                    return StringUtil::isIdentifier( condition._subject );
                string_view       enumName;
                const string_view value = TypeSpelling::splitLastScope( condition._value, enumName );
                int64             number{ 0 };
                return condition._bNegate == SW_FALSE && StringUtil::isIdentifier( condition._subject ) &&
                       ( StringUtil::isIdentifier( value ) || StringUtil::parseInt64( value, number ) );
            }

            /** @brief 조건식이 보는 이름이 @p type 이 선언한 프로퍼티(C++ 이름)인지 봅니다. */
            static bool hasEditConditionSubject( const ParsedTypeInfo& type, const string_view text )
            {
                return type.findProperty( ParsedEditCondition::split( text )._subject ) != nullptr;
            }

            /** @brief @p type 이 부모를 가리키는 칸(`InheritParent`)을 선언했는지 봅니다. */
            static bool hasInheritParent( const ParsedTypeInfo& type )
            {
                return ContainerUtil::containsIf( type._listProperty, []( const ParsedPropertyInfo& prop )
                { return prop._bInheritParent == SW_TRUE; } );
            }
        };
    } // namespace

    bool DeclarationValidator::validateTickMode( const ParsedTypeInfo& type )
    {
        if ( type._tickMode.empty() )
            return true;
        // 철자는 엔진 enum 과 같은 표를 본다(생성 코드가 `::sw::TickMode::<철자>` 로 그대로 쓴다).
#define REGISTER_TICK_MODE( Name ) \
    if ( type._tickMode == #Name ) \
        return true;
#include "Core/ReflectionSchema/PredefinedTickMode.xxx"
#undef REGISTER_TICK_MODE
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORUnknownTickMode", type._site, "REFLECT( TickMode = %# ) on '%#' - TickMode is Batch, Task or Main.", type._tickMode, type._fullyQualifiedName );
        return false;
    }

    bool DeclarationValidator::validateMemberFunctions( ParsedTypeInfo& type, const vector<ParsedMethodSignature>& listMethodSignature )
    {
        bool bValid = true;
        if ( type._readValidate.empty() == false && DeclarationValidatorInternal::isValidatorDeclared( listMethodSignature, type._readValidate ) == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORREFLECTReadValidateNeeds", type._site,
                                    "REFLECT( ReadValidate = %# ) on '%#' needs a method of the same type: void %#( ValidationContext& context ) [const].", type._readValidate,
                                    type._fullyQualifiedName, type._readValidate );
            bValid = false;
        }
        for ( ParsedPropertyInfo& prop : type._listProperty )
        {
            if ( prop._repNotify.empty() )
                continue;
            const string                 owner           = TypeSpelling::joinScope( type._fullyQualifiedName, prop._name );
            const ParsedMethodSignature* pSignature      = DeclarationValidatorInternal::findMethodSignature( listMethodSignature, prop._repNotify, 1 );
            const bool                   bTakesOld       = pSignature != nullptr && pSignature->_listParameterTypeName.size() == 1;
            const bool                   bOldTypeDiffers = bTakesOld && pSignature->_listParameterTypeName[0] != prop._typeName;
            if ( pSignature == nullptr || bOldTypeDiffers )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRepNotifyNeeds", type._site, "PROPERTY( RepNotify = %# ) on '%#' needs a method of the same type named '%#' taking nothing or the old "
                                                                                              "value (const %#&).",
                                        prop._repNotify, owner, prop._repNotify, prop._typeName );
                bValid = false;
                continue;
            }
            prop._bRepNotifyTakesOldValue = bTakesOld ? SW_TRUE : SW_FALSE;
        }
        return bValid;
    }

    bool DeclarationValidator::validatePropertyFlags( const ParsedTypeInfo& type )
    {
        bool bValid = true;
        for ( const ParsedPropertyInfo& prop : type._listProperty )
        {
            const string owner = TypeSpelling::joinScope( type._fullyQualifiedName, prop._name );
            // 기본값은 칸 하나에 넣는 대입으로 생성된다(`_pApplyDefault`) — 컨테이너는 읽기가 원소를 채우므로 기본값 자리가 없다.
            if ( prop._defaultValue.empty() == false && prop._container._bIsContainer == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYDefaultContainer", type._site, "PROPERTY( Default = \"%#\" ) on '%#' - a container has no single default value. Initialize it in C++.",
                                        prop._defaultValue, owner );
                bValid = false;
            }
            // 기반이 없으면 조건식의 이름은 이 타입의 프로퍼티여야 한다. 기반이 있으면 생성된 판정의 멤버 접근이 컴파일에서 본다.
            const bool bConditionOnRootType = prop._editCondition.empty() == false && type._baseCount == 0;
            if ( bConditionOnRootType && DeclarationValidatorInternal::hasEditConditionSubject( type, prop._editCondition ) == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYEditConditionName", type._site, "PROPERTY( EditCondition = \"%#\" ) on '%#' - names a property '%#' does not declare.",
                                        prop._editCondition, owner, type._fullyQualifiedName );
                bValid = false;
            }
            // 이름 · 경로 칸의 C++ 문자열 기본값은 데이터가 그 칸을 안 적을 때 조용히 쓰인다(발 뼈 `foot.l` 이 실제 스켈레톤의 `foot_l` 과 어긋나 측정이 늘 0 이었다).
            // 데이터마다 다른 값이면 Required 로 데이터에 적고, 엔진이 정한 기본값이면 DefaultName 으로 그 뜻을 선언에 적는다.
            const bool bNameDefaultUndeclared = prop._bHasNameLiteralDefault == SW_TRUE && prop._bRequired == SW_FALSE && prop._bTransient == SW_FALSE && prop._bDefaultName == SW_FALSE;
            if ( bNameDefaultUndeclared )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYNameDefaultUndeclared", type._site, "PROPERTY() on '%#' - a name/path field with a C++ string default is used silently when data omits it. Remove the "
                                                                                                     "default and write PROPERTY( Required ) with the value in the data, or mark an engine default with PROPERTY( DefaultName ).",
                                        owner );
                bValid = false;
            }
            if ( prop._bDefaultName == SW_TRUE && prop._bHasNameLiteralDefault == SW_FALSE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYDefaultNameWithoutDefault", type._site, "PROPERTY( DefaultName ) on '%#' - the field is not a name/path field with a C++ string default in the header. "
                                                                                                         "Put the default in the header initializer, or remove DefaultName.",
                                        owner );
                bValid = false;
            }
            // 줄을 자리 순서로 채우는 칸은 한 겹 순서 있는 목록뿐이다 — 집합 · 맵 · 중첩 목록은 읽기가 받을 시퀀스가 없다.
            const bool bOrderedList = prop._container.isFlatOrderedSequence();
            if ( prop._bExtraAttributes == SW_TRUE && bOrderedList == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYExtraAttributesNotList", type._site, "PROPERTY( ExtraAttributes ) on '%#' - the field must be a list of structs (name, value).", owner );
                bValid = false;
            }
            const bool bUnorderedContainer = prop._container._bIsContainer == SW_TRUE && bOrderedList == false;
            if ( prop._bChildElement == SW_TRUE && bUnorderedContainer )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYChildElementNotList", type._site, "PROPERTY( ChildElement ) on '%#' - a set, a map or a nested container has no rows. Use a struct, an optional struct or an ordered list.", owner );
                bValid = false;
            }
            if ( prop._bRepeatedElement == SW_TRUE && bOrderedList == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRepeatedElementNotList", type._site, "PROPERTY( RepeatedElement ) on '%#' - the field must be a list. Write ChildElement for one struct.", owner );
                bValid = false;
            }
            if ( prop._bNonEmpty == SW_TRUE && bOrderedList == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYNonEmptyNotList", type._site, "PROPERTY( NonEmpty ) on '%#' - the field must be a list. Write Required for one value.", owner );
                bValid = false;
            }
            // 원문을 담을 수 있는 것은 글뿐이다. 이름(`hashed_string`)은 대소문자를 잃는다.
            const bool bText = prop._layoutType != nullptr && prop._layoutType->_type == LayoutValueType::String;
            if ( prop._bRawJSON == SW_TRUE && bText == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRawJSONNotText", type._site, "PROPERTY( RawJSON ) on '%#' - the field must be a string. It keeps the written JSON value as text.", owner );
                bValid = false;
            }
            // 한 칸을 적는 자리는 하나다 — 속성 · 감싼 원소 · 되풀이하는 원소 · 본문 가운데 둘을 고르면 읽기가 어느 쪽을 볼지 정하지 못한다.
            const int32 placeCount = static_cast<int32>( prop._bExtraAttributes ) + static_cast<int32>( prop._bChildElement ) + static_cast<int32>( prop._bRepeatedElement ) + static_cast<int32>( prop._bElementText );
            if ( placeCount > 1 )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYElementPlaceTwice", type._site, "PROPERTY( ... ) on '%#' - ExtraAttributes, ChildElement, RepeatedElement and ElementText exclude each other. Keep one.",
                                        owner );
                bValid = false;
            }
            const bool bWrappedList = prop._bChildElement == SW_TRUE && prop._container._bIsContainer == SW_TRUE;
            if ( prop._itemElement.empty() == false && bWrappedList == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYItemElementNotWrapped", type._site, "PROPERTY( ItemElement = \"%#\" ) on '%#' - it names the rows of a wrapped list. Write it with ChildElement on a list field.",
                                        prop._itemElement, owner );
                bValid = false;
            }
            if ( prop._bRequired == SW_TRUE && prop._bRequiredAtRoot == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRequiredTwice", type._site, "PROPERTY( Required, RequiredAtRoot ) on '%#' - Required already covers every element. Keep one.", owner );
                bValid = false;
            }
            // 부모를 가리키는 칸이 없으면 "부모가 없을 때만" 은 늘 참이다 — Required 로 적는다(기반 타입의 칸은 등록이 합쳐 보므로 기반이 있으면 넘긴다).
            const bool bRequiredAtRootOfRootType = prop._bRequiredAtRoot == SW_TRUE && type._baseCount == 0;
            if ( bRequiredAtRootOfRootType && DeclarationValidatorInternal::hasInheritParent( type ) == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRequiredAtRootNoParent", type._site,
                                        "PROPERTY( RequiredAtRoot ) on '%#' - '%#' has no PROPERTY( InheritParent ) field, so every element is a root. Write Required.", owner, type._fullyQualifiedName );
                bValid = false;
            }
            // 혼자 적은 `CustomState` 는 이 목록에 오지 않는다(개발 구성 칸은 `_listDevProperty`, `MemberCollector::collectDevProperties`). 온 것은 다른 키와 함께 적었거나 메서드에 단 것이다.
            if ( prop._bCustomState == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYCustomStateWithKey", type._site,
                                        "PROPERTY( CustomState, ... ) '%#' - 주인의 손 직렬화(serializeState)가 싣는 값 멤버는 리플렉션 칸이 아니다. CustomState 만 남기거나, 칸이면 CustomState 를 지운다.", owner );
                bValid = false;
            }
            if ( prop._bRuntimeState == SW_FALSE )
                continue;
            if ( prop._bTransient == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRuntimeStateTransient", type._site, "PROPERTY( RuntimeState, Transient ) on '%#' - RuntimeState is written to snapshots and saves, Transient is never "
                                                                                                     "written. Keep one.",
                                        owner );
                bValid = false;
            }
            if ( prop._bRequired == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRuntimeStateRequired", type._site, "PROPERTY( RuntimeState, Required ) on '%#' - authoring files never write a RuntimeState field, so it cannot be "
                                                                                                    "required.",
                                        owner );
                bValid = false;
            }
        }
        return bValid;
    }

    bool DeclarationValidator::validatePropertyRedirects( const ParsedTypeInfo& type )
    {
        bool                              bValid       = true;
        const vector<ParsedPropertyInfo>& listProperty = type._listProperty;
        vector<string_view>               listSeenAlias{};
        // 두 칸의 속성 이름(앞의 `_` · 불리언 `b` 를 뗀 것, `_glide` 와 `_bGlide` 는 둘 다 `glide`, 직접 적은 `Name` 은 그대로)이 겹치면
        // 속성으로 읽는 문서(`XMLFields` · JSON 키)에서 한 속성이 두 칸에 걸리고 앞의 칸은 말없이 초기값으로 남는다. 파서는 어느 형식이 그런 문서로
        // 읽히는지 모르므로 모든 형식에서 막는다. 기반 칸과의 겹침은 한 헤더에서 보이지 않아 등록이 본다(`TypeRegistry::reportHiddenBaseProperties`).
        vector<string> listKey{};
        for ( const ParsedPropertyInfo& prop : listProperty )
        {
            string key = prop._externalKey.empty() ? ReflectionNameUtil::makePropertyAttributeName( prop._name ) : prop._name;
            for ( size_t otherIndex = 0; otherIndex < listKey.size(); ++otherIndex )
            {
                if ( StringUtil::equals( key, listKey[otherIndex], TextCase::IgnoreCase ) )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYKeyDeclared", type._site, "PROPERTY() '%#' and '%#' in '%#' are both written as '%#' in data files - rename one of the two.",
                                            listProperty[otherIndex]._memberName, prop._memberName, type._fullyQualifiedName, key );
                    bValid = false;
                }
            }
            listKey.push_back( std::move( key ) );
        }
        for ( const ParsedPropertyInfo& prop : listProperty )
        {
            for ( const string& alias : prop._listAlias )
            {
                const string owner = TypeSpelling::joinScope( type._fullyQualifiedName, prop._name );
                for ( const ParsedPropertyInfo& other : listProperty )
                {
                    if ( StringUtil::equals( alias, other._name, TextCase::IgnoreCase ) )
                    {
                        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYAliasCurrent", type._site, "PROPERTY( Alias = %# ) on '%#' is the current name of '%#' - an old name must not be a field that exists now.",
                                                alias, owner, other._name );
                        bValid = false;
                    }
                }
                for ( const string_view seen : listSeenAlias )
                {
                    if ( StringUtil::equals( alias, seen, TextCase::IgnoreCase ) )
                    {
                        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYAliasDeclared", type._site, "PROPERTY( Alias = %# ) on '%#' is declared twice in '%#' - one old name reads into one field.", alias,
                                                owner, type._fullyQualifiedName );
                        bValid = false;
                    }
                }
                listSeenAlias.push_back( alias );
            }
        }
        return bValid;
    }

    bool DeclarationValidator::validateEnumeratorRedirects( const ParsedEnumInfo& enumInfo )
    {
        bool                                      bValid       = true;
        const vector<pair<string, string>>* const arrList[]    = { &enumInfo._listValueAlias, &enumInfo._listRemovedEnumerator };
        const utf8* const                         arrKeyName[] = { "ValueAlias", "Removed" };
        vector<string_view>                       listSeenOld{};
        for ( size_t listIndex = 0; listIndex < SW_COUNT_OF( arrList ); ++listIndex )
        {
            for ( const auto& [oldName, targetName] : *arrList[listIndex] )
            {
                const utf8* const pKey = arrKeyName[listIndex];
                if ( oldName.empty() || targetName.empty() )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMExpectsOld", enumInfo._site, "ENUM( %# ) on '%#' expects \"Old:Target\", got '%#:%#'.", pKey, enumInfo._fullyQualifiedName, oldName,
                                            targetName );
                    bValid = false;
                    continue;
                }
                const ParsedEnumeratorInfo* pTarget = DeclarationValidatorInternal::findEnumeratorIgnoreCase( enumInfo, targetName );
                if ( pTarget == nullptr || pTarget->_name != targetName )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMNotEnumerator", enumInfo._site, "ENUM( %# = \"%#:%#\" ) on '%#' - '%#' is not an enumerator of it (spell it as declared).", pKey, oldName,
                                            targetName, enumInfo._fullyQualifiedName, targetName );
                    bValid = false;
                }
                const ParsedEnumeratorInfo* pCurrent = DeclarationValidatorInternal::findEnumeratorIgnoreCase( enumInfo, oldName );
                if ( pCurrent != nullptr )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMStillEnumerator", enumInfo._site, "ENUM( %# = \"%#:%#\" ) on '%#' - '%#' is still an enumerator; an old name must be one that no longer exists.",
                                            pKey, oldName, targetName, enumInfo._fullyQualifiedName, pCurrent->_name );
                    bValid = false;
                }
                for ( const string_view seen : listSeenOld )
                {
                    if ( StringUtil::equals( seen, oldName, TextCase::IgnoreCase ) )
                    {
                        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMDeclaresOld", enumInfo._site, "ENUM() on '%#' declares the old enumerator name '%#' twice (ValueAlias and Removed together count once).",
                                                enumInfo._fullyQualifiedName, oldName );
                        bValid = false;
                    }
                }
                listSeenOld.push_back( oldName );
            }
        }
        return bValid;
    }

    bool DeclarationValidator::validateEnumeratorTexts( const ParsedEnumInfo& enumInfo )
    {
        const bool bAnyText = ContainerUtil::containsIf( enumInfo._listEnumerator, []( const ParsedEnumeratorInfo& enumerator )
        { return enumerator._text.empty() == false; } );
        if ( bAnyText == false )
            return true;
        bool                bValid = true;
        vector<string_view> listSeenText{};
        for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
        {
            const bool bEndMarker = enumerator._name == enumInfo._countEnumerator;
            if ( bEndMarker && enumerator._text.empty() )
                continue;
            if ( bEndMarker || enumerator._text.empty() )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMERATORTextMissing", enumInfo._site,
                                        "'%#::%#': when one enumerator has ENUMERATOR( Text = … ), every enumerator except the end marker needs a non-empty one and the end marker has none.",
                                        enumInfo._fullyQualifiedName, enumerator._name );
                bValid = false;
                continue;
            }
            // 글은 철자 그대로 견준다(`EnumNameCache::tryParseEnumText`). 같은 글이 둘이면 되읽을 열거자가 정해지지 않는다.
            if ( VectorUtil::contains( listSeenText, string_view( enumerator._text ) ) )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORENUMERATORTextRepeated", enumInfo._site, "'%#' gives the text '%#' to two enumerators - ENUMERATOR( Text ) is one spelling per enumerator.",
                                        enumInfo._fullyQualifiedName, enumerator._text );
                bValid = false;
            }
            listSeenText.push_back( enumerator._text );
        }
        return bValid;
    }

    bool DeclarationValidator::applyDisplayMeta( ParsedPropertyInfo& prop, const CXType fieldType, const string_view site, const string_view owner )
    {
        // `Meta` 의 `Units` 는 철자 검사를 받지 않으므로 표에 없는 글자(`HP`)만 받는다 — 표에 있는 단위는 `Units = …` 로 적는다.
        for ( const auto& [key, value] : prop._listCustomMeta )
        {
            if ( key == "Units" && ReflectUnit::findUnit( value ) != nullptr )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORWritesMetaUnits", site, "'%#' writes Meta = \"Units=%#\" - a known unit is written PROPERTY( Units = %# ).", owner, value, value );
                return false;
            }
            // 커스텀 메타는 에디터 단위에만 실려 검증이 보지 못한다. 출처는 런타임 메타 키 하나로만 적는다.
            if ( key == "NameSource" )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORWritesMetaNameSource", site, "'%#' writes Meta = \"NameSource=%#\" - a name source is written PROPERTY( NameSource = %# ).", owner, value,
                                        value );
                return false;
            }
        }

        if ( prop._units.empty() == false )
        {
            if ( ReflectUnit::findUnit( prop._units ) == nullptr )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYUnitsUnknown", site, "PROPERTY( Units = %# ) on '%#' - unknown unit. Known: %#. A free-form label is written Meta = \"Units=…\".",
                                        prop._units, owner, DeclarationValidatorInternal::makeUnitList() );
                return false;
            }
            // 도로 적는 칸은 형식이 단위를 말한다(`Radians` · `EulerAngles` — 글은 도, 값은 라디안). 실수 칸에 도를 담으면 같은 각 칸이 자리마다 도이기도 라디안이기도 하다.
            if ( ReflectUnit::findUnit( prop._units )->_type == ReflectUnitType::Degree )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYUnitsDegree", site,
                                        "PROPERTY( Units = deg ) on '%#' - an angle authored in degrees is a Radians or EulerAngles property (text in degrees, value in radians).", owner );
                return false;
            }
            for ( const auto& [key, value] : prop._listCustomMeta )
            {
                if ( key == "Units" )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORGivesUnitsTwice", site, "'%#' gives Units twice (Units = %# and Meta = \"Units=%#\").", owner, prop._units, value );
                    return false;
                }
            }
            // 아는 단위는 커스텀 메타 글이 아니라 런타임 메타데이터의 열거로 싣는다(`CodeGenerator::emitPropertyMetadata`).
        }

        if ( prop._editCondition.empty() == false && DeclarationValidatorInternal::isEditConditionWellFormed( prop._editCondition ) == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYEditConditionUse", site, "PROPERTY( EditCondition = \"%#\" ) on '%#' - use name, !name, name == Value or name != Value.", prop._editCondition,
                                    owner );
            return false;
        }

        const bool bFixedArrayOfContainers = fieldType.kind == CXType_ConstantArray && prop._container._elementNested != nullptr;
        if ( bFixedArrayOfContainers )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYFixedArray", site, "PROPERTY() on '%#' is a fixed array of containers - use a container of containers (vector<array<…>>) instead.", owner );
            return false;
        }
        return true;
    }

    bool DeclarationValidator::isInterpAllowed( const ParsedPropertyInfo& prop, const TypeNameMap& typeNameMap, const string_view site, const string_view owner )
    {
        if ( prop._bInterp == SW_FALSE )
            return true;
        const BuiltinTypeTraits* pTraits             = typeNameMap.findTraits( prop._typeName );
        const bool               bAnimatableProperty = pTraits != nullptr && pTraits->hasRole( ReflectBuiltinRole::Interp ) && prop._container._bIsContainer == SW_FALSE && prop._bIsBitField == SW_FALSE;
        if ( bAnimatableProperty )
            return true;
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYInterpOnly", site,
                                "PROPERTY( Interp ) on '%#' (%#) - only a single value of a builtin with the Interp role (ReflectBuiltins.xxx: numbers, float2/3/4, quaternion, Radians) "
                                "can be animated by a value track.",
                                owner, prop._typeName );
        return false;
    }

    bool DeclarationValidator::isDurationUnitDeclared( const ParsedPropertyInfo& prop, const CXType valueType, const string_view site, const string_view owner )
    {
        if ( DeclarationValidatorInternal::isDurationValue( prop, valueType ) == false || prop.getDurationUnitNanoseconds() != 0 )
            return true;
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYDurationUnit", site,
                                "시간 길이 칸 '%#'(%#)에 시간 단위가 없다 - PROPERTY( Units = ns | us | ms | s | min | h ) 를 적는다. JSON · XML · 인스펙터가 그 단위의 수로 읽고 쓴다(지금 Units = '%#').",
                                prop._name, owner, prop._units );
        return false;
    }

    bool DeclarationValidator::isDurationNameWithoutUnit( const ParsedPropertyInfo& prop, const CXType valueType, const string_view site, const string_view owner )
    {
        if ( DeclarationValidatorInternal::isDurationValue( prop, valueType ) == false )
            return true;
        // 낱말 첫 글자가 대문자라 꼬리 비교만으로 낱말 경계가 맞는다(`_bonus` 는 걸리지 않고 `<이름>Us` 는 걸린다).
        constexpr string_view kArrUnitWord[] = { "Seconds", "Second", "Secs", "Sec", "Milliseconds", "Millis", "Ms", "Minutes", "Hours", "Microseconds", "Us", "Nanoseconds", "Ns" };
        for ( const string_view name : { string_view( prop._memberName ), string_view( prop._name ) } )
        {
            for ( const string_view unitWord : kArrUnitWord )
            {
                if ( name.size() <= unitWord.size() + 1 || StringUtil::endsWith( name, unitWord ) == false )
                    continue;
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYDurationNameUnit", site,
                                        "시간 길이 칸 이름 '%#'(%#)이 단위 낱말 '%#' 로 끝난다 - 단위는 PROPERTY( Units = %# ) 가 정하니 이름에서 떼고 데이터 키도 같이 옮긴다.", name, owner,
                                        unitWord, prop._units );
                return false;
            }
        }
        return true;
    }

    bool DeclarationValidator::isWriteTargetAllowed( const ParsedPropertyInfo& prop, const string_view site, const string_view owner )
    {
        const bool bDataPath = prop._bAssetPath == SW_TRUE && prop._assetType.empty();
        if ( prop._bWriteTarget == SW_FALSE || bDataPath )
            return true;
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYWriteTargetNotDataPath", site,
                                "PROPERTY( WriteTarget ) '%#' (%#, %#): 쓰는 자리는 DataPath 칸(값 하나 · 한 겹 시퀀스)만 된다. AssetRef<T> 는 이미 있는 에셋을 가리킨다.", prop._name, owner,
                                prop._typeName );
        return false;
    }

    bool DeclarationValidator::applyExternalKey( ParsedPropertyInfo& prop, const string_view site, const string_view owner )
    {
        if ( prop._externalKey.empty() )
            return true;
        if ( prop._name != prop._memberName )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYExternalKeyName", site, "PROPERTY( ExternalKey = \"%#\" ) on '%#' also writes Name - the external key is the reflection name, write one.",
                                    prop._externalKey, owner );
            return false;
        }
        prop._name = prop._externalKey;
        return true;
    }

    bool DeclarationValidator::isRuntimeStateAllowed( const ParsedPropertyInfo& prop, const TypeNameMap& typeNameMap, const ContainerTypeMap& containerTypeMap,
                                                      const string_view site, const string_view owner )
    {
        if ( prop._bRuntimeState == SW_FALSE || prop._bIsBitField == SW_TRUE )
            return true;
        if ( prop._container._bIsContainer == SW_TRUE )
        {
            // 컨테이너는 표(`ReflectBuiltins.xxx` CONTAINER 줄)의 State 역할 — 순서가 정해지고 원소를 제자리에서 쓰는 시퀀스만 원소 차례대로 실린다.
            const ContainerTypeRule* pRule    = containerTypeMap.findByWrapperStem( prop._container._containerType );
            const bool               bNested  = prop._container._elementNested != nullptr && prop._container._elementNested->_bIsContainer == SW_TRUE;
            const bool               bCarried = pRule != nullptr && pRule->_bState == SW_TRUE && bNested == false;
            if ( bCarried == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRuntimeStateContainer", site,
                                        "PROPERTY( RuntimeState ) on '%#' (%#) - the container has no State role in ReflectBuiltins.xxx (or nests another container); state fields carry "
                                        "a single value or an ordered sequence - take it out of RuntimeState and carry it in serializeState.",
                                        owner, prop._typeName );
                return false;
            }
        }
        const string&            leafType = prop.getLeafTypeName();
        const BuiltinTypeTraits* pTraits  = typeNameMap.findTraits( leafType );
        if ( pTraits == nullptr || pTraits->hasRole( ReflectBuiltinRole::State ) ) // 내장 타입이 아니면 열거 · 반사 구조체다 — 실행 중 판정(`StateIO::reflected`)이 맡는다
            return true;
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRuntimeStateType", site,
                                "PROPERTY( RuntimeState ) on '%#' (%#) - '%#' has no State role in ReflectBuiltins.xxx, so state serialization and the state hash cannot carry it; "
                                "use a builtin with the State role, an enum, a reflected struct or a sequence of those.",
                                owner, prop._typeName, leafType );
        return false;
    }

    bool DeclarationValidator::validateBusBodyExport( const ParsedTypeInfo& type, const bool bBusBody, const bool bExported, const bool bModuleLocal )
    {
        const bool bMissingExport = bBusBody && bExported == false;
        if ( bMissingExport == false || bModuleLocal )
            return true;
        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORDeclaresServerBus", type._site,
                                "'%#' declares '%#' (a server bus body type) but has no module export macro. "
                                "Another module's ServerBusTopic<T> calls T::StaticType(), which then fails to link. "
                                "Write the module's macro before the name: 'struct SW_KIT_API %#' (SW_GAME_API in Base, SW_KIT_SERVER_API in a server kit).",
                                type._fullyQualifiedName, annotation::kBusVersionMember, type._name );
        return false;
    }

    bool DeclarationValidator::isInsideReflectType( const CXCursor member, const utf8* pMacroName )
    {
        const CXCursor parent = clang_getCursorSemanticParent( member );
        if ( CursorReader::isReflectedRecord( parent ) )
            return true;

        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORUsedClassStruct", CursorReader::makeSourceSite( member ), "%#() is used in class/struct '%#', but it lacks REFLECT()!", pMacroName,
                                CursorReader::makeFullyQualifiedName( parent ).c_str() );
        return false;
    }
} // namespace sw
