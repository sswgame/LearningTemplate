#include "pch.h"

#include "Programs/ReflectionParser/Parse/PropertyResolver.h"

#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct PropertyResolverInternal
        {
            /** @brief 한 범위의 자식에서 이름 조각(`A::B::kX`)을 차례로 따라가 변수 선언을 찾는 상태입니다(`constantSearchVisitor`). */
            struct ConstantSearch
            {
                const vector<string_view>* _pListPart;
                size_t                     _partIndex;
                CXCursor                   _found;
                bool                       _bFound;
            };

            /** @brief @p type 의 정체가 템플릿 @p identity(`sw::AssetRef` …)면 첫 형식 인자의 정규 이름(대상), 아니면 빈 문자열입니다. */
            static string readTypedTarget( const CXType type, const string_view identity, const ParserSession& session )
            {
                if ( type.kind == CXType_Invalid || CursorReader::getTypeIdentity( type ) != identity )
                    return {};
                return session._typeNameMap.normalize( CursorReader::getTemplateArgumentSpelling( type, 0 ) );
            }

            /** @brief 시퀀스 값 형식의 원소 형식입니다(C 배열은 원소, 그 밖은 첫 템플릿 인자). */
            static CXType getSequenceElementType( const CXType valueType )
            {
                const CXType canonical = clang_getCanonicalType( valueType );
                if ( canonical.kind == CXType_ConstantArray )
                    return clang_getArrayElementType( valueType );
                return clang_Type_getTemplateArgumentAsType( valueType, 0 );
            }

            /** @brief 한 겹 시퀀스(중첩 · 키 없음)이고 집합이 아니면 true 입니다 — 핸들 · 참조 · 키를 원소로 받을 수 있는 모양입니다. */
            static bool isFlatOrderedSequence( const ParsedPropertyInfo& prop )
            {
                // 집합(`set` · `unordered_set`)은 원소의 순서 · 해시가 있어야 컴파일되는데 핸들 · 참조 · 키에는 둘 다 없다 — 생성 단계에서 막아 C++ 오류 대신 이 오류가 뜨게 한다.
                // 집합은 표에서 State 역할이 없는 시퀀스다(래퍼 형식과 컴파일 때 대조된다) — 철자("Set")로 가르지 않는다.
                const ParsedContainerNode& tree = prop._container;
                return tree._bIsContainer == SW_TRUE && tree._containerKind == ContainerKind::Sequence && tree._keyTypeName.empty() && tree._elementNested == nullptr &&
                       tree._bInPlaceElementWrite == SW_TRUE;
            }

            /** @brief 값 하나면 그 형식, 한 겹 시퀀스면 원소 형식, 그 밖의 모양이면 무효 형식입니다(핸들 · 참조 · 키를 받을 수 있는 자리). */
            static CXType getValueOrElementType( const ParsedPropertyInfo& prop, const CXType valueType )
            {
                if ( prop._container._bIsContainer == SW_FALSE )
                    return valueType;
                return isFlatOrderedSequence( prop ) ? getSequenceElementType( valueType ) : CXType{};
            }

            /**
             * @brief 한 겹 키 표(`map` · `EnumArray` — 중첩 없음)면 값 형식을, 아니면 무효 형식을 냅니다.
             * @details 카탈로그 키만 받는다. 쿠킹 대조(`DataCatalogKeyCheck`)는 `<entry>` 값을 읽지만, 핸들 · 참조 칸은 도구가 표의 값을 다시 쓰지 못한다.
             */
            static CXType getFlatKeyedValueType( const ParsedPropertyInfo& prop, const CXType valueType )
            {
                const ParsedContainerNode& tree  = prop._container;
                const bool                 bMap  = tree._bIsContainer != SW_FALSE && tree._containerKind == ContainerKind::Map;
                const bool                 bFlat = tree._elementNested == nullptr;
                if ( bMap == false || bFlat == false )
                    return CXType{};
                return clang_Type_getTemplateArgumentAsType( valueType, 1 );
            }

            /** @brief 값(또는 원소)의 형식 이름을 내장 형식 이름 @p canonical 로 바꿉니다. */
            static void normalizeTypedValue( ParsedPropertyInfo& prop, const bool bSingleValue, const string& canonical )
            {
                if ( bSingleValue )
                {
                    prop._typeName = canonical;
                    return;
                }
                prop._typeName                   = StringUtil::replace( prop._typeName, prop._container._elementTypeName, canonical );
                prop._container._elementTypeName = canonical;
            }

            static CXChildVisitResult constantSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                ConstantSearch*            pSearch  = static_cast<ConstantSearch*>( data );
                const vector<string_view>& listPart = *pSearch->_pListPart;
                if ( CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), listPart[pSearch->_partIndex] ) == false )
                    return CXChildVisit_Continue;
                const CXCursorKind kind = clang_getCursorKind( cursor );
                if ( pSearch->_partIndex + 1 == listPart.size() )
                {
                    if ( kind != CXCursor_VarDecl )
                        return CXChildVisit_Continue;
                    pSearch->_found  = cursor;
                    pSearch->_bFound = true;
                    return CXChildVisit_Break;
                }
                const bool bScope = kind == CXCursor_Namespace || kind == CXCursor_StructDecl || kind == CXCursor_ClassDecl;
                if ( bScope == false )
                    return CXChildVisit_Continue;
                // 타입은 정의 안을 본다(앞선 선언에는 자식이 없다). 네임스페이스는 블록마다 따로 열리므로 이 블록을 보고, 다른 블록은 바깥 순회가 만난다.
                const CXCursor definition = clang_getCursorDefinition( cursor );
                const CXCursor scope      = ( kind == CXCursor_Namespace || clang_Cursor_isNull( definition ) != 0 ) ? cursor : definition;
                ConstantSearch inner{ pSearch->_pListPart, pSearch->_partIndex + 1, clang_getNullCursor(), false };
                clang_visitChildren( scope, constantSearchVisitor, &inner );
                if ( inner._bFound == false )
                    return CXChildVisit_Continue;
                pSearch->_found  = inner._found;
                pSearch->_bFound = true;
                return CXChildVisit_Break;
            }

            /** @brief @p scope 의 자식에서 @p listPart 를 따라간 변수 선언을 찾습니다. 없으면 null 커서입니다. */
            static CXCursor findConstantIn( const CXCursor scope, const vector<string_view>& listPart )
            {
                ConstantSearch search{ &listPart, 0, clang_getNullCursor(), false };
                clang_visitChildren( scope, constantSearchVisitor, &search );
                return search._found;
            }

            /**
             * @brief 상수 이름(`kMaxSlotCount`, `LedgerConstant::kMaxMemoSize`)이 가리키는 변수 선언을 찾습니다. 없으면 null 커서입니다.
             * @details `MaxCount` 와 `Min` · `Max` 가 같은 규칙으로 씁니다. 이름 찾기는 C++ 를 좁게 따릅니다. 필드가 든 타입과 그 바깥 타입을 안쪽부터 보고,
             *          그다음 바깥 네임스페이스 경로를 안쪽부터 붙여 번역 단위 맨 위에서 찾습니다(네임스페이스는 여러 블록에 걸쳐 열리므로 맨 위에서 모든 블록을 봅니다).
             *          기반 클래스 · using 은 보지 않습니다.
             */
            static CXCursor findNamedConstant( const CXCursor memberCursor, const string_view name )
            {
                const vector<string_view> listPart = TypeSpelling::splitScopes( name );

                // 바깥 범위 사슬: 타입은 안쪽부터, 네임스페이스 이름은 바깥부터 모은다.
                vector<CXCursor> listRecord;
                vector<string>   listNamespace;
                CXCursor         scope = clang_getCursorSemanticParent( memberCursor );
                while ( clang_Cursor_isNull( scope ) == 0 && clang_getCursorKind( scope ) != CXCursor_TranslationUnit )
                {
                    if ( clang_getCursorKind( scope ) == CXCursor_Namespace )
                        listNamespace.insert( listNamespace.begin(), CursorReader::getCursorSpelling( scope ) );
                    else
                        listRecord.push_back( scope );
                    scope = clang_getCursorSemanticParent( scope );
                }

                CXCursor found = clang_getNullCursor();
                for ( const CXCursor record : listRecord )
                {
                    found = findConstantIn( record, listPart );
                    if ( clang_Cursor_isNull( found ) == 0 )
                        break;
                }
                const CXCursor translationUnit = clang_getTranslationUnitCursor( clang_Cursor_getTranslationUnit( memberCursor ) );
                for ( size_t depth = listNamespace.size() + 1; clang_Cursor_isNull( found ) != 0 && depth > 0; --depth )
                {
                    vector<string_view> listPath( listNamespace.begin(), listNamespace.begin() + static_cast<ptrdiff_t>( depth - 1 ) );
                    listPath.insert( listPath.end(), listPart.begin(), listPart.end() );
                    found = findConstantIn( translationUnit, listPath );
                }
                return found;
            }

            /**
             * @brief `MaxCount = 상수 이름` 의 상수를 선언에서 찾아 값을 `_maxCount` 에 넣습니다. 숫자로 적었으면(`_maxCountName` 이 비었으면) 할 일이 없습니다.
             * @details 상한의 기준을 C++ 상수 하나로 둡니다. 생성기가 그 값을 읽으므로 스키마 · 정규 문자열(스키마 해시) · `PropertyMetadata::_maxCount` 가
             *          모두 같은 수를 봅니다. 상수를 바꾸면 그 헤더를 읽는 생성물이 다시 만들어집니다(depfile). 이름 찾기는 `findNamedConstant` 입니다.
             *          찾지 못했거나 정수 상수가 아니거나 1 이상의 32 비트 값이 아니면 생성 오류입니다 — 상한을 조용히 빼면 그 필드는 스키마 없이 넘어갑니다.
             */
            [[nodiscard]] static bool resolveMaxCountName( const CXCursor memberCursor, ParsedPropertyInfo& prop, const string_view owner )
            {
                if ( prop._maxCountName.empty() )
                    return true;
                const CXCursor found = findNamedConstant( memberCursor, prop._maxCountName );
                if ( clang_Cursor_isNull( found ) != 0 )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYMaxCountConstant", CursorReader::makeSourceSite( memberCursor ),
                                            "PROPERTY() '%#': MaxCount constant '%#' is not declared in this type or an enclosing scope", owner, prop._maxCountName.c_str() );
                    return false;
                }

                constexpr float64       kMaxCountLimit = static_cast<float64>( std::numeric_limits<uint32>::max() );
                const optional<float64> value          = CursorReader::evaluateNumber( found, true );
                const bool              bWithinLimit   = value.has_value() && 1.0 <= *value && *value <= kMaxCountLimit;
                if ( bWithinLimit == false )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYMaxCountConstant2", CursorReader::makeSourceSite( memberCursor ),
                                            "PROPERTY() '%#': MaxCount constant '%#' must be an integer constant between 1 and 4294967295", owner, prop._maxCountName.c_str() );
                    return false;
                }
                prop._maxCount     = static_cast<uint32>( *value );
                prop._bHasMaxCount = SW_TRUE;
                return true;
            }

            /**
             * @brief `Min` · `Max` 글의 상수 이름 항(`kMaxLevel`, `-LedgerConstant::kMax<이름>`)을 상수의 값으로 바꾸고 숫자 경계를 채웁니다.
             * @details 필드 이름 항은 `_` 로 시작하므로(필드 이름 규칙) 그 밖의 이름이 상수입니다. 상수를 바꾸면 스키마 · 스키마 해시 · 인스펙터 범위가 함께 바뀝니다.
             *          정수나 실수 상수만 받고, 못 찾거나 숫자가 아니면 생성 오류입니다 — 경계를 조용히 빼면 범위 검사가 사라집니다.
             */
            [[nodiscard]] static bool resolveRangeConstants( const CXCursor memberCursor, ParsedPropertyInfo& prop, const string_view owner )
            {
                struct Side
                {
                    ParsedRangeExpr* _pExpr;
                    bool             _bMax;
                    string_view      _label;
                };
                const Side arrListSide[] = {
                    {&prop._minRangeExpr, false, "Min"},
                    {&prop._maxRangeExpr,  true, "Max"}
                };
                for ( const Side& side : arrListSide )
                {
                    StringBuilder<constant::buffer::kMax256> resolved;
                    bool                                     bChanged = false;
                    for ( const ParsedRangeTerm& term : ParsedRangeExpr::splitTerms( side._pExpr->_text ) )
                    {
                        if ( resolved.size() > 0 )
                            resolved.append( ", " );
                        if ( term._kind != RangeTermKind::Constant )
                        {
                            resolved.append( term._text );
                            continue;
                        }
                        const string_view name      = term._name;
                        const bool        bNegative = term._bNegate == SW_TRUE;
                        const CXCursor    found     = findNamedConstant( memberCursor, name );
                        if ( clang_Cursor_isNull( found ) != 0 )
                        {
                            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYConstantNot", CursorReader::makeSourceSite( memberCursor ),
                                                    "PROPERTY() '%#': %# constant '%#' is not declared in this type or an enclosing scope", owner, side._label, name );
                            return false;
                        }
                        const optional<float64> value = CursorReader::evaluateNumber( found, false );
                        if ( value.has_value() == false )
                        {
                            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYConstantMust", CursorReader::makeSourceSite( memberCursor ),
                                                    "PROPERTY() '%#': %# constant '%#' must be an integer or floating-point constant", owner, side._label, name );
                            return false;
                        }
                        utf8 arrNumber[constant::buffer::kMax64];
                        resolved.append( arrNumber, StringUtil::formatNumber( arrNumber, constant::buffer::kMax64, bNegative ? -*value : *value ) );
                        bChanged = true;
                    }
                    if ( bChanged == false )
                        continue;
                    side._pExpr->_text = resolved.toString();
                    float32 parsed{ 0.0f };
                    if ( StringUtil::parseFloat( resolved.view(), parsed ) == false )
                        continue;
                    if ( side._bMax )
                    {
                        prop._maxRange     = parsed;
                        prop._bHasMaxRange = SW_TRUE;
                    }
                    else
                    {
                        prop._minRange     = parsed;
                        prop._bHasMinRange = SW_TRUE;
                    }
                }
                return true;
            }

            /** @brief 컨테이너 어노테이션을 찾을 기본 템플릿 · 레코드 커서입니다. 선언이 없으면 null 커서입니다. */
            static CXCursor findContainerDeclaration( const CXType type )
            {
                const CXType canonical = clang_getCanonicalType( type );
                CXCursor     result    = CursorReader::getTypeDefinition( canonical );
                if ( clang_Cursor_isNull( result ) )
                    return result;

                const CXCursor specialized = clang_getSpecializedCursorTemplate( result );
                if ( clang_Cursor_isNull( specialized ) == 0 )
                    result = specialized;
                return result;
            }

            /**
             * @brief 타입 선언의 REFLECT_CONTAINER(Kind [, WrapperStem]) 를 조회합니다.
             * @return 어노테이션된 컨테이너 메타를 찾으면 true
             */
            [[nodiscard]] static bool tryGetReflectContainer( const CXType type, ContainerKind& outKind, string& outWrapperStem )
            {
                const CXCursor declaration = findContainerDeclaration( type );
                if ( clang_Cursor_isNull( declaration ) )
                    return false;

                const string spelling = CursorReader::findPreviousSiblingMarker( declaration, annotation::kReflectContainer );
                return spelling.empty() == false && AnnotationLookup::parseReflectContainer( spelling, outKind, outWrapperStem );
            }

            /** @brief 노드를 그 종류 · 래퍼의 컨테이너로 표시합니다. */
            static void markContainer( ParsedContainerNode& node, const ContainerKind kind, const string& wrapperStem, const ParserSession& session )
            {
                node._bIsContainer  = SW_TRUE;
                node._containerKind = kind;
                node._containerType = wrapperStem;
                // 제자리 쓰기 시퀀스인지는 래퍼 줄기의 표 역할(State)이다 — 같은 줄기의 줄은 역할이 같고, 생성 코드가 래퍼 형식과 컴파일 때 대조한다(`matchesTable`).
                const ContainerTypeRule* pRule = session._containerTypeMap.findByWrapperStem( wrapperStem );
                node._bInPlaceElementWrite     = pRule != nullptr && pRule->_bState == SW_TRUE ? SW_TRUE : SW_FALSE;
            }

            /** @brief 원소 · 값 인자 형식이 컨테이너면 그 중첩 노드, 아니면 nullptr 입니다(인자를 읽지 못한 노드는 그대로 돌려 오류가 트리에 남는다). */
            static shared_ptr<ParsedContainerNode> makeNestedContainer( const CXType argumentType, const ParserSession& session )
            {
                // 원소 · 값 형식도 사용자 별칭을 벗긴 뒤 본다 — `vector<ScoreList>` 의 원소 이름은 벗겨 쓰면서 중첩은 놓치면 이름과 트리가 어긋난다.
                shared_ptr<ParsedContainerNode> nested = makeContainerFromType( PropertyResolver::resolvePropertyAlias( argumentType, session ), session );
                if ( nested->_bIsContainer == SW_FALSE && nested->_bInvalid == SW_FALSE )
                    nested.reset();
                return nested;
            }

            /**
             * @brief 템플릿 인자 하나(원소 · 키)의 타입 이름입니다. 인자 안의 사용자 별칭을 벗깁니다(`tryResolveAliasSpelling`).
             * @details 적힌 이름만 쓰면 `vector<AccountID>` 의 원소가 모르는 이름 `AccountID` 로 등록되고, 자기 기술형 바이너리가 그 원소를 읽지 못합니다.
             *          별칭이 없는 인자는 clang 의 철자 그대로입니다.
             */
            static string resolveTemplateArgumentName( const CXType argumentType, const ParserSession& session )
            {
                string spelling;
                (void)PropertyResolver::tryResolveAliasSpelling( argumentType, session, spelling ); // 벗겼든 아니든 clang 의 철자를 쓴다
                return session._typeNameMap.normalize( spelling );
            }

            /** @brief 맵 · 시퀀스의 키 · 원소 · 중첩 노드를 clang 형식 인자로 채웁니다. 인자를 읽지 못하면 알리고 노드를 무효로 둡니다. */
            static void fillContainerArgs( ParsedContainerNode& node, const CXType type, const ParserSession& session )
            {
                // 인자는 clang 형식에서만 읽는다 — 형식 철자를 쪼개 읽던 폴백은 인자를 못 얻은 자리를 조용히 다른 길로 넘겼다.
                const uint32 requiredCount      = node._containerKind == ContainerKind::Map ? 2u : 1u;
                const int32  numClangArgs       = clang_Type_getNumTemplateArguments( type );
                CXType       arrArgumentType[2] = {};
                bool         bArgsValid         = numClangArgs >= static_cast<int32>( requiredCount );
                for ( uint32 index = 0; bArgsValid && index < requiredCount; ++index )
                {
                    arrArgumentType[index] = clang_Type_getTemplateArgumentAsType( type, index );
                    bArgsValid             = arrArgumentType[index].kind != CXType_Invalid;
                }
                if ( bArgsValid == false )
                {
                    SW_LOG_ERROR_ID( "PropertyResolver.ERRORContainerArguments", "ERROR: container type '%#' (%#) needs %# type argument(s) the parser can read - %# has %#.",
                                     CursorReader::takeString( clang_getTypeSpelling( type ) ), toString( node._containerKind ), requiredCount, node._containerType, numClangArgs );
                    node._bInvalid = SW_TRUE;
                    return;
                }

                const CXType elementType = arrArgumentType[requiredCount - 1];
                if ( node._containerKind == ContainerKind::Map )
                    node._keyTypeName = resolveTemplateArgumentName( arrArgumentType[0], session );
                node._elementTypeName = resolveTemplateArgumentName( elementType, session );
                node._elementIdentity = CursorReader::getTypeIdentity( elementType );
                node._elementNested   = makeNestedContainer( elementType, session );
            }

            /** @brief 트리 어디에도 무효 노드가 없으면 true 입니다. */
            static bool isTreeValid( const ParsedContainerNode& node )
            {
                if ( node._bInvalid == SW_TRUE )
                    return false;
                return node._elementNested == nullptr || isTreeValid( *node._elementNested );
            }

            /**
             * @brief clang 타입으로 컨테이너 트리를 만듭니다.
             * @details 타입 선언의 `REFLECT_CONTAINER` 가 이기고, 없으면 ReflectBuiltins 의 표기 규칙을 봅니다.
             */
            static shared_ptr<ParsedContainerNode> makeContainerFromType( const CXType type, const ParserSession& session )
            {
                shared_ptr<ParsedContainerNode> node = make_shared<ParsedContainerNode>();
                if ( type.kind == CXType_Invalid )
                    return node;

                // C 고정 배열(`int32 _arr[4]`)은 `std::array` 와 같은 고정 시퀀스다 — 래퍼(`ArrayWrapper`)가 둘을 같이 다룬다.
                if ( type.kind == CXType_ConstantArray )
                {
                    const CXType elementType = clang_getArrayElementType( type );
                    // 표의 `array` 줄이 래퍼를 정한다 — 로더가 그 줄이 고정 시퀀스로 있는지 시작할 때 봤다.
                    const ContainerTypeRule& fixedArray = *session._containerTypeMap.findByMatch( annotation::kFixedArrayTypeName );
                    markContainer( *node, fixedArray._kind, fixedArray._type, session );
                    node->_typeName = fixedArray._match;
                    // 원소는 템플릿 인자와 같은 길로 읽는다(별칭을 벗기고, 읽지 못한 중첩은 무효 노드로 남겨 오류가 트리에 남는다).
                    node->_elementTypeName = resolveTemplateArgumentName( elementType, session );
                    node->_elementIdentity = CursorReader::getTypeIdentity( elementType );
                    node->_elementNested   = makeNestedContainer( elementType, session );
                    return node;
                }

                const string             spelling = CursorReader::takeString( clang_getTypeSpelling( type ) );
                const ContainerTypeRule* pRule    = session._containerTypeMap.match( spelling, session._typeNameMap );

                ContainerKind kind = ContainerKind::None;
                string        wrapperStem;
                if ( tryGetReflectContainer( type, kind, wrapperStem ) )
                    markContainer( *node, kind, wrapperStem, session );
                else if ( pRule != nullptr )
                    markContainer( *node, pRule->_kind, pRule->_type, session );
                else
                    return node;

                if ( pRule != nullptr )
                    node->_typeName = pRule->_match;
                fillContainerArgs( *node, type, session );
                return node;
            }
        };
    } // namespace

    bool PropertyResolver::resolveComponentHandleProperty( ParsedPropertyInfo& prop, const CXType valueType, const ParserSession& session, const string& owner, const string& site )
    {
        const bool bHolds = CursorReader::containsTypeIdentity( valueType, typeidentity::kTypedComponentHandle ) ||
                            CursorReader::containsTypeIdentity( valueType, typeidentity::kComponentHandle );
        if ( bHolds == false )
            return true;

        const bool   bSingleValue = prop._container._bIsContainer == SW_FALSE;
        const string target       = PropertyResolverInternal::readTypedTarget( PropertyResolverInternal::getValueOrElementType( prop, valueType ), typeidentity::kTypedComponentHandle, session );
        if ( target.empty() )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYHoldsComponent", site,
                                    "PROPERTY() '%#' holds a component handle (%#) in a shape that cannot be saved. Use one TComponentHandle<T>, or a vector of "
                                    "TComponentHandle<T>. An untyped ComponentHandle, a map, a set and nested containers have no place to check the target type.",
                                    owner, prop._typeName );
            return false;
        }
        PropertyResolverInternal::normalizeTypedValue( prop, bSingleValue, "ComponentHandle" );
        prop._handleTargetTypeName = target;
        return true;
    }

    bool PropertyResolver::resolveAssetPathProperty( ParsedPropertyInfo& prop, const CXType valueType, const ParserSession& session, const string& owner, const string& site )
    {
        // 글 칸에 경로 표시를 달아 에셋을 가리키면 종류 검사도 GUID 저장도 없다 — 형식이 말하게 하고, 표시는 손으로 적지 못하게 막는다.
        if ( prop._bAssetPath == SW_TRUE || prop._assetType.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYWritesAssetPath", site,
                                    "PROPERTY() '%#' (%#) writes AssetPath or AssetType by hand. Point at an asset with AssetRef<T>, and at a file without a kind or a folder with "
                                    "DataPath - the parser marks those fields itself.",
                                    owner, prop._typeName );
            return false;
        }
        if ( CursorReader::containsTypeIdentity( valueType, typeidentity::kDataPath ) )
        {
            const CXType pathType = PropertyResolverInternal::getValueOrElementType( prop, valueType );
            const bool   bShape   = prop._container._bIsContainer == SW_FALSE || ( pathType.kind != CXType_Invalid && CursorReader::getTypeIdentity( pathType ) == typeidentity::kDataPath );
            if ( bShape == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYHoldsDataPath", site, "PROPERTY() '%#' holds a data path (%#) in a shape tools cannot rewrite. Use one DataPath, or a vector of DataPath.", owner,
                                        prop._typeName );
                return false;
            }
            prop._bAssetPath = SW_TRUE;
            return true;
        }
        if ( CursorReader::containsTypeIdentity( valueType, typeidentity::kAssetRef ) == false )
            return true;
        const bool   bSingleValue = prop._container._bIsContainer == SW_FALSE;
        const string target       = PropertyResolverInternal::readTypedTarget( PropertyResolverInternal::getValueOrElementType( prop, valueType ), typeidentity::kAssetRef, session );
        if ( target.empty() )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYHoldsAssetRef", site,
                                    "PROPERTY() '%#' holds an asset reference (%#) in a shape tools cannot rewrite. Use one AssetRef<T>, or a vector of AssetRef<T>.", owner, prop._typeName );
            return false;
        }
        PropertyResolverInternal::normalizeTypedValue( prop, bSingleValue, "AssetRef" );
        prop._assetType  = target;
        prop._bAssetPath = SW_TRUE;
        return true;
    }

    bool PropertyResolver::resolveCatalogKeyProperty( ParsedPropertyInfo& prop, const CXType valueType, const ParserSession& session, const string& owner, const string& site )
    {
        if ( CursorReader::containsTypeIdentity( valueType, typeidentity::kCatalogKey ) == false )
            return true;
        const bool   bSingleValue = prop._container._bIsContainer == SW_FALSE;
        const CXType elementType  = PropertyResolverInternal::getValueOrElementType( prop, valueType );
        const CXType keyType      = elementType.kind != CXType_Invalid ? elementType : PropertyResolverInternal::getFlatKeyedValueType( prop, valueType );
        const string target       = PropertyResolverInternal::readTypedTarget( keyType, typeidentity::kCatalogKey, session );
        if ( target.empty() )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYHoldsCatalogKey", site,
                                    "PROPERTY() '%#' holds a catalog key (%#) in a shape the cook cannot check. Use one CatalogKey<T>, or a vector, map or EnumArray of CatalogKey<T>.", owner,
                                    prop._typeName );
            return false;
        }
        PropertyResolverInternal::normalizeTypedValue( prop, bSingleValue, "CatalogKey" );
        // 표의 `<CatalogKey tag>` 는 이름공간 없는 형식 이름이다 — 항목 종류 선언의 이름(중첩이면 바깥 형식부터)을 선언에서 읽는다.
        prop._catalogKeyTag = CursorReader::makeNestedTypeName( clang_getTypeDeclaration( clang_getCanonicalType( clang_Type_getTemplateArgumentAsType( keyType, 0 ) ) ) );
        return true;
    }

    bool PropertyResolver::resolveComponentHandleParameters( ParsedFunctionInfo& method, bool bComponentOwner, const string& owner, const string& site )
    {
        for ( ParsedParameterInfo& parameter : method._listParameter )
        {
            if ( parameter._bHoldsTypedHandle == false )
                continue;
            const string& target = parameter._handleTargetTypeName;
            if ( target.empty() )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONArgumentHolds", site,
                                        "FUNCTION '%#' argument '%#' holds component handles in a container (%#). Pass one TComponentHandle<T> per argument.", owner, parameter._name,
                                        parameter._typeName );
                return false;
            }
            const bool bMemberOfComponent = bComponentOwner && method._bStatic == SW_FALSE && method._bConstructor == SW_FALSE;
            if ( bMemberOfComponent == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONArgumentTComponentHandle", site,
                                        "FUNCTION '%#' argument '%#' is a TComponentHandle<%#>. Typed handle arguments are checked against the scene of the "
                                        "called component, so only non-static member functions of a Component may take them.",
                                        owner, parameter._name, target );
                return false;
            }
            parameter._typeName = "ComponentHandle";
        }
        return true;
    }

    bool PropertyResolver::resolvePropertyConstants( const CXCursor memberCursor, ParsedPropertyInfo& prop, const string_view owner )
    {
        return PropertyResolverInternal::resolveMaxCountName( memberCursor, prop, owner ) && PropertyResolverInternal::resolveRangeConstants( memberCursor, prop, owner );
    }

    bool PropertyResolver::tryResolveAliasSpelling( const CXType type, const ParserSession& session, string& outSpelling )
    {
        const CXType resolved = resolvePropertyAlias( type, session );
        outSpelling           = CursorReader::getTypeSpelling( resolved );
        // 클래스 안 열거를 등록 이름으로 바꾼 것도 "바뀜" 이다 — 아니면 컨테이너 인자를 다시 짜지 않는다.
        const bool bChanged = clang_equalTypes( type, resolved ) == 0 || outSpelling != CursorReader::takeString( clang_getTypeSpelling( resolved ) );
        // 컨테이너의 인자만 다시 짠다. 알려진 이름(`string` 은 `basic_string<utf8>`)의 인자를 벗기면 `string<char>` 같은 모르는 이름이 된다.
        ContainerKind kind = ContainerKind::None;
        string        wrapperStem;
        const bool    bContainer    = session._containerTypeMap.match( outSpelling, session._typeNameMap ) != nullptr || PropertyResolverInternal::tryGetReflectContainer( resolved, kind, wrapperStem );
        const int32   argumentCount = clang_Type_getNumTemplateArguments( resolved );
        if ( bContainer == false || argumentCount <= 0 )
            return bChanged;

        vector<string> listArgumentSpelling;
        bool           bArgumentChanged = false;
        for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            const CXType argumentType = clang_Type_getTemplateArgumentAsType( resolved, static_cast<uint32>( argumentIndex ) );
            if ( argumentType.kind == CXType_Invalid )
                return bChanged;
            string argumentSpelling;
            if ( tryResolveAliasSpelling( argumentType, session, argumentSpelling ) )
                bArgumentChanged = true;
            listArgumentSpelling.push_back( argumentSpelling );
        }
        if ( bArgumentChanged == false )
            return bChanged;

        outSpelling = TypeSpelling::joinTemplate( string_view( outSpelling ).substr( 0, outSpelling.find( '<' ) ), listArgumentSpelling );
        return true;
    }

    CXType PropertyResolver::resolvePropertyAlias( const CXType type, const ParserSession& session )
    {
        // 별칭 사슬은 순환할 수 없어(typedef 는 앞선 형식만 가리킨다) 끝이 있다 — 깊이 상한을 두면 그 너머에서 조용히 멈췄다.
        CXType resolved = type; // 반환은 이 하나다(-Wnrvo)
        CXType current  = type;
        while ( current.kind != CXType_Invalid )
        {
            const string  spelling = CursorReader::takeString( clang_getTypeSpelling( current ) );
            ContainerKind kind     = ContainerKind::None;
            string        wrapperStem;
            const CXType  named         = current.kind == CXType_Elaborated ? clang_Type_getNamedType( current ) : current;
            const bool    bResolvedType = session._containerTypeMap.match( spelling, session._typeNameMap ) != nullptr || PropertyResolverInternal::tryGetReflectContainer( current, kind, wrapperStem ) ||
                                          session._typeNameMap.isKnown( spelling ) || named.kind != CXType_Typedef;
            if ( bResolvedType )
            {
                resolved = current;
                break;
            }
            current = clang_getTypedefDeclUnderlyingType( clang_getTypeDeclaration( named ) );
        }
        return resolved;
    }

    bool PropertyResolver::fillContainerDetails( ParsedPropertyInfo& prop, const CXType fieldType, const ParserSession& session )
    {
        prop._container = *PropertyResolverInternal::makeContainerFromType( fieldType, session );
        return PropertyResolverInternal::isTreeValid( prop._container );
    }
} // namespace sw
