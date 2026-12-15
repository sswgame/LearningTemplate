#include "pch.h"

#include "Programs/ReflectionParser/Parse/MemberCollector.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ContainerTreeBuilder.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/DeclarationValidator.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/PropertyResolver.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

#include <clang-c/Index.h>

namespace sw
{
    /**
     * @struct LayoutTypeAnalyzer
     * @brief 레이아웃 스키마용으로 필드 타입을 인코딩 종류(`LayoutValueKind`)에 맞춰 분류합니다.
     * @details 선언(clang 타입)에서 읽습니다. 다른 헤더의 열거형 · 구조체도 이 번역 단위 안에 선언이 있으므로 같은 길로 읽습니다.
     *          표 밖의 타입은 오류가 아닙니다. 그 타입의 스키마가 없을 뿐이고, 스키마가 필요한 등록 API 가 이유와 함께 멈춥니다.
     */
    struct LayoutTypeAnalyzer
    {
        static shared_ptr<ParsedLayoutType> makeIneligibleLayoutType( shared_ptr<ParsedLayoutType> type, string_view reason );

        /**
         * @brief 레이아웃 스키마가 쓰는 선언 사실(줄 · 공개 여부 · 인코딩 분류)을 채웁니다.
         * @details 비트필드는 1 비트 플래그만 받으므로(위에서 막았습니다) 정수 · bool 비트필드는 bool 로 씁니다.
         */
        static void fillLayoutSchemaFacts( CXCursor cursor, CXType fieldType, ParsedPropertyInfo& prop, const ParserSession& session );

    private:
        static constexpr ReadLimits kLayoutTypeLimits = ReadLimits::depthOnly( 4 ); ///< 컨테이너 원소로 내려가는 중첩 상한
        static bool                 isLayoutIntegerKind( CXTypeKind kind ) noexcept;
        static bool                 isLayoutPointerKind( CXTypeKind kind ) noexcept;
        /** @brief 열거형 선언에서 열거자 · `ENUM( Count, Flags )` 를 읽습니다. 다른 헤더의 열거형이면 그 헤더의 수집이 애노테이션 오류를 알립니다. */
        static shared_ptr<ParsedLayoutEnum> collectLayoutEnum( CXCursor declaration, const ParserSession& session );
        /**
         * @brief 필드(또는 원소) 타입 하나를 분류합니다. 컨테이너는 원소를 재귀로 분류합니다.
         * @param type 사용자 별칭을 벗긴 선언 타입
         */
        static shared_ptr<ParsedLayoutType> classifyLayoutType( CXType type, const ParserSession& session, uint32 depth );
    };

    shared_ptr<ParsedLayoutType> LayoutTypeAnalyzer::makeIneligibleLayoutType( shared_ptr<ParsedLayoutType> type, const string_view reason )
    {
        type->_kind   = LayoutValueKind::Ineligible;
        type->_reason = string( reason );
        return type;
    }

    bool LayoutTypeAnalyzer::isLayoutIntegerKind( const CXTypeKind kind ) noexcept
    {
        return kind == CXType_Char_S || kind == CXType_SChar || kind == CXType_Char_U || kind == CXType_UChar || kind == CXType_Short ||
               kind == CXType_UShort || kind == CXType_Int || kind == CXType_UInt || kind == CXType_Long || kind == CXType_ULong ||
               kind == CXType_LongLong || kind == CXType_ULongLong;
    }

    bool LayoutTypeAnalyzer::isLayoutPointerKind( const CXTypeKind kind ) noexcept
    {
        return kind == CXType_Pointer || kind == CXType_LValueReference || kind == CXType_RValueReference || kind == CXType_MemberPointer ||
               kind == CXType_BlockPointer || kind == CXType_ObjCObjectPointer;
    }

    shared_ptr<ParsedLayoutEnum> LayoutTypeAnalyzer::collectLayoutEnum( const CXCursor declaration, const ParserSession& session )
    {
        shared_ptr<ParsedLayoutEnum> result = make_shared<ParsedLayoutEnum>();
        result->_fullyQualifiedName         = CursorReader::makeFullyQualifiedName( declaration );
        result->_underlyingTypeName =
            session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( clang_getCanonicalType( clang_getEnumDeclIntegerType( declaration ) ) ) ) );
        CursorReader::collectEnumerators( declaration, result->_listEnumerator );

        // 칸의 열거형은 다른 헤더에 있을 수 있다 — 선언의 부모를 따라가 바로 앞 표식을 읽는다.
        const string spelling = CursorReader::findPreviousSiblingMarker( declaration, annotation::kEnum );
        if ( spelling.empty() )
            return result;
        ParsedEnumInfo annotated;
        vector<string> listUnknownToken; // 그 열거형의 헤더를 수집할 때 알립니다. 여기서 다시 알리지 않습니다
        sw::AnnotationLookup::apply( spelling, annotated, listUnknownToken );
        result->_bIsBitFlag      = annotated._bIsBitFlag;
        result->_countEnumerator = CursorReader::resolveCountEnumerator( TypeSpelling::scopeLeaf( annotated._countEnumerator ), result->_listEnumerator, annotated._bIsBitFlag != SW_FALSE );
        return result;
    }

    shared_ptr<ParsedLayoutType> LayoutTypeAnalyzer::classifyLayoutType( const CXType type, const ParserSession& session, const uint32 depth )
    {
        shared_ptr<ParsedLayoutType> result    = make_shared<ParsedLayoutType>();
        const CXType                 canonical = clang_getCanonicalType( type );
        result->_typeName                      = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( type ) ) );
        if ( kLayoutTypeLimits.allowsDepth( depth ) == false )
            return makeIneligibleLayoutType( result, "containers nested too deeply" );

        const CXTypeKind kind = canonical.kind;
        if ( kind == CXType_Bool )
        {
            result->_kind = LayoutValueKind::Bool;
            return result;
        }
        if ( isLayoutIntegerKind( kind ) )
        {
            result->_kind = LayoutValueKind::Integer;
            return result;
        }
        if ( kind == CXType_Float || kind == CXType_Double )
        {
            result->_kind = ( kind == CXType_Float ) ? LayoutValueKind::Float32 : LayoutValueKind::Float64;
            return result;
        }
        if ( kind == CXType_Enum )
        {
            result->_kind = LayoutValueKind::Enum;
            result->_enum = collectLayoutEnum( CursorReader::getTypeDefinition( canonical ), session );
            return result;
        }
        if ( kind == CXType_ConstantArray )
        {
            result->_kind    = LayoutValueKind::StaticArray;
            result->_element = classifyLayoutType( clang_getArrayElementType( canonical ), session, depth + 1 );
            return result;
        }
        if ( isLayoutPointerKind( kind ) )
            return makeIneligibleLayoutType( result, "pointer or reference" );
        if ( kind != CXType_Record )
        {
            StringBuilder<constant::buffer::kMax512> reason;
            reason.appendFormat( "type '%#' is outside the layout encoding table", result->_typeName );
            return makeIneligibleLayoutType( result, reason.view() );
        }

        // 형식의 정체는 선언의 FQN(템플릿이면 기본 템플릿)으로 가른다 — 정규 철자의 머리를 견주면 표준 라이브러리 구현(인라인 이름공간 · 기본 인자)마다 철자가 다르다.
        const string identity = CursorReader::getTypeIdentity( canonical );
        // 글은 문자 원소가 `char` 인 문자열 템플릿이다 — 넓은 문자(`wchar_t` · `char16_t`) 문자열은 인코딩 표 밖이다.
        if ( CursorReader::isTextStringType( canonical ) )
        {
            result->_kind = LayoutValueKind::String;
            return result;
        }
        if ( identity == typeidentity::kDynamicBitset )
        {
            result->_kind = LayoutValueKind::Bitset;
            return result;
        }
        // 시각은 메모리가 int64 틱 하나다 — int64 칸과 같은 정수 칸으로 싣는다. 원소 자리(`vector<UnixMilliseconds>`)는 별칭 이름이 없어 정체로 가른다.
        if ( identity == typeidentity::kTimePoint )
        {
            result->_kind = LayoutValueKind::Integer;
            return result;
        }
        // 남은 시간은 메모리가 float32 초 하나라(`Countdown.h` 의 static_assert) 칸 자리의 float32 칸으로 싣는다. 경계는 초로 적고, 음수 늦음을 실을 칸은 Min 을 적지 않는다.
        if ( identity == typeidentity::kCountdown )
        {
            result->_kind = LayoutValueKind::Float32;
            return result;
        }
        // 시간 길이는 메모리가 int64 나노초 하나라 정수 칸으로 싣는다(`getLayoutScalarType< Duration >` 이 Int64). 숫자 경계는 `PROPERTY( Units = … )` 의 단위로 적혀 생성기가 나노초로 바꾼다.
        if ( identity == typeidentity::kDuration )
        {
            result->_kind      = LayoutValueKind::Integer;
            result->_bDuration = SW_TRUE;
            return result;
        }
        // 성분 규칙은 `ReflectBuiltins.xxx` 의 Layout 칸이 정본이다 — 핸들처럼 모양이 같아도 뜻이 다른 타입은 Layout 이 none 이라 섞이지 않는다.
        // `int2` 는 `packed` 줄이지만 메모리는 int32 둘이라(Layout i32) 압축 타입 판정보다 먼저 잡혀 정수 칸 둘로 실린다(언리얼 `FIntPoint` 복제와 같은 꼴).
        if ( const BuiltinTypeTraits* pTraits = session._typeNameMap.findTraits( result->_typeName ) )
        {
            const bool bMath = pTraits->_layout == ReflectBuiltinLayout::Float32 || pTraits->_layout == ReflectBuiltinLayout::Int32;
            if ( bMath )
            {
                result->_kind           = LayoutValueKind::Math;
                result->_listMathMember = pTraits->_listMember;
                result->_bIntegerMath   = pTraits->_layout == ReflectBuiltinLayout::Int32 ? SW_TRUE : SW_FALSE;
                return result;
            }
            // 각은 메모리가 라디안 float32 하나다 — 압축 타입 표시보다 먼저 float32 칸으로 분류한다(경계 변환은 `LayoutSchemaValueEmitterInternal::emitProperty`).
            if ( pTraits->_layout == ReflectBuiltinLayout::Angle )
            {
                result->_kind   = LayoutValueKind::Float32;
                result->_bAngle = SW_TRUE;
                return result;
            }
        }
        // 압축 타입은 인코딩 표 밖이다. 적격이 아닌 것으로 조용히 넘기지 않도록 표시를 달아 스키마 생성기가 오류로 멈추게 한다.
        if ( session._typeNameMap.isPacked( result->_typeName ) )
        {
            result->_bPacked = SW_TRUE;
            StringBuilder<constant::buffer::kMax512> reason;
            reason.appendFormat( "packed type '%#' has no layout encoding", result->_typeName );
            return makeIneligibleLayoutType( result, reason.view() );
        }
        // `sw::vector` 는 std 구성(`SW_ENABLE_STL_CONTAINER`)에서 std::vector 의 별칭이라 정규 형식이 `std::vector` 다. 표에 둘 다 있다.
        const bool bVector = CursorReader::isAnyIdentity( identity, typeidentity::kArrVectorTemplate );
        const bool bArray  = CursorReader::isAnyIdentity( identity, typeidentity::kArrArrayTemplate );
        if ( bVector || bArray )
        {
            result->_kind    = bVector ? LayoutValueKind::Vector : LayoutValueKind::StaticArray;
            result->_element = classifyLayoutType( clang_Type_getTemplateArgumentAsType( canonical, 0 ), session, depth + 1 );
            return result;
        }
        // `EnumArray<E, T>` 의 본문은 `T[열거자 수]` 와 같다(개수 없이 원소 N 개). 스키마 해시는 칸 철자를 섞어 C 배열과 다르다. 원소는 두 번째 인자다.
        if ( identity == typeidentity::kEnumArray )
        {
            result->_kind    = LayoutValueKind::StaticArray;
            result->_element = classifyLayoutType( clang_Type_getTemplateArgumentAsType( canonical, 1 ), session, depth + 1 );
            return result;
        }
        const CXCursor declaration = clang_getTypeDeclaration( canonical );
        if ( CursorReader::isReflectedRecord( declaration ) )
        {
            result->_kind               = LayoutValueKind::Reflect;
            result->_fullyQualifiedName = CursorReader::makeFullyQualifiedName( declaration );
            return result;
        }
        StringBuilder<constant::buffer::kMax512> reason;
        reason.appendFormat( "type '%#' is outside the layout encoding table", result->_typeName );
        return makeIneligibleLayoutType( result, reason.view() );
    }

    void LayoutTypeAnalyzer::fillLayoutSchemaFacts( const CXCursor cursor, const CXType fieldType, ParsedPropertyInfo& prop, const ParserSession& session )
    {
        uint32 line = 0;
        clang_getExpansionLocation( clang_getCursorLocation( cursor ), nullptr, &line, nullptr, nullptr );
        prop._line       = line;
        prop._bPublic    = clang_getCXXAccessSpecifier( cursor ) == CX_CXXPublic ? SW_TRUE : SW_FALSE;
        prop._layoutType = classifyLayoutType( fieldType, session, 0 );
        if ( prop._bIsBitField == SW_FALSE )
            return;
        const LayoutValueKind kind = prop._layoutType->_kind;
        if ( kind == LayoutValueKind::Bool || kind == LayoutValueKind::Integer )
            prop._layoutType->_kind = LayoutValueKind::Bool;
        else
            prop._layoutType = makeIneligibleLayoutType( prop._layoutType, "bit field of a non-integer type" );
    }
} // namespace sw

namespace sw
{
    MemberCollector::MemberCollector( ParsedTypeInfo& type, const ParserSession& session )
        : _pType{ &type }
        , _pSession{ &session }
        , _listMethodSignature{}
        , _listField{}
        , _baseCount{ 0 }
        , _bSkipConstructors{ SW_FALSE }
        , _bBodyFound{ SW_FALSE }
        , _bHasError{ SW_FALSE }
        , _bBusBody{ SW_FALSE }
        , _bExported{ SW_FALSE }
        , _reserved{ 0 }
    {
        if ( type._bAbstract == SW_TRUE || type._bStatic == SW_TRUE )
            _bSkipConstructors = SW_TRUE;
    }

    namespace
    {
        struct MemberCollectorInternal
        {
            /** @brief 메서드 · 생성자에 붙은 애노테이션 셋을 한 번의 자식 순회로 봅니다. */
            struct MethodAnnotation
            {
                string                 _functionSpelling; ///< FUNCTION(...) 철자. 없으면 비어 있다
                string                 _propertySpelling; ///< PROPERTY(...) 철자. 값 참조를 돌려주는 메서드면 접근자 프로퍼티다
                uint8                  _bBody    : 1;     ///< REFLECT_BODY
                [[maybe_unused]] uint8 _reserved : 7;

                MethodAnnotation()
                    : _functionSpelling{}
                    , _propertySpelling{}
                    , _bBody{ SW_FALSE }
                    , _reserved{ 0 }
                {
                }
            };

            struct ComponentSearch
            {
                const vector<string>* _pListBaseType;
                bool                  _bDerives;
            };

            /** @brief `char` 글 뷰(`string_view`)인지 봅니다. const · 참조는 벗겨 본다. */
            static bool isTextViewType( const CXType type )
            {
                const CXType canonical = clang_getCanonicalType( clang_getNonReferenceType( type ) );
                if ( CursorReader::getTypeIdentity( canonical ) != typeidentity::kStringView )
                    return false;
                const CXTypeKind characterKind = clang_getCanonicalType( clang_Type_getTemplateArgumentAsType( canonical, 0 ) ).kind;
                return characterKind == CXType_Char_S || characterKind == CXType_Char_U;
            }

            /**
             * @brief 반환 형식 @p type 이 `expected` 면 그 꼴을 @p method 에 적습니다. `optional<T>`(오류 형식 `Absent`)는 T 의 정규 이름, 그 밖은 `_bReturnsExpected` 다.
             * @details T 는 적힌 철자(`optional<float32>`)의 인자를 먼저 쓴다. 정규 형식의 인자는 별칭이 벗겨진 철자(`float`)라 다른 별칭을 거쳐 적었을 때만 쓴다.
             */
            static void classifyExpectedReturn( const CXType type, ParsedFunctionInfo& method, const ParserSession& session )
            {
                const CXType canonical = clang_getCanonicalType( clang_getNonReferenceType( type ) );
                if ( CursorReader::getTypeIdentity( canonical ) != typeidentity::kExpected )
                    return;
                const CXType valueType = clang_Type_getTemplateArgumentAsType( canonical, 0 );
                if ( CursorReader::getTypeIdentity( clang_Type_getTemplateArgumentAsType( canonical, 1 ) ) != typeidentity::kAbsent )
                {
                    method._bReturnsExpected     = SW_TRUE;
                    method._bReturnsExpectedVoid = clang_getCanonicalType( valueType ).kind == CXType_Void ? SW_TRUE : SW_FALSE;
                    return;
                }
                const string_view written    = method._returnTypeName;
                const size_t      openAngle  = written.find( '<' );
                const size_t      closeAngle = written.rfind( '>' );
                const bool        bHasAngles = openAngle != string_view::npos && closeAngle != string_view::npos;
                if ( bHasAngles && TypeSpelling::scopeLeaf( StringUtil::trim( written.substr( 0, openAngle ) ) ) == "optional" )
                    method._optionalValueTypeName = session._typeNameMap.normalize( string( written.substr( openAngle + 1, closeAngle - openAngle - 1 ) ) );
                else
                    method._optionalValueTypeName = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( valueType ) ) );
            }

            /**
             * @brief 인자 이름 · 정규 타입 · 기본 인자를 채웁니다.
             * @details 반사 인자로 만들 수 없는 형식(`typeidentity::kArrNonArgumentType`)은 기본값이 있으면 목록에서 빼고, 호출기는 그 자리를 비워 C++ 기본값이 들어가게 한다.
             *          그래서 빠진 인자 뒤에는 반사 인자가 올 수 없다(자리가 밀린다).
             * @return 기본값 없는 비반사 인자이거나 빠진 인자 뒤에 반사 인자가 있으면 알리고 false
             */
            [[nodiscard]] static bool fillParameters( const CXCursor cursor, ParsedFunctionInfo& method, const ParserSession& session, const string& owner )
            {
                string      droppedName;
                const int32 numArgs = clang_Cursor_getNumArguments( cursor );
                for ( int32 argumentIndex = 0; argumentIndex < numArgs; ++argumentIndex )
                {
                    const CXCursor      argumentCursor = clang_Cursor_getArgument( cursor, static_cast<uint32>( argumentIndex ) );
                    ParsedParameterInfo parameter;
                    parameter._name         = CursorReader::getCursorSpelling( argumentCursor );
                    parameter._typeName     = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( clang_getCursorType( argumentCursor ) ) ) );
                    parameter._defaultValue = CursorReader::readDefaultArgument( argumentCursor );
                    parameter._bTextView    = isTextViewType( clang_getCursorType( argumentCursor ) );
                    const CXType valueType  = clang_getNonReferenceType( clang_getCursorType( argumentCursor ) );
                    if ( CursorReader::isAnyIdentity( CursorReader::getTypeIdentity( valueType ), typeidentity::kArrNonArgumentType ) )
                    {
                        if ( parameter._defaultValue.empty() )
                        {
                            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONArgumentNotReflectable", CursorReader::makeSourceSite( cursor ),
                                                    "FUNCTION '%#' argument '%#' is a callable (%#) that text or network values cannot build. Give it a default value so reflected calls leave it out, or drop FUNCTION().",
                                                    owner, parameter._name, parameter._typeName );
                            return false;
                        }
                        droppedName = parameter._name;
                        continue;
                    }
                    if ( droppedName.empty() == false )
                    {
                        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONArgumentAfterOmitted", CursorReader::makeSourceSite( cursor ),
                                                "FUNCTION '%#' argument '%#' follows '%#', which reflected calls leave out. Move the left-out argument last.", owner, parameter._name,
                                                droppedName );
                        return false;
                    }
                    // 타입 핸들 인자는 썽크가 지역 변수로 만들 정규 철자를 함께 적는다(`resolveComponentHandleParameters`). const · 참조는 뗀다.
                    string canonical = CursorReader::takeString( clang_getTypeSpelling( clang_getCanonicalType( clang_getNonReferenceType( clang_getCursorType( argumentCursor ) ) ) ) );
                    if ( StringUtil::startsWith( canonical, "const " ) )
                        canonical.erase( 0, 6 );
                    parameter._canonicalTypeName = std::move( canonical );
                    // 기본 인자는 여기서 값으로 평가한다 — 런타임이 C++ 식 글을 짐작해 읽으면 `makeDefault()` 가 기본 생성이 된다.
                    if ( parameter._defaultValue.empty() == false )
                    {
                        optional<string> value = CursorReader::evaluateDefaultArgument( argumentCursor, parameter._canonicalTypeName );
                        if ( value.has_value() == false )
                        {
                            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONDefaultNotValue", CursorReader::makeSourceSite( cursor ),
                                                    "FUNCTION '%#' 의 인자 '%#' 기본값 '%#' 을 값으로 평가할 수 없다 - 수 · 열거자 · 상수 이름 · 글 리터럴 하나, 또는 인자 형식의 {} · T{} · T() 만 받는다. "
                                                    "함수 호출 · 다른 형식의 생성이 필요하면 기본 인자를 빼고 호출 쪽에서 값을 넘긴다.",
                                                    owner, parameter._name, parameter._defaultValue );
                            return false;
                        }
                        parameter._defaultArgument = std::move( *value );
                    }
                    // 타입 핸들은 형식의 정체로 가른다 — 한 값이면 대상 `T` 를 읽고, 컨테이너 안에 들었으면 `_bHoldsTypedHandle` 만 켜 두어 오류가 된다.
                    parameter._bHoldsTypedHandle = CursorReader::containsTypeIdentity( valueType, typeidentity::kTypedComponentHandle );
                    if ( CursorReader::getTypeIdentity( valueType ) == typeidentity::kTypedComponentHandle )
                        parameter._handleTargetTypeName = session._typeNameMap.normalize( CursorReader::getTemplateArgumentSpelling( valueType, 0 ) );
                    method._listParameter.push_back( std::move( parameter ) );
                }
                return true;
            }

            /** @brief 필드 타입이 리플렉션 이벤트(멀티캐스트 델리게이트)인지 봅니다. */
            static bool isEventType( const CXType fieldType )
            {
                return CursorReader::getTypeIdentity( fieldType ) == typeidentity::kMulticastDelegate;
            }

            /**
             * @brief 이벤트 필드 타입의 함수 타입(`void( int32, const string& )`)을 적힌 꼴로 찾습니다.
             * @details 정규 타입에서 꺼내면 인자 타입이 펼쳐진 철자(`sw::basic_string<char>`)라 정규 이름(`string`)이 되지 않는다. 별칭
             *          (`using ScoreEvent = …`)은 벗겨 적힌 템플릿 인자를 읽고, 그래도 못 찾으면 정규 타입으로 물러선다.
             */
            static CXType findEventFunctionType( const CXType fieldType )
            {
                CXType current = fieldType;
                for ( int32 depth = 0; depth < 8; ++depth )
                {
                    const CXType named = ( current.kind == CXType_Elaborated ) ? clang_Type_getNamedType( current ) : current;
                    if ( named.kind == CXType_Typedef )
                    {
                        current = clang_getTypedefDeclUnderlyingType( clang_getTypeDeclaration( named ) );
                        continue;
                    }
                    const CXType written = clang_Type_getTemplateArgumentAsType( named, 0 );
                    if ( written.kind == CXType_FunctionProto )
                        return written;
                    break;
                }
                // 정규 타입은 닫기 래퍼(`SubscriptionSourceOf<MulticastDelegateImpl<F>>`)라 함수 타입은 한 겹 안쪽 인자다.
                CXType canonical = clang_getCanonicalType( fieldType );
                for ( int32 depth = 0; depth < 2; ++depth )
                {
                    canonical = clang_Type_getTemplateArgumentAsType( canonical, 0 );
                    if ( canonical.kind == CXType_FunctionProto )
                        break;
                }
                return canonical;
            }

            static CXChildVisitResult methodAnnotationVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                const CXCursorKind kind = clang_getCursorKind( cursor );
                if ( kind != CXCursor_AnnotateAttr && kind != CXCursor_UnexposedAttr )
                    return CXChildVisit_Continue;

                MethodAnnotation* pAnnotation = static_cast<MethodAnnotation*>( data );
                const CXString    cxSpelling  = clang_getCursorSpelling( cursor );
                const utf8*       pText       = clang_getCString( cxSpelling );
                if ( pText != nullptr )
                {
                    const string_view spelling( pText );
                    if ( spelling == annotation::kReflectBodyAnnotation )
                        pAnnotation->_bBody = SW_TRUE;
                    if ( pAnnotation->_functionSpelling.empty() && StringUtil::startsWith( spelling, annotation::kFunctionPrefix ) )
                        pAnnotation->_functionSpelling = pText;
                    if ( pAnnotation->_propertySpelling.empty() && StringUtil::startsWith( spelling, annotation::kPropertyPrefix ) )
                        pAnnotation->_propertySpelling = pText;
                }
                clang_disposeString( cxSpelling );
                return CXChildVisit_Continue;
            }

            /** @brief 기반 목록(`ComponentSearch::_pListBaseType`)의 파생인지 베이스 체인을 검사합니다. */
            static CXChildVisitResult componentBaseVisitor( CXCursor cursor, CXCursor, CXClientData clientData )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXBaseSpecifier )
                    return CXChildVisit_Continue;

                ComponentSearch* pSearch  = static_cast<ComponentSearch*>( clientData );
                const CXCursor   baseDecl = CursorReader::getBaseClassDeclaration( cursor );
                if ( clang_Cursor_isNull( baseDecl ) != 0 || MemberCollector::isDerivedFromAny( baseDecl, *pSearch->_pListBaseType ) == false )
                    return CXChildVisit_Continue;

                pSearch->_bDerives = true;
                return CXChildVisit_Break;
            }
        };
    } // namespace

    void MemberCollector::collect( const CXCursor recordCursor )
    {
        // 서브시스템은 컬렉션이 만든다 — 생성자 인자(빌린 참조 · 앞 선언만 된 형식)는 반사 값이 아니고, 반사로 만들 길도 없다(`ReflectedDevEntrySubsystem` 은 이름으로 찾는다)
        if ( isDerivedFromAny( recordCursor, _pSession->_config._listSubsystemBaseType ) )
            _bSkipConstructors = SW_TRUE;
        clang_visitChildren( recordCursor, memberCollectVisitor, this );
    }

    MemberCollector::StateDeclaration MemberCollector::recordField( const CXCursor cursor )
    {
        CollectedField field;
        field._name           = CursorReader::getCursorSpelling( cursor );
        field._type           = clang_getCursorType( cursor );
        field._bUnusedBits    = clang_Cursor_isBitField( cursor ) != 0 && CursorReader::hasUnusedAttribute( cursor );
        const string spelling = CursorReader::findAnnotateAttribute( cursor, annotation::kPropertyPrefix );
        if ( spelling.empty() == false )
        {
            // 인자가 `Transient` · `CustomState` 하나뿐이면 칸 없는 상태 선언이다(`annotation::kTransientKey`).
            const string_view arguments = StringUtil::trim( AnnotationLookup::annotationArgumentText( spelling, annotation::kPropertyPrefix ) );
            field._declaration          = StateDeclaration::Property;
            if ( arguments == annotation::kTransientKey )
                field._declaration = StateDeclaration::Transient;
            else if ( arguments == annotation::kCustomStateKey )
                field._declaration = StateDeclaration::Custom;
        }
        const StateDeclaration declaration = field._declaration;
        _listField.push_back( std::move( field ) );
        return declaration;
    }

    CXChildVisitResult MemberCollector::memberCollectVisitor( CXCursor cursor, CXCursor, CXClientData data )
    {
        MemberCollector&   collector = *static_cast<MemberCollector*>( data );
        const CXCursorKind kind      = clang_getCursorKind( cursor );
        const bool         bFunction = kind == CXCursor_CXXMethod || kind == CXCursor_Constructor || kind == CXCursor_FunctionTemplate ||
                               kind == CXCursor_FunctionDecl || kind == CXCursor_Destructor;
        const bool bExportAttribute = kind == CXCursor_DLLExport || kind == CXCursor_DLLImport || kind == CXCursor_VisibilityAttr;
        const bool bBusVersion      = kind == CXCursor_VarDecl && CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kBusVersionMember );
        if ( kind == CXCursor_CXXBaseSpecifier )
        {
            collector.collectBase( cursor );
        }
        else if ( kind == CXCursor_FieldDecl )
        {
            if ( collector.recordField( cursor ) == StateDeclaration::Property )
                collector.collectField( cursor );
        }
        else if ( bFunction )
        {
            collector.collectFunctionMember( cursor, kind );
        }
        else if ( bBusVersion )
        {
            collector._bBusBody = SW_TRUE;
        }
        else if ( bExportAttribute )
        {
            collector._bExported = SW_TRUE;
        }
        return CXChildVisit_Continue;
    }

    void MemberCollector::collectBase( const CXCursor cursor )
    {
        const CXCursor baseDecl = CursorReader::getBaseClassDeclaration( cursor );
        const string   baseFQN  = ( clang_Cursor_isNull( baseDecl ) == 0 ) ? CursorReader::makeFullyQualifiedName( baseDecl ) : string{};

        ++_baseCount;
        _pType->_baseCount      = _baseCount;
        const bool bVirtualBase = clang_isVirtualBase( cursor ) != 0;
        if ( _baseCount == 1 && bVirtualBase == false )
        {
            _pType->_parentFQN        = baseFQN;
            _pType->_bParentReflected = CursorReader::isReflectedRecord( baseDecl ) ? SW_TRUE : SW_FALSE;
            return;
        }

        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORREFLECTTypeBase", CursorReader::makeSourceSite( cursor ),
                                "REFLECT type '%#' has %# base '%#'. A REFLECT type takes at most one non-virtual base: castTo "
                                "reinterpret_casts along the reflected parent chain, so any other base gets the wrong address. "
                                "Compose the extra behaviour as a component or member instead.",
                                _pType->_fullyQualifiedName, bVirtualBase ? "a virtual" : "a second", baseFQN );
        _bHasError = SW_TRUE;
    }

    void MemberCollector::collectEvent( const CXCursor cursor, const string& spelling, const CXType fieldType )
    {
        const ParserSession& session = *_pSession;
        ParsedEventInfo      event;
        event._memberName             = CursorReader::getCursorSpelling( cursor );
        event._annotation._memberName = event._memberName;
        event._annotation._name       = event._memberName;
        event._annotation._typeName   = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( fieldType ) ) );
        const string owner            = CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, event._memberName );
        if ( AnnotationLookup::applyAnnotation( spelling, event._annotation, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        for ( const string& token : AnnotationLookup::splitAnnotationArgs( AnnotationLookup::annotationArgumentText( spelling, annotation::kPropertyPrefix ) ) )
        {
            // 키 철자가 곧 필드 표의 줄 이름이다. 모르는 키는 위의 적용이 이미 알렸다.
            const size_t      equalsPosition = token.find( '=' );
            const string_view key            = equalsPosition == string::npos ? string_view( token ) : StringUtil::trim( string_view( token ).substr( 0, equalsPosition ) );
            if ( getAnnotationScope<ParsedPropertyInfo>().findField( key ) != nullptr && AnnotationLookup::canAcceptOnEvent( key ) == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYEventEvent", CursorReader::makeSourceSite( cursor ),
                                        "PROPERTY() on event '%#' has '%#'. An event (multicast delegate) takes display metadata only (%#).", owner, token,
                                        AnnotationLookup::makeEventFieldList() );
                _bHasError = SW_TRUE;
                return;
            }
        }

        // 함수 타입은 MulticastDelegate 의 첫 템플릿 인자다. 반환은 void 만 받는다 — broadcast 는 반환값을 모으지 않는다.
        const CXType functionType = MemberCollectorInternal::findEventFunctionType( fieldType );
        const CXType resultType   = clang_getResultType( functionType );
        if ( functionType.kind != CXType_FunctionProto || resultType.kind != CXType_Void )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERROREventMustMulticastDelegate", CursorReader::makeSourceSite( cursor ),
                                    "event '%#' must be MulticastDelegate<void( ... )> - broadcast does not collect return values.", owner );
            _bHasError = SW_TRUE;
            return;
        }
        const vector<string> listName      = CursorReader::readEventParameterNames( cursor );
        const int32          argumentCount = clang_getNumArgTypes( functionType );
        for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            ParsedParameterInfo parameter;
            parameter._typeName = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( clang_getArgType( functionType, static_cast<uint32>( argumentIndex ) ) ) ) );
            if ( static_cast<size_t>( argumentIndex ) < listName.size() )
                parameter._name = listName[static_cast<size_t>( argumentIndex )];
            event._listParameter.push_back( std::move( parameter ) );
        }
        _pType->_listEvent.push_back( std::move( event ) );
    }

    void MemberCollector::collectField( const CXCursor cursor )
    {
        // 멤버 앞의 속성은 선언에 붙어 AST 에 남는다(형식 앞 매크로만 표식 선언이다) — 자식 속성만 본다.
        const string spelling = CursorReader::findAnnotateAttribute( cursor, annotation::kPropertyPrefix );
        if ( spelling.empty() )
            return;

        if ( MemberCollectorInternal::isEventType( clang_getCursorType( cursor ) ) )
        {
            collectEvent( cursor, spelling, clang_getCursorType( cursor ) );
            return;
        }

        const ParserSession& session   = *_pSession;
        const CXType         fieldType = ContainerTreeBuilder::resolvePropertyAlias( clang_getCursorType( cursor ), session ); // 사용자 별칭은 벗긴다
        ParsedPropertyInfo   prop;
        prop._memberName = CursorReader::getCursorSpelling( cursor );
        prop._name       = prop._memberName;
        // 칸 이름이 매크로로 바뀌면(Windows CRT 의 `_stat` → `_stat64i32`) 리플렉션 이름 · 데이터 속성 이름이 소스와 조용히 어긋난다.
        // 선언의 소스 토큰에 그 이름이 없으면 매크로가 만든 이름이다 — 칸 이름을 바꾸게 멈춘다.
        if ( CursorReader::isSpelledInSource( cursor, prop._memberName ) == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRenamedMacro", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY() '%#' in '%#' is renamed by a macro (the source spells another name) - rename the field", prop._memberName.c_str(),
                                    CursorReader::makeFullyQualifiedName( clang_getCursorSemanticParent( cursor ) ).c_str() );
            _bHasError = SW_TRUE;
            return;
        }
        // 템플릿 인자 안의 별칭까지 벗긴 이름이다. 별칭이 없으면 `fieldType` 의 표기 그대로다.
        string resolvedSpelling;
        (void)ContainerTreeBuilder::tryResolveAliasSpelling( clang_getCursorType( cursor ), session, resolvedSpelling ); // 벗겼든 아니든 표기를 쓴다
        prop._typeName = session._typeNameMap.normalize( resolvedSpelling );
        if ( clang_Cursor_isBitField( cursor ) != 0 )
        {
            const int32 bitWidth = clang_getFieldDeclBitWidth( cursor );
            if ( bitWidth != 1 )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYBitfieldBit", CursorReader::makeSourceSite( cursor ),
                                        "PROPERTY() bitfield '%#' in '%#' has bit width %#. Only 1-bit bitfield boolean flags (e.g. uint8 _flag : 1;) are supported in reflection!",
                                        prop._name.c_str(), CursorReader::makeFullyQualifiedName( clang_getCursorSemanticParent( cursor ) ).c_str(), bitWidth );
                _bHasError = SW_TRUE;
                return;
            }

            // 자리는 측정하지 않는다 — 런타임이 그 구성의 레이아웃에서 찾는다(`PropertyInfo::resolveBitField`).
            prop._bIsBitField = SW_TRUE;
        }

        const string owner = CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, prop._memberName );
        if ( AnnotationLookup::applyAnnotation( spelling, prop, owner, CursorReader::makeSourceSite( cursor ) ) == false || PropertyResolver::resolvePropertyConstants( cursor, prop, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        // 이름 · 경로 칸의 C++ 문자열 기본값 — 데이터가 그 칸을 안 적으면 맞지 않는 이름이 조용히 쓰인다(판정은 `validatePropertyFlags`). 테스트 형식은 기본값 자체를 시험하므로 보지 않는다.
        CXFile declarationFile = nullptr;
        clang_getExpansionLocation( clang_getCursorLocation( cursor ), &declarationFile, nullptr, nullptr, nullptr );
        const bool bNameCheckSkipped  = declarationFile != nullptr && session._config.isNameFieldCheckSkipped( CursorReader::takeString( clang_getFileName( declarationFile ) ) );
        const bool bHasLiteralDefault = bNameCheckSkipped == false && CursorReader::hasStringLiteralDefault( cursor, prop._memberName );
        if ( bHasLiteralDefault && CursorReader::isNameFieldType( clang_getCursorType( cursor ) ) )
            prop._bHasNameLiteralDefault = SW_TRUE;
        if ( ContainerTreeBuilder::fillContainerDetails( prop, fieldType, session ) == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYContainerType", CursorReader::makeSourceSite( cursor ), "PROPERTY() '%#' - its container type could not be read (see above).", owner );
            _bHasError = SW_TRUE;
            return;
        }
        if ( resolveAndValidateProperty( prop, fieldType, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        LayoutTypeAnalyzer::fillLayoutSchemaFacts( cursor, fieldType, prop, session );
        _pType->_listProperty.push_back( std::move( prop ) );
    }

    void MemberCollector::collectAccessorProperty( const CXCursor cursor, const string& spelling )
    {
        const ParserSession& session = *_pSession;
        ParsedPropertyInfo   prop;
        prop._memberName   = CursorReader::getCursorSpelling( cursor );
        prop._name         = prop._memberName;
        prop._bIsAccessor  = SW_TRUE;
        const string owner = CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, prop._memberName );

        const CXType resultType = clang_getCursorResultType( cursor );
        const CXType valueType  = clang_getPointeeType( resultType );
        const bool   bShapeOk   = clang_CXXMethod_isStatic( cursor ) == 0 && clang_Cursor_getNumArguments( cursor ) == 0 &&
                              resultType.kind == CXType_LValueReference && clang_isConstQualifiedType( valueType ) == 0;
        if ( bShapeOk == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYMethodNeeds", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY() on method '%#' needs a non-static method with no parameters that returns a non-const "
                                    "lvalue reference (T&) to the value. Put PROPERTY() on a field instead if the value lives in the object.",
                                    owner );
            _bHasError = SW_TRUE;
            return;
        }
        // 위에서 const 가 아님을 확인했으므로 철자에 한정자가 붙지 않는다. `clang_getUnqualifiedType` 은 libclang 16 부터라 리눅스 CI 의
        // libclang 에는 없다 — 쓰지 말 것.
        prop._typeName = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( valueType ) ) );

        if ( AnnotationLookup::applyAnnotation( spelling, prop, owner, CursorReader::makeSourceSite( cursor ) ) == false || PropertyResolver::resolvePropertyConstants( cursor, prop, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( ContainerTreeBuilder::fillContainerDetails( prop, valueType, session ) == false || prop._bIsContainer == SW_TRUE )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYMethodReturns", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY() on method '%#' returns a container. Accessor properties support single values only.", owner );
            _bHasError = SW_TRUE;
            return;
        }
        if ( resolveAndValidateProperty( prop, valueType, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        // 값이 객체 밖에 있어 레이아웃 스키마가 필드처럼 읽고 쓸 수 없습니다.
        prop._layoutType = LayoutTypeAnalyzer::makeIneligibleLayoutType( make_shared<ParsedLayoutType>(), "accessor property (the value lives outside the object)" );
        _pType->_listProperty.push_back( std::move( prop ) );
    }

    bool MemberCollector::resolveAndValidateProperty( ParsedPropertyInfo& prop, const CXType valueType, const string& owner ) const
    {
        const ParserSession& session = *_pSession;
        return DeclarationValidator::applyExternalKey( prop, _pType->_site, owner ) && PropertyResolver::resolveComponentHandleProperty( prop, valueType, session, owner, _pType->_site ) &&
               PropertyResolver::resolveAssetPathProperty( prop, valueType, session, owner, _pType->_site ) && DeclarationValidator::isWriteTargetAllowed( prop, _pType->_site, owner ) &&
               PropertyResolver::resolveCatalogKeyProperty( prop, valueType, session, owner, _pType->_site ) && DeclarationValidator::isInterpAllowed( prop, session._typeNameMap, _pType->_site, owner ) &&
               DeclarationValidator::isRuntimeStateAllowed( prop, session._typeNameMap, session._containerTypeMap, _pType->_site, owner ) &&
               DeclarationValidator::applyDisplayMeta( prop, valueType, _pType->_site, owner ) && DeclarationValidator::isDurationUnitDeclared( prop, valueType, _pType->_site, owner ) &&
               DeclarationValidator::isDurationNameWithoutUnit( prop, valueType, _pType->_site, owner );
    }

    void MemberCollector::collectConstructor( const CXCursor cursor, const string& functionSpelling )
    {
        if ( _bSkipConstructors == SW_TRUE )
            return;
        if ( clang_CXXConstructor_isCopyConstructor( cursor ) || clang_CXXConstructor_isMoveConstructor( cursor ) )
            return;
#if defined( CINDEX_VERSION_MINOR ) && ( CINDEX_VERSION_MINOR >= 63 || ( defined( CINDEX_VERSION_MAJOR ) && CINDEX_VERSION_MAJOR > 0 ) )
        if ( clang_CXXMethod_isDeleted( cursor ) != 0 )
            return;
#endif

        ParsedFunctionInfo method;
        method._name           = annotation::kCtorLookupName;
        method._returnTypeName = annotation::kVoidTypeName;
        method._bReturnsVoid   = SW_TRUE;
        method._bConstructor   = SW_TRUE;
        method._category       = annotation::kConstructorCategory;
        const string owner     = CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, annotation::kCtorLookupName );
        if ( MemberCollectorInternal::fillParameters( cursor, method, *_pSession, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( functionSpelling.empty() == false && AnnotationLookup::applyAnnotation( functionSpelling, method, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( PropertyResolver::resolveComponentHandleParameters( method, false, owner, CursorReader::makeSourceSite( cursor ) ) == false ) // 생성자는 매니저가 없다 — 타입 핸들 인자는 오류다
        {
            _bHasError = SW_TRUE;
            return;
        }
        _pType->_listMethod.push_back( std::move( method ) );
    }

    void MemberCollector::synthesizeDefaultConstructor()
    {
        if ( _bSkipConstructors == SW_TRUE )
            return;
        for ( const ParsedFunctionInfo& method : _pType->_listMethod )
        {
            if ( method._bConstructor == SW_TRUE )
                return;
        }

        ParsedFunctionInfo method;
        method._name           = annotation::kCtorLookupName;
        method._returnTypeName = annotation::kVoidTypeName;
        method._bReturnsVoid   = SW_TRUE;
        method._bConstructor   = SW_TRUE;
        method._bSynthesized   = SW_TRUE;
        method._category       = annotation::kConstructorCategory;
        _pType->_listMethod.push_back( std::move( method ) );
    }

    void MemberCollector::collectMethod( const CXCursor cursor, const string& functionSpelling )
    {
        // FUNCTION() 은 선언에 붙는 속성이다 — 없으면 리플렉션 함수가 아니다.
        if ( functionSpelling.empty() )
            return;

        const ParserSession& session = *_pSession;
        ParsedFunctionInfo   method;
        method._name           = CursorReader::getCursorSpelling( cursor );
        method._returnTypeName = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( clang_getCursorResultType( cursor ) ) ) );
        method._bReturnsVoid   = clang_getCanonicalType( clang_getCursorResultType( cursor ) ).kind == CXType_Void ? SW_TRUE : SW_FALSE;
        method._bStatic        = clang_CXXMethod_isStatic( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        method._bConst         = clang_CXXMethod_isConst( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        const string owner     = CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, method._name );
        if ( MemberCollectorInternal::isTextViewType( clang_getCursorResultType( cursor ) ) )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONReturnsTextView", CursorReader::makeSourceSite( cursor ),
                                    "FUNCTION '%#' returns string_view - the text it points to can end with the call. Return string.", owner );
            _bHasError = SW_TRUE;
            return;
        }
        MemberCollectorInternal::classifyExpectedReturn( clang_getCursorResultType( cursor ), method, session );
        if ( MemberCollectorInternal::fillParameters( cursor, method, session, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( AnnotationLookup::applyAnnotation( functionSpelling, method, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        const bool bComponentOwner = isDerivedFromComponent( clang_getCursorSemanticParent( cursor ), session._config );
        if ( PropertyResolver::resolveComponentHandleParameters( method, bComponentOwner, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        _pType->_listMethod.push_back( std::move( method ) );
    }

    void MemberCollector::recordMethodSignature( const CXCursor cursor, const string& name )
    {
        ParsedMethodSignature signature;
        signature._name     = name;
        const int32 numArgs = clang_Cursor_getNumArguments( cursor );
        for ( int32 argumentIndex = 0; argumentIndex < numArgs; ++argumentIndex )
        {
            const CXCursor argumentCursor = clang_Cursor_getArgument( cursor, static_cast<uint32>( argumentIndex ) );
            signature._listParameterTypeName.push_back(
                _pSession->_typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( clang_getCursorType( argumentCursor ) ) ) ) );
        }
        _listMethodSignature.push_back( std::move( signature ) );
    }

    void MemberCollector::collectInterfaceExport( const CXCursor cursor )
    {
        const string              text         = CursorReader::findAnnotateAttribute( cursor, annotation::kReflectInterfacePrefix );
        const string_view         view         = text;
        const size_t              head         = view.find( ';' );
        const vector<string_view> listArgument = head == string_view::npos ? vector<string_view>{} : StringUtil::split( view.substr( head + 1 ), "," );
        if ( listArgument.size() != 2 )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceExportShape", CursorReader::makeSourceSite( cursor ),
                                    "REFLECT_INTERFACE in '%#' needs two arguments - REFLECT_INTERFACE( IInterface, _portMember ).", _pType->_fullyQualifiedName );
            _bHasError = SW_TRUE;
            return;
        }
        // 매크로가 `#InterfaceType "," #PortMember` 로 붙여 공백이 없다.
        ParsedInterfaceExport entry;
        entry._interfaceSpelling = string( listArgument[0] );
        entry._portMember        = string( listArgument[1] );
        _pType->_listInterfaceExport.push_back( std::move( entry ) );
    }

    void MemberCollector::collectFunctionMember( const CXCursor cursor, const CXCursorKind kind )
    {
        // REFLECT_BODY 마커 함수다. 리플렉트 FUNCTION 이 아니다.
        const string spelling = CursorReader::getCursorSpelling( cursor );
        if ( spelling == annotation::kReflectBodyMarkerFn )
        {
            _bBodyFound = SW_TRUE;
            return;
        }
        if ( string_view( spelling ).substr( 0, string_view( annotation::kReflectInterfaceMarkerFn ).size() ) == annotation::kReflectInterfaceMarkerFn )
        {
            collectInterfaceExport( cursor );
            return;
        }

        MemberCollectorInternal::MethodAnnotation annotation;
        clang_visitChildren( cursor, MemberCollectorInternal::methodAnnotationVisitor, &annotation );
        if ( annotation._bBody == SW_TRUE )
            _bBodyFound = SW_TRUE;

        if ( kind == CXCursor_Constructor )
        {
            collectConstructor( cursor, annotation._functionSpelling );
            return;
        }
        if ( kind == CXCursor_CXXMethod )
        {
            recordMethodSignature( cursor, spelling );
            if ( annotation._propertySpelling.empty() == false )
            {
                if ( annotation._functionSpelling.empty() == false )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORBothPROPERTYFUNCTION", CursorReader::makeSourceSite( cursor ),
                                            "'%#' has both PROPERTY() and FUNCTION(). A method is either a value accessor (PROPERTY) or a callable (FUNCTION).",
                                            CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, spelling ) );
                    _bHasError = SW_TRUE;
                    return;
                }
                collectAccessorProperty( cursor, annotation._propertySpelling );
                return;
            }
            collectMethod( cursor, annotation._functionSpelling );
            return;
        }

        // 멤버 함수 템플릿은 인자 타입이 정해지지 않아 등록할 수 없다. 클래스 템플릿과 같이 생성 오류다(건너뛰면 적은 FUNCTION 이 조용히 사라진다).
        if ( kind == CXCursor_FunctionTemplate && annotation._functionSpelling.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.FUNCTIONMemberFunctionTemplate", CursorReader::makeSourceSite( cursor ), "FUNCTION on a member function template is not supported: %#",
                                    CursorReader::makeMemberOwnerName( _pType->_fullyQualifiedName, spelling ) );
            _bHasError = SW_TRUE;
        }
    }

    bool MemberCollector::isDerivedFromComponent( const CXCursor cursor, const ParserConfig& config )
    {
        return isDerivedFromAny( cursor, config._listComponentBaseType );
    }

    bool MemberCollector::isDerivedFromAny( const CXCursor cursor, const vector<string>& listBaseType )
    {
        // 같은 중간 베이스 클래스를 거듭 재귀 탐색하지 않게 한다(스레드마다 한 벌). 열쇠는 (기반 목록, FQN) — 목록마다 답이 다르다.
        thread_local unordered_map<string, bool> s_mapFqnToDerives;

        const string fqn = CursorReader::makeFullyQualifiedName( cursor );
        for ( const string& baseType : listBaseType )
        {
            if ( fqn == baseType )
                return true;
        }

        StringBuilder<constant::buffer::kMax512> cacheKeyText;
        cacheKeyText.appendFormat( "%#|%#", listBaseType.empty() ? string_view() : string_view( listBaseType.front() ), fqn );
        const string cacheKey( cacheKeyText.view() );
        const auto   cacheIt = s_mapFqnToDerives.find( cacheKey );
        if ( cacheIt != s_mapFqnToDerives.end() )
            return cacheIt->second;

        // 캐시 미스. 순환 참조를 막으려고 먼저 false 로 넣는다
        s_mapFqnToDerives[cacheKey] = false;

        MemberCollectorInternal::ComponentSearch search{ &listBaseType, false };
        clang_visitChildren( cursor, MemberCollectorInternal::componentBaseVisitor, &search );
        s_mapFqnToDerives[cacheKey] = search._bDerives;
        return search._bDerives;
    }
} // namespace sw
