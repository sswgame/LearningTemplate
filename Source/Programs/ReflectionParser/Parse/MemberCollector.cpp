#include "pch.h"

#include "Programs/ReflectionParser/Parse/MemberCollector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/DeclarationValidator.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/PropertyResolver.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include <clang-c/Index.h>

namespace sw
{
    MemberCollector::MemberCollector( ParsedTypeInfo& type, const ParserSession& session, const SourceTokenReader& tokenReader, const PCHDeclarations& pchDeclarations )
        : _pType{ &type }
        , _pSession{ &session }
        , _pTokenReader{ &tokenReader }
        , _pPCHDeclarations{ &pchDeclarations }
        , _listMethodSignature{}
        , _subsystemName{}
        , _listMember{}
        , _bSkipConstructors{ SW_FALSE }
        , _bBodyFound{ SW_FALSE }
        , _bHasError{ SW_FALSE }
        , _bBusBody{ SW_FALSE }
        , _bExported{ SW_FALSE }
        , _bBodyDevReflect{ SW_FALSE }
        , _reserved{ 0 }
    {
        // 개발 전용 형식은 이름으로 만드는 길이 없다(비공개 칸 · 메서드를 읽는 선언일 뿐) — 생성자 인자 형식이 반사 형식이 아니어도 등록이 서게 생성자를 모으지 않는다.
        const bool bNeverCreated = type._bAbstract || type._bStatic;
        if ( bNeverCreated || type._bDevReflect )
            _bSkipConstructors = SW_TRUE;
    }

    namespace
    {
        /**
         * @struct LayoutTypeAnalyzer
         * @brief 레이아웃 스키마용으로 필드 타입을 인코딩 종류(`ParsedPropertyInfo::LayoutType::ValueType`)에 맞춰 분류합니다.
         * @details 선언(clang 타입)에서 읽습니다. 다른 헤더의 열거형 · 구조체도 이 번역 단위 안에 선언이 있으므로 같은 길로 읽습니다.
         *          표 밖의 타입은 오류가 아닙니다. 그 타입의 스키마가 없을 뿐이고, 스키마가 필요한 등록 API 가 이유와 함께 멈춥니다.
         */
        struct LayoutTypeAnalyzer
        {
            static shared_ptr<ParsedPropertyInfo::LayoutType> makeIneligibleLayoutType( shared_ptr<ParsedPropertyInfo::LayoutType> type, string_view reason );

            /**
             * @brief 레이아웃 스키마가 쓰는 선언 사실(줄 · 공개 여부 · 인코딩 분류)을 채웁니다.
             * @details 비트필드는 1 비트 플래그만 받으므로(위에서 막았습니다) 정수 · bool 비트필드는 bool 로 씁니다.
             */
            static void fillLayoutSchemaFacts( CXCursor cursor, CXType fieldType, ParsedPropertyInfo& prop, const ParserSession& session );

            /**
             * @brief 상태 선언 멤버의 값 형식 @p type(사용자 별칭을 벗긴 선언 타입)이 형식 정보까지 든 개발 구성 칸(`DevPropertyCategory::Value`)이 될 수 있는지 봅니다. 오류를 내지 않는다.
             * @details 받는 것: 성분 규칙이 있는 내장(수 · 벡터 · 사원수 · 각 · 색), bool, 글, `ENUM()` 열거형, 그 `vector`(한 겹, bool 원소 제외).
             *          그 밖(포인터 · optional · unique_ptr · atomic · 핸들 · 시간 길이 · 반사 구조체 · REFLECT 없는 형식 · 맵)은 자리만 든 칸(`isOpaqueDevPropertyValue`)이다.
             *          반사 구조체 · 경로 · 핸들에 형식 정보를 주지 않는 까닭은 칸 걷기(에셋 경로 프리로드 · 참조 찾기 · 데이터 검증)가 개발 구성에서만 그 값을 보게 되지 않게 해서다.
             */
            static bool isDevPropertyValue( CXType type, const ParserSession& session, bool bElement );
            /**
             * @brief @p type 이 자리(오프셋)만 든 개발 구성 칸(`DevPropertyCategory::Opaque`)이 될 수 있는지 봅니다. 참조 · const · C 배열이 아니면 된다.
             * @details 테스트가 `getValuePointer<T>` 로 읽는다. 참조는 `offsetof` 가 없고, const · C 배열은 형식 이름이 C++ 철자로 남지 않아 뺀다.
             */
            static bool isOpaqueDevPropertyValue( CXType type );
            /**
             * @brief 칸 형식 @p writtenType 의 값을 개발 화면(`object.dump` · 인스펙터)이 읽을 수 있는지 봅니다. 컨테이너 · optional · unique_ptr 는 원소까지 벗긴다. 오류를 내지 않는다.
             * @details 읽히는 것: 수 · bool · 글 · 내장 표 형식 · `ENUM()` 열거 · `REFLECT()`(`DevReflect` 포함) 형식. 포인터 · shared_ptr 는 따라가지 않는다(남의 값이고 고리가 될 수 있다).
             * @param outMissingMarkerType 표지를 달면 읽히는 형식의 정규 이름입니다. 표지를 달 수 없는 형식(표준 라이브러리 · `ParserConfig::isDevStateExempt`)이면 비어 있다
             */
            static bool isDevStateReadable( CXType writtenType, const ParserSession& session, string& outMissingMarkerType );

        private:
            /** @brief 표지가 없는 형식의 선언 @p declaration 이 표지를 달 수 있는 층의 것이면 그 정규 이름을 @p outMissingMarkerType 에 적습니다. */
            static void                 recordMissingMarkerType( CXCursor declaration, const ParserSession& session, string& outMissingMarkerType );
            static constexpr ReadLimits kLayoutTypeLimits = ReadLimits::depthOnly( 4 ); ///< 컨테이너 원소로 내려가는 중첩 상한
            static bool                 isLayoutIntegerType( CXTypeKind typeKind ) noexcept;
            static bool                 isLayoutPointerType( CXTypeKind typeKind ) noexcept;
            /** @brief 열거형 선언에서 열거자 · `ENUM( Count, Flags )` 를 읽습니다. 다른 헤더의 열거형이면 그 헤더의 수집이 애노테이션 오류를 알립니다. */
            static shared_ptr<ParsedLayoutEnum> collectLayoutEnum( CXCursor declaration, const ParserSession& session );
            /**
             * @brief 필드(또는 원소) 타입 하나를 분류합니다. 컨테이너는 원소를 재귀로 분류합니다.
             * @param type 사용자 별칭을 벗긴 선언 타입
             */
            static shared_ptr<ParsedPropertyInfo::LayoutType> classifyLayoutType( CXType type, const ParserSession& session, uint32 depth );
            /** @brief 인코딩 표 밖의 형식으로 적격이 아니라고 표시합니다(이유 글이 한 곳). */
            static shared_ptr<ParsedPropertyInfo::LayoutType> makeOutsideTableType( shared_ptr<ParsedPropertyInfo::LayoutType> type );
        };

        shared_ptr<ParsedPropertyInfo::LayoutType> LayoutTypeAnalyzer::makeIneligibleLayoutType( shared_ptr<ParsedPropertyInfo::LayoutType> type, const string_view reason )
        {
            type->_type   = ParsedPropertyInfo::LayoutType::ValueType::Ineligible;
            type->_reason = string( reason );
            return type;
        }

        bool LayoutTypeAnalyzer::isLayoutIntegerType( const CXTypeKind typeKind ) noexcept
        {
            return typeKind == CXType_Char_S || typeKind == CXType_SChar || typeKind == CXType_Char_U || typeKind == CXType_UChar || typeKind == CXType_Short ||
                   typeKind == CXType_UShort || typeKind == CXType_Int || typeKind == CXType_UInt || typeKind == CXType_Long || typeKind == CXType_ULong ||
                   typeKind == CXType_LongLong || typeKind == CXType_ULongLong;
        }

        bool LayoutTypeAnalyzer::isLayoutPointerType( const CXTypeKind typeKind ) noexcept
        {
            return typeKind == CXType_Pointer || typeKind == CXType_LValueReference || typeKind == CXType_RValueReference || typeKind == CXType_MemberPointer ||
                   typeKind == CXType_BlockPointer || typeKind == CXType_ObjCObjectPointer;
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
            result->_bIsBitFlag      = annotated._bIsBitFlag ? SW_TRUE : SW_FALSE;
            result->_countEnumerator = CursorReader::resolveCountEnumerator( TypeSpelling::getScopeLeaf( annotated._countEnumerator ), result->_listEnumerator, annotated._bIsBitFlag );
            return result;
        }

        shared_ptr<ParsedPropertyInfo::LayoutType> LayoutTypeAnalyzer::classifyLayoutType( const CXType type, const ParserSession& session, const uint32 depth )
        {
            shared_ptr<ParsedPropertyInfo::LayoutType> result    = make_shared<ParsedPropertyInfo::LayoutType>();
            const CXType                               canonical = clang_getCanonicalType( type );
            result->_typeName                                    = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( type ) ) );
            if ( kLayoutTypeLimits.allowsDepth( depth ) == false )
                return makeIneligibleLayoutType( result, "containers nested too deeply" );

            const CXTypeKind typeKind = canonical.kind;
            if ( typeKind == CXType_Bool )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Bool;
                return result;
            }
            if ( isLayoutIntegerType( typeKind ) )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Integer;
                return result;
            }
            if ( typeKind == CXType_Float || typeKind == CXType_Double )
            {
                result->_type = ( typeKind == CXType_Float ) ? ParsedPropertyInfo::LayoutType::ValueType::Float32 : ParsedPropertyInfo::LayoutType::ValueType::Float64;
                return result;
            }
            if ( typeKind == CXType_Enum )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Enum;
                result->_enum = collectLayoutEnum( CursorReader::getTypeDefinition( canonical ), session );
                return result;
            }
            if ( typeKind == CXType_ConstantArray )
            {
                result->_type    = ParsedPropertyInfo::LayoutType::ValueType::StaticArray;
                result->_element = classifyLayoutType( clang_getArrayElementType( canonical ), session, depth + 1 );
                return result;
            }
            if ( isLayoutPointerType( typeKind ) )
                return makeIneligibleLayoutType( result, "pointer or reference" );
            if ( typeKind != CXType_Record )
                return makeOutsideTableType( result );

            // 형식의 정체는 선언의 정규 이름(템플릿이면 기본 템플릿)으로 가른다 — 정규 철자의 머리를 견주면 표준 라이브러리 구현(인라인 이름공간 · 기본 인자)마다 철자가 다르다.
            const string identity = CursorReader::getTypeIdentity( canonical );
            // 글은 문자 원소가 `char` 인 문자열 템플릿이다 — 넓은 문자(`wchar_t` · `char16_t`) 문자열은 인코딩 표 밖이다.
            if ( CursorReader::isTextStringType( canonical ) )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::String;
                return result;
            }
            if ( identity == typeidentity::kDynamicBitset )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Bitset;
                return result;
            }
            // 시각은 메모리가 int64 틱 하나다 — int64 칸과 같은 정수 칸으로 싣는다. 원소 자리(`vector<UnixMilliseconds>`)는 별칭 이름이 없어 정체로 가른다.
            if ( identity == typeidentity::kTimePoint )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Integer;
                return result;
            }
            // 남은 시간은 메모리가 float32 초 하나라(`Countdown.h` 의 static_assert) 칸 자리의 float32 칸으로 싣는다. 형식 등록의 범위 검사가 Countdown 을 읽지 못해 Min · Max 를 적으면 등록에서 멈춘다.
            if ( identity == typeidentity::kCountdown )
            {
                result->_type = ParsedPropertyInfo::LayoutType::ValueType::Float32;
                return result;
            }
            // 시간 길이는 메모리가 int64 나노초 하나라 정수 칸으로 싣는다(`LayoutFieldDesc::getLayoutScalarType< Duration >` 이 Int64). 숫자 경계는 `PROPERTY( Units = … )` 의 단위로 적혀 생성기가 나노초로 바꾼다.
            if ( identity == typeidentity::kDuration )
            {
                result->_type      = ParsedPropertyInfo::LayoutType::ValueType::Integer;
                result->_bDuration = SW_TRUE;
                return result;
            }
            // 성분 규칙은 `ReflectBuiltins.xxx` 의 Layout 칸이 정본이다 — 슬롯 핸들처럼 모양이 같아도 뜻이 다른 타입은 Layout 이 none 이라 섞이지 않는다.
            // `int2` 는 `packed` 줄이지만 메모리는 int32 둘이라(Layout i32) 압축 타입 판정보다 먼저 잡혀 정수 칸 둘로 실린다(언리얼 `FIntPoint` 복제와 같은 꼴).
            const TypeNameMap::BuiltinTraits* pTraits = session._typeNameMap.findTraits( result->_typeName );
            if ( pTraits != nullptr )
            {
                if ( ReflectBuiltinTraits::hasMemberComponents( pTraits->_layout ) )
                {
                    result->_type           = ParsedPropertyInfo::LayoutType::ValueType::Math;
                    result->_listMathMember = pTraits->_listMember;
                    result->_bIntegerMath   = pTraits->_layout == ReflectBuiltinLayout::Int32 ? SW_TRUE : SW_FALSE;
                    return result;
                }
                // 각은 메모리가 라디안 float32 하나다 — 압축 타입 표시보다 먼저 float32 칸으로 분류한다(경계 변환은 `LayoutSchemaGeneratorInternal::emitProperty`).
                if ( pTraits->_layout == ReflectBuiltinLayout::Angle )
                {
                    result->_type   = ParsedPropertyInfo::LayoutType::ValueType::Float32;
                    result->_bAngle = SW_TRUE;
                    return result;
                }
            }
            // 압축 타입은 인코딩 표 밖이다. 적격이 아닌 것으로 조용히 넘기지 않도록 표시를 달아 스키마 생성기가 오류로 멈추게 한다.
            if ( pTraits != nullptr && pTraits->_bPacked == SW_TRUE )
            {
                result->_bPacked = SW_TRUE;
                StringBuilder<constant::buffer::kMax512> reason;
                reason.appendFormat( "packed type '%#' has no layout encoding", result->_typeName );
                return makeIneligibleLayoutType( result, reason.view() );
            }
            // `sw::vector` 는 std 구성(`SW_ENABLE_STL_CONTAINER`)에서 std::vector 의 별칭이라 정규 형식이 `std::vector` 다. 표에 둘 다 있다.
            // 링(`RingBuffer<T, N>`)은 오래된 값부터 도는 가변 길이 시퀀스다. 첫 인자가 원소이고 개수 상한은 `MaxCount`(용량)로 적는다.
            const bool bVectorLike = identity == typeidentity::kRingBuffer || identity == typeidentity::kExtraAttributeList;
            const bool bVector     = VectorUtil::contains( typeidentity::kArrVectorTemplate, identity ) || bVectorLike;
            const bool bArray      = VectorUtil::contains( typeidentity::kArrArrayTemplate, identity );
            if ( bVector || bArray )
            {
                result->_type    = bVector ? ParsedPropertyInfo::LayoutType::ValueType::Vector : ParsedPropertyInfo::LayoutType::ValueType::StaticArray;
                result->_element = classifyLayoutType( clang_Type_getTemplateArgumentAsType( canonical, 0 ), session, depth + 1 );
                return result;
            }
            // `EnumArray<E, T>` 의 본문은 `T[열거자 수]` 와 같다(개수 없이 원소 N 개). 스키마 해시는 칸 철자를 섞어 C 배열과 다르다. 원소는 두 번째 인자다.
            if ( identity == typeidentity::kEnumArray )
            {
                result->_type    = ParsedPropertyInfo::LayoutType::ValueType::StaticArray;
                result->_element = classifyLayoutType( clang_Type_getTemplateArgumentAsType( canonical, 1 ), session, depth + 1 );
                return result;
            }
            const CXCursor declaration = clang_getTypeDeclaration( canonical );
            if ( CursorReader::isReflectedRecord( declaration ) )
            {
                // 값 형식(`REFLECT( Value )`)은 풀어 실을 칸이 없다(핸들) — Layout 이 none 인 내장 줄처럼 표 밖이다. 칸의 형식은 다른 헤더에 있을 수 있어 선언 앞 표식을 읽는다(열거와 같은 길).
                ParsedTypeInfo annotated;
                vector<string> listUnknownToken; // 그 형식의 헤더를 수집할 때 알린다
                sw::AnnotationLookup::apply( CursorReader::findPreviousSiblingMarker( declaration, annotation::kReflect ), annotated, listUnknownToken );
                if ( annotated._bValue )
                    return makeOutsideTableType( result );
                result->_type               = ParsedPropertyInfo::LayoutType::ValueType::Reflect;
                result->_fullyQualifiedName = CursorReader::makeFullyQualifiedName( declaration );
                return result;
            }
            return makeOutsideTableType( result );
        }

        shared_ptr<ParsedPropertyInfo::LayoutType> LayoutTypeAnalyzer::makeOutsideTableType( shared_ptr<ParsedPropertyInfo::LayoutType> type )
        {
            StringBuilder<constant::buffer::kMax512> reason;
            reason.appendFormat( "type '%#' is outside the layout encoding table", type->_typeName );
            return makeIneligibleLayoutType( std::move( type ), reason.view() );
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
            const ParsedPropertyInfo::LayoutType::ValueType type = prop._layoutType->_type;
            if ( type == ParsedPropertyInfo::LayoutType::ValueType::Bool || type == ParsedPropertyInfo::LayoutType::ValueType::Integer )
                prop._layoutType->_type = ParsedPropertyInfo::LayoutType::ValueType::Bool;
            else
                prop._layoutType = makeIneligibleLayoutType( prop._layoutType, "bit field of a non-integer type" );
        }

        bool LayoutTypeAnalyzer::isDevPropertyValue( const CXType type, const ParserSession& session, const bool bElement )
        {
            const CXType     canonical  = clang_getCanonicalType( type );
            const CXTypeKind typeKind   = canonical.kind;
            const bool       bValueType = typeKind == CXType_Bool || typeKind == CXType_Float || typeKind == CXType_Double || typeKind == CXType_Enum || typeKind == CXType_Record || isLayoutIntegerType( typeKind );
            if ( bValueType == false || clang_isConstQualifiedType( canonical ) != 0 )
                return false;
            if ( typeKind == CXType_Enum )
                return CursorReader::findPreviousSiblingMarker( CursorReader::getTypeDefinition( canonical ), annotation::kEnum ).empty() == false;
            if ( typeKind == CXType_Bool )
                return bElement == false; // `vector<bool>` 은 std 구성에서 원소 주소가 없다
            if ( typeKind == CXType_Record && CursorReader::isTextStringType( canonical ) )
                return true;
            const bool bVector = typeKind == CXType_Record && VectorUtil::contains( typeidentity::kArrVectorTemplate, CursorReader::getTypeIdentity( canonical ) );
            if ( bVector )
            {
                if ( bElement )
                    return false;
                // 적힌 인자를 먼저 본다 — 정규 인자는 별칭이 벗겨져(`int64` → Linux 의 `long`) 표 이름으로 풀리지 않는다.
                CXType element = clang_Type_getTemplateArgumentAsType( type, 0 );
                if ( element.kind == CXType_Invalid )
                    element = clang_Type_getTemplateArgumentAsType( canonical, 0 );
                return isDevPropertyValue( PropertyResolver::resolvePropertyAlias( element, session ), session, true );
            }
            // 이름이 표에 있어야 칸의 형식 이름이 런타임 형식으로 풀린다(`size_t` · `char` 처럼 표 밖 철자는 뺀다).
            const TypeNameMap::BuiltinTraits* pTraits = session._typeNameMap.findTraits( session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( type ) ) ) );
            if ( pTraits == nullptr )
                return false;
            const ReflectBuiltinLayout layout = pTraits->_layout;
            return layout == ReflectBuiltinLayout::Number || layout == ReflectBuiltinLayout::Float32 || layout == ReflectBuiltinLayout::Int32 || layout == ReflectBuiltinLayout::Angle;
        }

        bool LayoutTypeAnalyzer::isOpaqueDevPropertyValue( const CXType type )
        {
            const CXType     canonical = clang_getCanonicalType( type );
            const CXTypeKind typeKind  = canonical.kind;
            const bool       bArray    = typeKind == CXType_ConstantArray || typeKind == CXType_IncompleteArray || typeKind == CXType_VariableArray || typeKind == CXType_DependentSizedArray;
            const bool       bRef      = typeKind == CXType_LValueReference || typeKind == CXType_RValueReference;
            if ( typeKind == CXType_Invalid || clang_isConstQualifiedType( canonical ) != 0 )
                return false;
            return bArray == false && bRef == false;
        }

        void LayoutTypeAnalyzer::recordMissingMarkerType( const CXCursor declaration, const ParserSession& session, string& outMissingMarkerType )
        {
            const CXSourceLocation location = clang_getCursorLocation( declaration );
            if ( clang_Location_isInSystemHeader( location ) != 0 )
                return;
            CXFile file = nullptr;
            clang_getExpansionLocation( location, &file, nullptr, nullptr, nullptr );
            const string headerPath = file != nullptr ? CursorReader::takeString( clang_getFileName( file ) ) : string{};
            if ( session._config.isDevStateExempt( headerPath ) == false )
                outMissingMarkerType = CursorReader::makeFullyQualifiedName( declaration );
        }

        bool LayoutTypeAnalyzer::isDevStateReadable( const CXType writtenType, const ParserSession& session, string& outMissingMarkerType )
        {
            const CXType     type      = PropertyResolver::resolvePropertyAlias( writtenType, session );
            const CXType     canonical = clang_getCanonicalType( type );
            const CXTypeKind typeKind  = canonical.kind;
            const bool       bNumber   = typeKind == CXType_Bool || typeKind == CXType_Float || typeKind == CXType_Double || isLayoutIntegerType( typeKind );
            if ( bNumber )
                return true;
            if ( typeKind != CXType_Enum && typeKind != CXType_Record )
                return false;
            const CXCursor declaration = CursorReader::getTypeDefinition( canonical );
            if ( typeKind == CXType_Enum )
            {
                const bool bReflectedEnum = CursorReader::findPreviousSiblingMarker( declaration, annotation::kEnum ).empty() == false;
                if ( bReflectedEnum == false )
                    recordMissingMarkerType( declaration, session, outMissingMarkerType );
                return bReflectedEnum;
            }

            const string spelling = CursorReader::takeString( clang_getTypeSpelling( type ) );
            if ( CursorReader::isTextStringType( canonical ) || session._typeNameMap.findTraits( session._typeNameMap.normalize( spelling ) ) != nullptr )
                return true;

            // 값을 담기만 하는 형식은 담은 값으로 본다.
            const string                  identity      = CursorReader::getTypeIdentity( canonical );
            const ContainerTypeMap::Rule* pContainer    = session._containerTypeMap.match( spelling, session._typeNameMap );
            uint32                        argumentCount = 0;
            if ( pContainer != nullptr )
                argumentCount = pContainer->_category == ContainerCategory::Map ? 2u : 1u;
            else if ( TypeSpelling::getScopeLeaf( identity ) == TypeSpelling::getScopeLeaf( typeidentity::kUniquePointer ) ) // std 구성에서는 `std::unique_ptr` 의 별칭이다
                argumentCount = 1u;
            else if ( identity == typeidentity::kExpected && CursorReader::getTypeIdentity( clang_Type_getTemplateArgumentAsType( canonical, 1 ) ) == typeidentity::kAbsent )
                argumentCount = 1u; // `optional<T>` 의 별칭이 벗겨진 꼴(컨테이너의 원소)
            for ( uint32 index = 0; index < argumentCount; ++index )
            {
                // 적힌 인자를 먼저 본다 — 정규 인자는 별칭이 벗겨져 표 이름으로 풀리지 않는다(`isDevPropertyValue` 와 같다).
                CXType argument = clang_Type_getTemplateArgumentAsType( type, index );
                if ( argument.kind == CXType_Invalid )
                    argument = clang_Type_getTemplateArgumentAsType( canonical, index );
                if ( isDevStateReadable( argument, session, outMissingMarkerType ) == false )
                    return false;
            }
            if ( argumentCount > 0 || CursorReader::isReflectedRecord( declaration ) )
                return true;
            recordMissingMarkerType( declaration, session, outMissingMarkerType );
            return false;
        }

        struct MemberCollectorInternal
        {
            /** @brief 생성자 항목의 공통 칸(조회 이름 · void 반환 · 분류)을 채운 함수 정보입니다. */
            static ParsedFunctionInfo makeConstructorInfo()
            {
                ParsedFunctionInfo method;
                method._name           = annotation::kCtorLookupName;
                method._returnTypeName = annotation::kVoidTypeName;
                method._bReturnsVoid   = SW_TRUE;
                method._bConstructor   = SW_TRUE;
                method._category       = annotation::kConstructorCategory;
                return method;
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
                // 열거는 적힌 글을 자르지 않는다 — 클래스 안 열거의 등록 이름은 선언에서만 나온다.
                if ( clang_getCanonicalType( valueType ).kind == CXType_Enum )
                {
                    method._optionalValueTypeName = session._typeNameMap.normalize( CursorReader::getTypeSpelling( valueType ) );
                    return;
                }
                const string_view written    = method._returnTypeName;
                const size_t      openAngle  = written.find( '<' );
                const size_t      closeAngle = written.rfind( '>' );
                const bool        bHasAngles = openAngle != string_view::npos && closeAngle != string_view::npos;
                if ( bHasAngles && TypeSpelling::getScopeLeaf( StringUtil::trim( written.substr( 0, openAngle ) ) ) == "optional" )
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
            [[nodiscard]] static bool fillParameters( const CXCursor cursor, ParsedFunctionInfo& method, const ParserSession& session, const SourceTokenReader& tokenReader, const string& owner )
            {
                string      droppedName;
                const int32 argumentCount = clang_Cursor_getNumArguments( cursor );
                for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
                {
                    const CXCursor      argumentCursor = clang_Cursor_getArgument( cursor, static_cast<uint32>( argumentIndex ) );
                    ParsedParameterInfo parameter;
                    parameter._name         = CursorReader::getCursorSpelling( argumentCursor );
                    parameter._typeName     = session._typeNameMap.normalize( CursorReader::getTypeSpelling( clang_getCursorType( argumentCursor ) ) );
                    parameter._defaultValue = tokenReader.readDefaultArgument( argumentCursor );
                    parameter._bTextView    = CursorReader::isTextViewType( clang_getCursorType( argumentCursor ) );
                    const CXType valueType  = clang_getNonReferenceType( clang_getCursorType( argumentCursor ) );
                    if ( VectorUtil::contains( typeidentity::kArrNonArgumentType, CursorReader::getTypeIdentity( valueType ) ) )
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
                    parameter._canonicalTypeName = CursorReader::makeCanonicalTypeName( clang_getCursorType( argumentCursor ) );
                    // 기본 인자는 여기서 값으로 평가한다 — 런타임이 C++ 식 글을 짐작해 읽으면 `makeDefault()` 가 기본 생성이 된다.
                    if ( parameter._defaultValue.empty() == false )
                    {
                        optional<string> value = tokenReader.evaluateDefaultArgument( argumentCursor, parameter._canonicalTypeName );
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
                return clang_Type_getTemplateArgumentAsType( clang_getCanonicalType( fieldType ), 0 );
            }

            /** @brief @p type 이 싣고 되살릴 값을 드는 형식인지 봅니다. 포인터 · 참조 · const 값 · `typeidentity::kArrNonStateType` 은 아니다. 배열은 원소로 본다. */
            static bool hasStateValue( const CXType type )
            {
                const CXType canonical = clang_getCanonicalType( type );
                if ( canonical.kind == CXType_ConstantArray )
                    return hasStateValue( clang_getArrayElementType( canonical ) );
                const bool bReference = canonical.kind == CXType_Pointer || canonical.kind == CXType_LValueReference || canonical.kind == CXType_RValueReference || canonical.kind == CXType_MemberPointer;
                if ( bReference || clang_isConstQualifiedType( canonical ) != 0 )
                    return false;
                const string identity = CursorReader::getTypeIdentity( canonical );
                if ( VectorUtil::contains( typeidentity::kArrNonStateType, identity ) )
                    return false;
                const bool bSharedConst = VectorUtil::contains( typeidentity::kArrSharedPointerTemplate, identity ) &&
                                          clang_isConstQualifiedType( clang_Type_getTemplateArgumentAsType( canonical, 0 ) ) != 0;
                return bSharedConst == false;
            }

            struct StateSerializerSearch
            {
                bool _bFound;
            };

            /** @brief @p recordCursor 나 그 기반이 `serializeState` · `serializeGameState` 를 선언했는지 봅니다. */
            static bool hasStateSerializer( const CXCursor recordCursor )
            {
                const CXCursor definition = clang_getCursorDefinition( recordCursor );
                if ( clang_Cursor_isNull( definition ) != 0 )
                    return false;
                StateSerializerSearch search{ false };
                clang_visitChildren( definition, stateSerializerVisitor, &search );
                if ( search._bFound )
                    return true;
                for ( const CXCursor baseDecl : CursorReader::collectBaseDeclarations( definition ) )
                {
                    if ( hasStateSerializer( baseDecl ) )
                        return true;
                }
                return false;
            }

            /** @brief @p recordCursor 의 기반 클래스들(사슬 끝까지, 반사 여부와 무관)이 선언한 데이터 멤버 이름을 @p outListName 에 붙입니다. */
            static void collectBaseFieldNames( const CXCursor recordCursor, vector<string>& outListName )
            {
                const CXCursor definition = clang_getCursorDefinition( recordCursor );
                if ( clang_Cursor_isNull( definition ) != 0 )
                    return;
                for ( const CXCursor baseDecl : CursorReader::collectBaseDeclarations( definition ) )
                {
                    const CXCursor baseDefinition = clang_getCursorDefinition( baseDecl );
                    if ( clang_Cursor_isNull( baseDefinition ) == 0 )
                        clang_visitChildren( baseDefinition, fieldNameVisitor, &outListName );
                    collectBaseFieldNames( baseDecl, outListName );
                }
            }

            static CXChildVisitResult fieldNameVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) == CXCursor_FieldDecl )
                    static_cast<vector<string>*>( data )->push_back( CursorReader::getCursorSpelling( cursor ) );
                return CXChildVisit_Continue;
            }

            static CXChildVisitResult stateSerializerVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXMethod )
                    return CXChildVisit_Continue;
                StateSerializerSearch& search = *static_cast<StateSerializerSearch*>( data );
                const string           name   = CursorReader::getCursorSpelling( cursor );
                search._bFound                = name == annotation::kSerializeStateMethod || name == annotation::kSerializeGameStateMethod;
                return search._bFound ? CXChildVisit_Break : CXChildVisit_Continue;
            }

            /** @brief 포트 형식 @p portType 의 기반 가운데 @p interfaceSpelling 으로 끝나는 것의 정규 이름입니다. 없으면 빈 글입니다. */
            static string findPortInterface( const CXType portType, const string& interfaceSpelling )
            {
                // 생성 코드는 이름공간과 무관하게 이 정규 이름을 쓴다(적은 철자는 생성 단위의 이름공간에서 다르게 풀릴 수 있다).
                const CXCursor portDecl = CursorReader::getTypeDefinition( portType );
                if ( clang_Cursor_isNull( portDecl ) != 0 )
                    return {};
                const string_view spelling = interfaceSpelling;
                for ( const CXCursor baseDecl : CursorReader::collectBaseDeclarations( portDecl ) )
                {
                    string            fullyQualifiedName = CursorReader::makeFullyQualifiedName( baseDecl );
                    const string_view full               = fullyQualifiedName;
                    // 짧은 이름(`IHealthSource`)이나 한정 이름(`sw::IHealthSource`) 둘 다 받는다. 한정은 `::` 경계에서만 맞춘다.
                    const bool bQualifiedTail = full.size() > spelling.size() + 2 && StringUtil::endsWith( full, spelling ) &&
                                                full.substr( full.size() - spelling.size() - 2, 2 ) == "::";
                    if ( full == spelling || bQualifiedTail )
                        return fullyQualifiedName;
                }
                return {};
            }

            /** @brief @p cursor 가 @p listBaseType(정규 이름 · 짧은 이름 목록) 가운데 하나이거나 그 파생이면 true 입니다(컴포넌트 · 물리 훅 기반 판정이 같은 탐색을 쓴다). */
            static bool isDerivedFromAny( CXCursor cursor, const vector<string>& listBaseType )
            {
                // 같은 중간 베이스 클래스를 거듭 재귀 탐색하지 않게 한다(스레드마다 한 벌). 목록마다 답이 다르니 기반 목록(설정의 멤버라 주소가 곧 정체)별로 정규 이름 표를 둔다.
                // 목록 첫 원소로 키를 만들던 옛 꼴은 첫 원소가 같은 두 목록의 답을 섞었고 호출마다 키 글을 새로 이었다.
                thread_local unordered_map<const vector<string>*, unordered_map<string, bool>> t_mapBaseListToDeriveCache;

                const string fullyQualifiedName = CursorReader::makeFullyQualifiedName( cursor );
                if ( VectorUtil::contains( listBaseType, fullyQualifiedName ) )
                    return true;

                unordered_map<string, bool>& mapFullyQualifiedNameToDerive = t_mapBaseListToDeriveCache[&listBaseType];
                const auto                   cacheIt                       = mapFullyQualifiedNameToDerive.find( fullyQualifiedName );
                if ( cacheIt != mapFullyQualifiedNameToDerive.end() )
                    return cacheIt->second;

                // 캐시 미스. 순환 참조를 막으려고 먼저 false 로 넣는다
                mapFullyQualifiedNameToDerive[fullyQualifiedName] = false;

                bool bDerives = false;
                for ( const CXCursor baseDecl : CursorReader::collectBaseDeclarations( cursor ) )
                {
                    if ( isDerivedFromAny( baseDecl, listBaseType ) )
                    {
                        bDerives = true;
                        break;
                    }
                }
                t_mapBaseListToDeriveCache[&listBaseType][fullyQualifiedName] = bDerives; // 재귀가 표를 늘렸을 수 있어 다시 찾는다
                return bDerives;
            }
        };
    } // namespace

    void MemberCollector::collect( const CXCursor recordCursor )
    {
        // 서브시스템은 컬렉션이, 컴포넌트는 `GameObject::addComponent` 가 만든다 — 생성자 인자(빌린 참조 · 주인 GameObject&)는 반사 값이 아니고, 반사로 만들 길도 없다.
        const bool bMadeByOwner = MemberCollectorInternal::isDerivedFromAny( recordCursor, _pSession->_config._listSubsystemBaseType ) || isDerivedFromComponent( recordCursor, _pSession->_config );
        if ( bMadeByOwner )
            _bSkipConstructors = SW_TRUE;
        clang_visitChildren( recordCursor, memberCollectVisitor, this );
        orderFlattened( recordCursor );
    }

    MemberCollector::StateDeclaration MemberCollector::recordField( const CXCursor cursor, string& outSpelling )
    {
        CollectedField field;
        field._name        = CursorReader::getCursorSpelling( cursor );
        field._cursor      = cursor;
        field._type        = clang_getCursorType( cursor );
        field._bUnusedBits = clang_Cursor_isBitField( cursor ) != 0 && _pTokenReader->hasUnusedAttribute( cursor );
        outSpelling        = CursorReader::findAnnotateAttribute( cursor, annotation::kProperty._pPrefix );
        if ( outSpelling.empty() == false )
        {
            // 인자가 `NoSave` · `CustomSave` 하나뿐이면 상태 선언이다(`annotation::kNoSaveKey`). 배포에는 칸이 없고, 개발 구성 칸은 검증 뒤 `collectDevProperties` 가 만든다.
            const string_view arguments = StringUtil::trim( AnnotationLookup::annotationArgumentText( outSpelling, annotation::kProperty._pPrefix ) );
            field._declaration          = StateDeclaration::Property;
            if ( arguments == annotation::kNoSaveKey )
                field._declaration = StateDeclaration::NoSave;
            else if ( arguments == annotation::kCustomSaveKey )
                field._declaration = StateDeclaration::Custom;
            else if ( arguments == annotation::kFlattenKey )
                field._declaration = StateDeclaration::Flatten;
            const vector<string> listToken = AnnotationLookup::splitAnnotationArgs( arguments );
            for ( const string& token : listToken )
            {
                const size_t equalsPosition = token.find( '=' );
                if ( equalsPosition == string::npos || StringUtil::trim( string_view( token ).substr( 0, equalsPosition ) ) != annotation::kInterfaceKey )
                    continue;
                field._declaration              = StateDeclaration::Interface;
                const string_view interfaceName = StringUtil::trim( string_view( token ).substr( equalsPosition + 1 ) );
                if ( listToken.size() != 1 || interfaceName.empty() )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceExportShape", CursorReader::makeSourceSite( cursor ),
                                            "PROPERTY( Interface = IInterface ) on '%#' of '%#' is written alone - a port is not a reflected value.", field._name,
                                            _pType->_fullyQualifiedName );
                    _bHasError = SW_TRUE;
                    break;
                }
                ParsedTypeInfo::InterfaceExport entry;
                entry._interfaceSpelling = string( interfaceName );
                entry._portMember        = field._name;
                _pType->_listInterfaceExport.push_back( std::move( entry ) );
            }
        }
        const StateDeclaration declaration = field._declaration;
        _listMember.push_back( std::move( field ) );
        return declaration;
    }

    CXChildVisitResult MemberCollector::memberCollectVisitor( CXCursor cursor, CXCursor, CXClientData data )
    {
        MemberCollector&   collector        = *static_cast<MemberCollector*>( data );
        const CXCursorKind cursorKind       = clang_getCursorKind( cursor );
        const bool         bFunction        = cursorKind == CXCursor_CXXMethod || cursorKind == CXCursor_Constructor || cursorKind == CXCursor_FunctionTemplate ||
                                              cursorKind == CXCursor_FunctionDecl || cursorKind == CXCursor_Destructor;
        const bool         bExportAttribute = cursorKind == CXCursor_DLLExport || cursorKind == CXCursor_DLLImport || cursorKind == CXCursor_VisibilityAttr;
        const bool         bBusVersion      = cursorKind == CXCursor_VarDecl && CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kBusVersionMember );
        const bool         bSubsystemName   = cursorKind == CXCursor_VarDecl && CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kSubsystemNameMember );
        if ( cursorKind == CXCursor_CXXBaseSpecifier )
        {
            collector.collectBase( cursor );
        }
        else if ( cursorKind == CXCursor_FieldDecl )
        {
            string                 propertySpelling; // `recordField` 가 찾은 PROPERTY 철자를 `collectField` 가 다시 찾지 않게 넘긴다(필드마다 자식 순회 한 번)
            const StateDeclaration declaration = collector.recordField( cursor, propertySpelling );
            if ( declaration == StateDeclaration::Property )
                collector.collectField( cursor, propertySpelling );
            else if ( declaration == StateDeclaration::Flatten )
                collector.collectFlattened( cursor );
        }
        else if ( bFunction )
        {
            collector.collectFunctionMember( cursor, cursorKind );
        }
        else if ( bBusVersion )
        {
            collector._bBusBody = SW_TRUE;
        }
        else if ( bSubsystemName )
        {
            collector._subsystemName = CursorReader::evaluateText( cursor ).value_or( string{} );
        }
        else if ( bExportAttribute )
        {
            collector._bExported = SW_TRUE;
        }
        return CXChildVisit_Continue;
    }

    void MemberCollector::collectBase( const CXCursor cursor )
    {
        const CXCursor baseDecl               = CursorReader::getBaseClassDeclaration( cursor );
        const string   baseFullyQualifiedName = ( clang_Cursor_isNull( baseDecl ) == 0 ) ? CursorReader::makeFullyQualifiedName( baseDecl ) : string{};

        ++_pType->_baseCount;
        const bool bVirtualBase = clang_isVirtualBase( cursor ) != 0;
        if ( _pType->_baseCount == 1 && bVirtualBase == false )
        {
            _pType->_parentFullyQualifiedName = baseFullyQualifiedName;
            _pType->_bParentReflected         = CursorReader::isReflectedRecord( baseDecl ) ? SW_TRUE : SW_FALSE;
            return;
        }

        SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORREFLECTTypeBase", CursorReader::makeSourceSite( cursor ),
                                "REFLECT type '%#' has %# base '%#'. A REFLECT type takes at most one non-virtual base: reflected "
                                "members are reached from the object address along the parent chain without pointer adjustment, so any other base gets the wrong address. "
                                "Compose the extra behaviour as a component or member instead.",
                                _pType->_fullyQualifiedName, bVirtualBase ? "a virtual" : "a second", baseFullyQualifiedName );
        _bHasError = SW_TRUE;
    }

    void MemberCollector::collectEvent( const CXCursor cursor, const string& spelling, const CXType fieldType )
    {
        const ParserSession&      session = *_pSession;
        ParsedTypeInfo::EventInfo event;
        event._memberName             = CursorReader::getCursorSpelling( cursor );
        event._annotation._memberName = event._memberName;
        event._annotation._name       = event._memberName;
        event._annotation._typeName   = session._typeNameMap.normalize( CursorReader::takeString( clang_getTypeSpelling( fieldType ) ) );
        const string owner            = TypeSpelling::joinScope( _pType->_fullyQualifiedName, event._memberName );
        if ( AnnotationLookup::applyAnnotation( spelling, event._annotation, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        for ( const string& token : AnnotationLookup::splitAnnotationArgs( AnnotationLookup::annotationArgumentText( spelling, annotation::kProperty._pPrefix ) ) )
        {
            // 키 철자가 곧 필드 표의 줄 이름이다. 모르는 키는 위의 적용이 이미 알리고 멈췄다.
            const size_t      equalsPosition = token.find( '=' );
            const string_view key            = equalsPosition == string::npos ? string_view( token ) : StringUtil::trim( string_view( token ).substr( 0, equalsPosition ) );
            if ( AnnotationLookup::canAcceptOnEvent( key ) == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYEventEvent", CursorReader::makeSourceSite( cursor ),
                                        "PROPERTY() on event '%#' has '%#'. An event (multicast delegate) takes display metadata only (%#).", owner, token,
                                        AnnotationLookup::makeEventFieldList() );
                _bHasError = SW_TRUE;
                return;
            }
        }
        if ( DeclarationValidator::isInspectorModeAllowed( event._annotation, true, CursorReader::makeSourceSite( cursor ), owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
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
        const vector<string> listName      = _pTokenReader->readEventParameterNames( cursor );
        const int32          argumentCount = clang_getNumArgTypes( functionType );
        for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            ParsedParameterInfo parameter;
            parameter._typeName = session._typeNameMap.normalize( CursorReader::getTypeSpelling( clang_getArgType( functionType, static_cast<uint32>( argumentIndex ) ) ) );
            if ( static_cast<size_t>( argumentIndex ) < listName.size() )
                parameter._name = listName[static_cast<size_t>( argumentIndex )];
            event._listParameter.push_back( std::move( parameter ) );
        }
        _pType->_listEvent.push_back( std::move( event ) );
    }

    void MemberCollector::collectField( const CXCursor cursor, const string& spelling )
    {
        if ( MemberCollectorInternal::isEventType( clang_getCursorType( cursor ) ) )
        {
            collectEvent( cursor, spelling, clang_getCursorType( cursor ) );
            return;
        }

        const ParserSession& session   = *_pSession;
        const CXType         fieldType = PropertyResolver::resolvePropertyAlias( clang_getCursorType( cursor ), session ); // 사용자 별칭은 벗긴다
        ParsedPropertyInfo   prop;
        prop._memberName = CursorReader::getCursorSpelling( cursor );
        prop._name       = prop._memberName;
        // 칸 이름이 매크로로 바뀌면(Windows CRT 의 `_stat` → `_stat64i32`) 리플렉션 이름 · 데이터 속성 이름이 소스와 조용히 어긋난다.
        // 선언의 소스 토큰에 그 이름이 없으면 매크로가 만든 이름이다 — 칸 이름을 바꾸게 멈춘다.
        // 목록 매크로의 줄이 통째로 낸 칸(CommonStructures 의 `PROPERTY propertyArguments Type _##name{};`)은 이름이 목록에 적혀 있어 받는다.
        // shortcut: 목록이 낸 이름이 바깥 매크로로 또 바뀌는 것은 못 잡는다, 전처리 기록(매크로 정의 토큰)을 읽게 되면 목록의 이름과 견준다.
        if ( _pTokenReader->isSpelledInSource( cursor, prop._memberName ) == false && CursorReader::isDeclaredByMacro( cursor ) == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYRenamedMacro", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY() '%#' in '%#' is renamed by a macro (the source spells another name) - rename the field", prop._memberName.c_str(),
                                    CursorReader::makeFullyQualifiedName( clang_getCursorSemanticParent( cursor ) ).c_str() );
            _bHasError = SW_TRUE;
            return;
        }
        // 템플릿 인자 안의 별칭까지 벗긴 이름이다. 별칭이 없으면 `fieldType` 의 표기 그대로다.
        string resolvedSpelling;
        (void)PropertyResolver::tryResolveAliasSpelling( clang_getCursorType( cursor ), session, resolvedSpelling ); // 벗겼든 아니든 표기를 쓴다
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

        const string owner = TypeSpelling::joinScope( _pType->_fullyQualifiedName, prop._memberName );
        if ( AnnotationLookup::applyAnnotation( spelling, prop, owner, CursorReader::makeSourceSite( cursor ) ) == false || PropertyResolver::resolvePropertyConstants( cursor, *_pPCHDeclarations, prop, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        // 이름 · 경로 칸의 C++ 문자열 기본값 — 데이터가 그 칸을 안 적으면 맞지 않는 이름이 조용히 쓰인다(판정은 `validatePropertyFlags`). 테스트 형식은 기본값 자체를 시험하므로 보지 않는다.
        CXFile declarationFile = nullptr;
        clang_getExpansionLocation( clang_getCursorLocation( cursor ), &declarationFile, nullptr, nullptr, nullptr );
        const bool bNameCheckSkipped  = declarationFile != nullptr && session._config.isCheckSkipped( CursorReader::takeString( clang_getFileName( declarationFile ) ) );
        const bool bHasLiteralDefault = bNameCheckSkipped == false && _pTokenReader->hasStringLiteralDefault( cursor, prop._memberName );
        if ( bHasLiteralDefault && CursorReader::isNameFieldType( clang_getCursorType( cursor ) ) )
            prop._bHasNameLiteralDefault = SW_TRUE;
        if ( PropertyResolver::fillContainerDetails( prop, fieldType, session ) == false )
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
        // 끝 표식(`Count`)은 값이 아니라 칸 수라 글 · 바이너리 읽기가 받지 않는다(`EnumInfo::isEndMarker`). 초기값으로 두면 그 칸은 쓴 값을 되읽지 못한다.
        const bool bEnumWithMarker = prop._layoutType->_type == ParsedPropertyInfo::LayoutType::ValueType::Enum && prop._layoutType->_enum != nullptr && prop._layoutType->_enum->_countEnumerator.empty() == false;
        if ( bEnumWithMarker )
        {
            const string& marker = prop._layoutType->_enum->_countEnumerator;
            if ( _pTokenReader->hasEnumeratorDefault( cursor, prop._memberName, marker ) )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORPROPERTYEndMarkerDefault", CursorReader::makeSourceSite( cursor ),
                                        "PROPERTY() '%#' 의 초기값이 끝 표식 '%#' 이다 - 읽기가 거절하는 값이라 쓴 값을 되읽지 못한다. \"적지 않음\" 은 optional<%#> 로, 그 밖의 칸은 실제 열거자로 둔다", owner,
                                        marker, prop._layoutType->_enum->_fullyQualifiedName );
                _bHasError = SW_TRUE;
                return;
            }
        }
        _pType->_listProperty.push_back( std::move( prop ) );
    }

    void MemberCollector::collectFlattened( const CXCursor cursor )
    {
        const string   memberName = CursorReader::getCursorSpelling( cursor );
        const string   owner      = TypeSpelling::joinScope( _pType->_fullyQualifiedName, memberName );
        const CXCursor structDecl = CursorReader::getTypeDefinition( clang_getCursorType( cursor ) );
        const bool     bOwnStruct = clang_equalCursors( clang_getCursorSemanticParent( structDecl ), clang_getCursorSemanticParent( cursor ) ) != 0 && CursorReader::isReflectedRecord( structDecl );
        if ( bOwnStruct == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFlattenNotOwnStruct", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY( Flatten ) on '%#' - the member must be a value of a REFLECT() struct declared inside '%#'.", owner, _pType->_fullyQualifiedName );
            _bHasError = SW_TRUE;
            return;
        }

        ParsedTypeInfo structType;
        structType._name               = CursorReader::getCursorSpelling( structDecl );
        structType._fullyQualifiedName = CursorReader::makeFullyQualifiedName( structDecl );
        structType._site               = CursorReader::makeSourceSite( structDecl );
        MemberCollector structCollector( structType, *_pSession, *_pTokenReader, *_pPCHDeclarations );
        structCollector._bSkipConstructors = SW_TRUE;
        clang_visitChildren( structDecl, memberCollectVisitor, &structCollector );
        if ( structCollector.hasError() )
        {
            _bHasError = SW_TRUE;
            return;
        }

        // 생성 코드는 바깥 형식의 자리에서 `바깥._멤버._칸` 으로 읽는다 — 공개가 아닌 칸은 닿지 못하고, 기반의 칸 · 이벤트 · 포트 · 접근자는 펼칠 자리가 없다.
        const bool bHiddenMember = ContainerUtil::containsIf( structCollector._listMember, []( const CollectedField& field )
        { return field._bUnusedBits == false && clang_getCXXAccessSpecifier( field._cursor ) != CX_CXXPublic; } );
        const bool bAccessor     = ContainerUtil::containsIf( structType._listProperty, []( const ParsedPropertyInfo& prop )
        { return prop._bIsAccessor == SW_TRUE; } );
        const bool bDispatch     = structType._listEvent.empty() == false || structType._listInterfaceExport.empty() == false;
        const bool bPlainStruct  = structType._baseCount == 0 && bDispatch == false;
        const bool bPlainMembers = bHiddenMember == false && bAccessor == false;
        if ( bPlainStruct == false || bPlainMembers == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFlattenStructShape", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY( Flatten ) on '%#' - struct '%#' has a base, an event, an interface port, an accessor property or a non-public member. A flattened struct holds public value members only.",
                                    owner, structType._fullyQualifiedName );
            _bHasError = SW_TRUE;
            return;
        }

        const string pathPrefix    = memberName + ".";
        const bool   bPublicMember = clang_getCXXAccessSpecifier( cursor ) == CX_CXXPublic;
        for ( ParsedPropertyInfo& prop : structType._listProperty )
        {
            prop._ownerPath = pathPrefix + prop._ownerPath;
            if ( bPublicMember == false )
                prop._bPublic = SW_FALSE;
            _pType->_listProperty.push_back( std::move( prop ) );
        }
        for ( CollectedField& field : structCollector._listMember )
        {
            field._ownerPath = pathPrefix + field._ownerPath;
            _listMember.push_back( std::move( field ) );
        }
    }

    void MemberCollector::orderFlattened( const CXCursor recordCursor )
    {
        const CXCursorKind         cursorKind = clang_getCursorKind( clang_getCursorSemanticParent( recordCursor ) );
        const bool                 bNested    = cursorKind == CXCursor_ClassDecl || cursorKind == CXCursor_StructDecl;
        vector<ParsedPropertyInfo> listOrdered;
        vector<ParsedPropertyInfo> listMoved;
        for ( ParsedPropertyInfo& prop : _pType->_listProperty )
        {
            const bool bAnchored = prop._flattenAfter.empty() == false;
            const bool bMoved    = bAnchored && prop._ownerPath.empty() == false;
            // 바깥 형식이 펼치는 구조체 자신의 등록에서는 제 선언 순서다. 중첩이 아닌 형식의 칸은 펼쳐질 일이 없어 뜻이 없는 키다.
            const bool bUnused = bAnchored && bMoved == false;
            if ( bUnused && bNested == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFlattenAfterUnused", _pType->_site, "PROPERTY( FlattenAfter = \"%#\" ) on '%#::%#' - only a member of a struct that another type flattens takes it.",
                                        prop._flattenAfter, _pType->_fullyQualifiedName, prop._memberName );
                _bHasError = SW_TRUE;
            }
            ( bMoved ? listMoved : listOrdered ).push_back( std::move( prop ) );
        }

        // 한 칸 뒤에는 하나만 선다(이어 세우려면 앞의 펼친 칸을 가리킨다) — 옮긴 순서와 무관하게 결과가 하나다. 옮긴 칸을 가리키는 칸이 있어 더 옮길 것이 없을 때까지 돈다.
        const ParsedPropertyInfo* const pSameAnchor = VectorUtil::findDuplicateBy<&ParsedPropertyInfo::_flattenAfter>( listMoved );
        bool                            bPlaced     = pSameAnchor == nullptr;
        while ( bPlaced )
        {
            bPlaced = false;
            for ( size_t movedIndex = 0; movedIndex < listMoved.size(); ++movedIndex )
            {
                const optional<size_t> anchorIndex = VectorUtil::findIndexBy<&ParsedPropertyInfo::_memberName>( listOrdered, listMoved[movedIndex]._flattenAfter );
                if ( anchorIndex.has_value() == false )
                    continue;
                listOrdered.insert( listOrdered.begin() + static_cast<ptrdiff_t>( *anchorIndex + 1 ), std::move( listMoved[movedIndex] ) );
                VectorUtil::removeAt( listMoved, movedIndex );
                bPlaced = true;
                break;
            }
        }
        if ( listMoved.empty() == false )
        {
            const ParsedPropertyInfo& prop = pSameAnchor != nullptr ? *pSameAnchor : listMoved.front();
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFlattenAfterPlace", _pType->_site,
                                    "PROPERTY( FlattenAfter = \"%#\" ) on '%#::%#' - '%#' has no such property, the names form a cycle, or two properties name the same one.",
                                    prop._flattenAfter, _pType->_fullyQualifiedName, prop.getMemberPath(), _pType->_fullyQualifiedName );
            _bHasError = SW_TRUE;
        }
        _pType->_listProperty = std::move( listOrdered );

        // 바깥에 바로 선언한 멤버끼리는 C++ 이 막던 이름 겹침이다. 개발 구성 칸 · 검사는 멤버를 이름 하나로 찾는다.
        for ( const CollectedField& field : _listMember )
        {
            const bool bFlattened = field._ownerPath.empty() == false && field._bUnusedBits == false; // 남는 비트(`_reserved`)는 찾을 값이 없어 겹쳐도 된다
            const bool bNameTaken = bFlattened && ContainerUtil::containsIf( _listMember, [&field]( const CollectedField& other )
            { return &other != &field && other._name == field._name; } );
            if ( bNameTaken == false )
                continue;
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFlattenNameTaken", _pType->_site, "'%#' has two members named '%#' after PROPERTY( Flatten ) - rename '%#%#'.",
                                    _pType->_fullyQualifiedName, field._name, field._ownerPath, field._name );
            _bHasError = SW_TRUE;
        }
    }

    void MemberCollector::collectAccessorProperty( const CXCursor cursor, const string& spelling )
    {
        const ParserSession& session = *_pSession;
        ParsedPropertyInfo   prop;
        prop._memberName   = CursorReader::getCursorSpelling( cursor );
        prop._name         = prop._memberName;
        prop._bIsAccessor  = SW_TRUE;
        const string owner = TypeSpelling::joinScope( _pType->_fullyQualifiedName, prop._memberName );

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
        prop._typeName = session._typeNameMap.normalize( CursorReader::getTypeSpelling( valueType ) );

        if ( AnnotationLookup::applyAnnotation( spelling, prop, owner, CursorReader::makeSourceSite( cursor ) ) == false || PropertyResolver::resolvePropertyConstants( cursor, *_pPCHDeclarations, prop, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( prop._interfaceName.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceExportShape", CursorReader::makeSourceSite( cursor ),
                                    "PROPERTY( Interface ) on method '%#' - a port is a data member.", owner );
            _bHasError = SW_TRUE;
            return;
        }
        if ( PropertyResolver::fillContainerDetails( prop, valueType, session ) == false || prop._container._bIsContainer == SW_TRUE )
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
        prop._layoutType = LayoutTypeAnalyzer::makeIneligibleLayoutType( make_shared<ParsedPropertyInfo::LayoutType>(), "accessor property (the value lives outside the object)" );
        _pType->_listProperty.push_back( std::move( prop ) );
    }

    bool MemberCollector::resolveAndValidateProperty( ParsedPropertyInfo& prop, const CXType valueType, const string& owner ) const
    {
        const ParserSession& session = *_pSession;
        return DeclarationValidator::applyNonEmpty( prop, _pType->_site, owner ) &&
               PropertyResolver::resolveComponentHandleProperty( prop, valueType, session, owner, _pType->_site ) &&
               PropertyResolver::resolveAssetPathProperty( prop, valueType, session, owner, _pType->_site ) && DeclarationValidator::isWriteTargetAllowed( prop, _pType->_site, owner ) &&
               PropertyResolver::resolveCatalogKeyProperty( prop, valueType, session, owner, _pType->_site ) && DeclarationValidator::isInterpAllowed( prop, session._typeNameMap, _pType->_site, owner ) &&
               DeclarationValidator::isWatchAllowed( prop, valueType, _pType->_site, owner ) &&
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

        ParsedFunctionInfo method = MemberCollectorInternal::makeConstructorInfo();
        const string       owner  = TypeSpelling::joinScope( _pType->_fullyQualifiedName, annotation::kCtorLookupName );
        if ( MemberCollectorInternal::fillParameters( cursor, method, *_pSession, *_pTokenReader, owner ) == false )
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

        ParsedFunctionInfo method = MemberCollectorInternal::makeConstructorInfo();
        method._bSynthesized      = SW_TRUE;
        _pType->_listMethod.push_back( std::move( method ) );
    }

    void MemberCollector::collectMethod( const CXCursor cursor, const string& functionSpelling )
    {
        // FUNCTION() 은 선언에 붙는 속성이다 — 없으면 리플렉션 함수가 아니다.
        if ( functionSpelling.empty() )
            return;
        // `FUNCTION( TestCallable )` 는 인자 · 반환 형식을 반사하지 않는 개발 구성 메서드다 — 서명은 생성 코드가 선언에서 읽는다.
        if ( StringUtil::trim( AnnotationLookup::annotationArgumentText( functionSpelling, annotation::kFunction._pPrefix ) ) == "TestCallable" )
        {
            collectDevMethod( cursor );
            return;
        }

        const ParserSession& session = *_pSession;
        ParsedFunctionInfo   method;
        method._name           = CursorReader::getCursorSpelling( cursor );
        method._returnTypeName = session._typeNameMap.normalize( CursorReader::getTypeSpelling( clang_getCursorResultType( cursor ) ) );
        method._bReturnsVoid   = clang_getCanonicalType( clang_getCursorResultType( cursor ) ).kind == CXType_Void ? SW_TRUE : SW_FALSE;
        method._bStatic        = clang_CXXMethod_isStatic( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        method._bConst         = clang_CXXMethod_isConst( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        const string owner     = TypeSpelling::joinScope( _pType->_fullyQualifiedName, method._name );
        if ( CursorReader::isTextViewType( clang_getCursorResultType( cursor ) ) )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONReturnsTextView", CursorReader::makeSourceSite( cursor ),
                                    "FUNCTION '%#' returns string_view - the text it points to can end with the call. Return string.", owner );
            _bHasError = SW_TRUE;
            return;
        }
        MemberCollectorInternal::classifyExpectedReturn( clang_getCursorResultType( cursor ), method, session );
        if ( MemberCollectorInternal::fillParameters( cursor, method, session, *_pTokenReader, owner ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( AnnotationLookup::applyAnnotation( functionSpelling, method, owner, CursorReader::makeSourceSite( cursor ) ) == false )
        {
            _bHasError = SW_TRUE;
            return;
        }
        if ( method._bTestCallable )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONTestCallableAlone", CursorReader::makeSourceSite( cursor ),
                                    "FUNCTION( TestCallable ) '%#' is written alone - a dev method has no other key (its parameters are not reflected, so no display, net role or command applies).", owner );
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

    void MemberCollector::collectDevMethod( const CXCursor cursor )
    {
        ParsedFunctionInfo method;
        method._name          = CursorReader::getCursorSpelling( cursor );
        method._bStatic       = clang_CXXMethod_isStatic( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        method._bConst        = clang_CXXMethod_isConst( cursor ) != 0 ? SW_TRUE : SW_FALSE;
        method._bTestCallable = true;
        _pType->_listDevMethod.push_back( std::move( method ) );
    }

    bool MemberCollector::validateDevMethods() const
    {
        // 개발 메서드는 이름 하나로 부른다 — 같은 이름의 다른 선언(겹침 · 일반 FUNCTION)이 있으면 어느 것인지 가를 수 없다. 서명은 생성 코드가 `&Self::이름` 으로 읽으므로 겹침은 컴파일에서도 멈춘다.
        bool bValid = true;
        for ( const ParsedFunctionInfo& method : _pType->_listDevMethod )
        {
            if ( VectorUtil::countBy<&ParsedMethodSignature::_name>( _listMethodSignature, method._name ) > 1 )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORFUNCTIONTestCallableOverloaded", _pType->_site,
                                        "FUNCTION( TestCallable ) '%#' shares its name with another method of '%#' - a dev method is found by name, so give it a unique name.", method._name.c_str(),
                                        _pType->_fullyQualifiedName );
                bValid = false;
            }
        }
        return bValid;
    }

    void MemberCollector::recordMethodSignature( const CXCursor cursor, const string& name )
    {
        ParsedMethodSignature signature;
        signature._name           = name;
        const int32 argumentCount = clang_Cursor_getNumArguments( cursor );
        for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            const CXCursor argumentCursor = clang_Cursor_getArgument( cursor, static_cast<uint32>( argumentIndex ) );
            signature._listParameterTypeName.push_back(
                _pSession->_typeNameMap.normalize( CursorReader::getTypeSpelling( clang_getCursorType( argumentCursor ) ) ) );
        }
        _listMethodSignature.push_back( std::move( signature ) );
    }

    void MemberCollector::collectFunctionMember( const CXCursor cursor, const CXCursorKind cursorKind )
    {
        // REFLECT_BODY 마커 함수다. 리플렉트 FUNCTION 이 아니다.
        const string spelling = CursorReader::getCursorSpelling( cursor );
        if ( spelling == annotation::kReflectBodyMarkerFn )
        {
            _bBodyFound                  = SW_TRUE;
            const string marker          = CursorReader::findAnnotateAttribute( cursor, annotation::kReflectBodyAnnotation );
            const bool   bBodyDevReflect = string_view( marker ).substr( string_view( annotation::kReflectBodyAnnotation ).size() ) == annotation::kDevReflectSpecifier;
            _bBodyDevReflect             = bBodyDevReflect ? SW_TRUE : SW_FALSE;
            return;
        }

        const string functionSpelling = CursorReader::findAnnotateAttribute( cursor, annotation::kFunction._pPrefix );
        if ( cursorKind == CXCursor_Constructor )
        {
            collectConstructor( cursor, functionSpelling );
            return;
        }
        if ( cursorKind == CXCursor_CXXMethod )
        {
            recordMethodSignature( cursor, spelling );
            // 값 참조를 돌려주는 메서드의 PROPERTY 는 접근자 프로퍼티다.
            const string propertySpelling = CursorReader::findAnnotateAttribute( cursor, annotation::kProperty._pPrefix );
            if ( propertySpelling.empty() == false )
            {
                if ( functionSpelling.empty() == false )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORBothPROPERTYFUNCTION", CursorReader::makeSourceSite( cursor ),
                                            "'%#' has both PROPERTY() and FUNCTION(). A method is either a value accessor (PROPERTY) or a callable (FUNCTION).",
                                            TypeSpelling::joinScope( _pType->_fullyQualifiedName, spelling ) );
                    _bHasError = SW_TRUE;
                    return;
                }
                collectAccessorProperty( cursor, propertySpelling );
                return;
            }
            collectMethod( cursor, functionSpelling );
            return;
        }

        // 멤버 함수 템플릿은 인자 타입이 정해지지 않아 등록할 수 없다. 클래스 템플릿과 같이 생성 오류다(건너뛰면 적은 FUNCTION 이 조용히 사라진다).
        if ( cursorKind == CXCursor_FunctionTemplate && functionSpelling.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.FUNCTIONMemberFunctionTemplate", CursorReader::makeSourceSite( cursor ), "FUNCTION on a member function template is not supported: %#",
                                    TypeSpelling::joinScope( _pType->_fullyQualifiedName, spelling ) );
            _bHasError = SW_TRUE;
        }
    }

    bool MemberCollector::isDerivedFromComponent( const CXCursor cursor, const ParserConfig& config )
    {
        return MemberCollectorInternal::isDerivedFromAny( cursor, config._listComponentBaseType );
    }

    void MemberCollector::validate( const CXCursor recordCursor )
    {
        // 모두 돈다 — 한 번의 실행이 그 타입의 오류를 모두 알린다.
        if ( DeclarationValidator::validateMemberFunctions( *_pType, _listMethodSignature ) == false )
            _bHasError = SW_TRUE;
        if ( DeclarationValidator::validatePropertyFlags( *_pType ) == false )
            _bHasError = SW_TRUE;
        if ( DeclarationValidator::validatePropertyRedirects( *_pType ) == false )
            _bHasError = SW_TRUE;
        if ( DeclarationValidator::validateBusBodyExport( *_pType, _bBusBody == SW_TRUE, _bExported == SW_TRUE, _pSession->_bModuleLocal ) == false )
            _bHasError = SW_TRUE;
        if ( DeclarationValidator::validateTickMode( *_pType ) == false )
            _bHasError = SW_TRUE;
        if ( DeclarationValidator::validateValueType( *_pType ) == false )
            _bHasError = SW_TRUE;
        DevEntryOwner owner = DevEntryOwner::Other;
        if ( isDerivedFromComponent( recordCursor, _pSession->_config ) )
            owner = DevEntryOwner::Component;
        else if ( MemberCollectorInternal::isDerivedFromAny( recordCursor, _pSession->_config._listSubsystemBaseType ) )
            owner = DevEntryOwner::Subsystem;
        else if ( MemberCollectorInternal::isDerivedFromAny( recordCursor, _pSession->_config._listDevEntryExtensionBaseType ) )
            owner = DevEntryOwner::Extension;
        if ( DeclarationValidator::validateDevEntries( *_pType, owner, _subsystemName ) == false )
            _bHasError = SW_TRUE;
        if ( validateInterfaces() == false )
            _bHasError = SW_TRUE;
        if ( validateDevMethods() == false )
            _bHasError = SW_TRUE;
        if ( validateStateDeclarations( recordCursor ) == false )
            _bHasError = SW_TRUE;
        if ( _bHasError == SW_FALSE )
            collectDevProperties( recordCursor );
    }

    void MemberCollector::collectDevProperties( const CXCursor recordCursor )
    {
        // 개발 전용 형식은 값을 보이려고 단 표지라 선언 없는 멤버도 칸이 된다 — 멤버마다 `PROPERTY( NoSave )` 를 적지 않는다.
        const auto isDevProperty = [bDevReflect = _pType->_bDevReflect]( const CollectedField& field )
        {
            const bool bUndeclaredValue = bDevReflect && field._declaration == StateDeclaration::None && field._bUnusedBits == false && field._name.empty() == false;
            return bUndeclaredValue || field._declaration == StateDeclaration::Custom || field._declaration == StateDeclaration::NoSave;
        };
        if ( ContainerUtil::containsIf( _listMember, isDevProperty ) == false )
            return;
        vector<string> listBaseFieldName;
        MemberCollectorInternal::collectBaseFieldNames( recordCursor, listBaseFieldName );
        const ParserSession& session = *_pSession;
        for ( const CollectedField& field : _listMember )
        {
            if ( isDevProperty( field ) == false )
                continue;
            const DevPropertyCategory category = classifyDevProperty( field, listBaseFieldName );
            if ( category == DevPropertyCategory::None )
                continue;

            const CXType       fieldType = PropertyResolver::resolvePropertyAlias( field._type, session );
            ParsedPropertyInfo prop;
            prop._memberName = field._name;
            prop._ownerPath  = field._ownerPath;
            prop._name       = field._name;
            string resolvedSpelling;
            (void)PropertyResolver::tryResolveAliasSpelling( field._type, session, resolvedSpelling ); // 벗겼든 아니든 표기를 쓴다
            prop._typeName    = session._typeNameMap.normalize( resolvedSpelling );
            prop._bIsBitField = clang_Cursor_isBitField( field._cursor ) != 0 ? SW_TRUE : SW_FALSE;
            prop._bNoSave     = true; // 병합 목록 밖이라 칸 걷기가 보지 않지만, 칸 하나를 직렬화기에 넘겨도 싣지 않게 표시해 둔다
            // 자리만 든 칸은 컨테이너 정보를 읽지 않는다 — 원소가 반사 형식이 아니어도(반사 안 된 구조체의 vector) 칸이 된다.
            if ( category == DevPropertyCategory::Value && PropertyResolver::fillContainerDetails( prop, fieldType, session ) == false )
                continue;
            // 개발 화면은 값 형식 묶음(`DevValueTypeOf`)으로 읽는다 — 원소까지 읽히는 형식에만 낸다. 비트 필드는 주소가 없어 값으로 읽는다.
            string     missingMarkerType;
            const bool bValueType = prop._bIsBitField == SW_FALSE && LayoutTypeAnalyzer::isDevStateReadable( field._type, session, missingMarkerType );
            prop._bDevValueType   = bValueType ? SW_TRUE : SW_FALSE;
            LayoutTypeAnalyzer::fillLayoutSchemaFacts( field._cursor, fieldType, prop, session );
            _pType->_listDevProperty.push_back( std::move( prop ) );
        }
    }

    MemberCollector::DevPropertyCategory MemberCollector::classifyDevProperty( const CollectedField& field, const vector<string>& listBaseFieldName ) const
    {
        const bool bNameTaken = VectorUtil::contains( listBaseFieldName, field._name ) || VectorUtil::contains( _pType->_listRemovedProperty, field._name );
        if ( bNameTaken || _pTokenReader->isSpelledInSource( field._cursor, field._name ) == false )
            return DevPropertyCategory::None;
        const ParserSession& session   = *_pSession;
        const CXType         fieldType = PropertyResolver::resolvePropertyAlias( field._type, session );
        const bool           bValue    = LayoutTypeAnalyzer::isDevPropertyValue( fieldType, session, false );
        if ( clang_Cursor_isBitField( field._cursor ) != 0 )
        {
            // 비트필드는 1 비트 정수 · bool 깃발만 칸이 된다(`collectField` 와 같은 규칙). 자리가 없어 자리만 든 칸도 될 수 없다.
            const bool bFlagBits = clang_getFieldDeclBitWidth( field._cursor ) == 1 && clang_getCanonicalType( fieldType ).kind != CXType_Enum;
            return bValue && bFlagBits ? DevPropertyCategory::Value : DevPropertyCategory::None;
        }
        if ( bValue )
            return DevPropertyCategory::Value;
        return LayoutTypeAnalyzer::isOpaqueDevPropertyValue( fieldType ) ? DevPropertyCategory::Opaque : DevPropertyCategory::None;
    }

    bool MemberCollector::validateStateDeclarations( const CXCursor recordCursor )
    {
        CXFile declarationFile = nullptr;
        clang_getExpansionLocation( clang_getCursorLocation( recordCursor ), &declarationFile, nullptr, nullptr, nullptr );
        const string headerPath = declarationFile != nullptr ? CursorReader::takeString( clang_getFileName( declarationFile ) ) : string{};
        bool         bStateType = isDerivedFromComponent( recordCursor, _pSession->_config );
        for ( const ParsedPropertyInfo& prop : _pType->_listProperty )
        {
            bStateType = bStateType || prop._bRuntimeState || prop._bSaveGame;
        }
        const bool bUndeclaredAllowed = bStateType == false || _pSession->_config.isCheckSkipped( headerPath );
        const bool bSerializer        = bStateType && MemberCollectorInternal::hasStateSerializer( recordCursor );
        // 상태를 싣지 않는 형식의 단독 `NoSave` 는 개발 구성 칸을 내는 선언이다(테스트 · 개발 코드가 `requireCodeProperty` 로 읽는다). 칸이 되지 않는 멤버면 뜻이 없다.
        vector<string> listBaseFieldName;
        if ( bStateType == false )
            MemberCollectorInternal::collectBaseFieldNames( recordCursor, listBaseFieldName );
        bool bValid = true;
        for ( const CollectedField& field : _listMember )
        {
            const string owner        = TypeSpelling::joinScope( _pType->_fullyQualifiedName, field._name );
            const bool   bMarked      = field._declaration == StateDeclaration::Custom || field._declaration == StateDeclaration::NoSave;
            const bool   bDevProperty = bStateType == false && field._declaration == StateDeclaration::NoSave && classifyDevProperty( field, listBaseFieldName ) != DevPropertyCategory::None;
            const bool   bUnused      = bMarked && bStateType == false && bDevProperty == false;
            if ( bUnused )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORStateDeclarationUnused", _pType->_site,
                                        "'%#' writes PROPERTY( CustomSave ) alone, or PROPERTY( NoSave ) alone on a member that cannot be a dev-build property (reference, const, C array, "
                                        "bit field wider than 1 bit, name of a base member or RemovedField), but '%#' is neither a component nor a type with RuntimeState / SaveGame "
                                        "properties - remove it (a NoSave value read through reflection also names its use: ReadOnly, Watch, Inspector ...).",
                                        owner, _pType->_fullyQualifiedName );
                bValid = false;
                continue;
            }
            if ( field._declaration == StateDeclaration::Custom && bSerializer == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORCustomSaveWithoutSerializer", _pType->_site,
                                        "PROPERTY( CustomSave ) on '%#' - neither '%#' nor a base declares serializeState / serializeGameState, so nothing carries the value.", owner,
                                        _pType->_fullyQualifiedName );
                bValid = false;
                continue;
            }
            // 손으로 싣는 값은 배포에 칸이 없어 개발 화면 말고는 볼 길이 없다 — 형식에 표지가 없으면 그 화면에서도 조용히 빠진다.
            string     missingMarkerType;
            const bool bHiddenType = field._declaration == StateDeclaration::Custom && bUndeclaredAllowed == false &&
                                     LayoutTypeAnalyzer::isDevStateReadable( field._type, *_pSession, missingMarkerType ) == false && missingMarkerType.empty() == false;
            if ( bHiddenType )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORCustomSaveTypeNotReflected", _pType->_site,
                                        "PROPERTY( CustomSave ) on '%#' holds '%#', which development tools cannot read. Write REFLECT( DevReflect ) before the type and REFLECT_BODY( DevReflect ) in it "
                                        "(ENUM() for an enum), and include the header that defines it.",
                                        owner, missingMarkerType );
                bValid = false;
                continue;
            }
            const bool bValueDeclared = field._declaration == StateDeclaration::Property || field._declaration == StateDeclaration::Interface || field._declaration == StateDeclaration::Flatten;
            const bool bDeclared      = bUndeclaredAllowed || bMarked || bValueDeclared;
            // 남는 비트(`[[maybe_unused]]` 비트 필드)는 값이 아니다.
            const bool bWithoutValue = field._bUnusedBits || MemberCollectorInternal::hasStateValue( field._type ) == false;
            if ( bDeclared || bWithoutValue )
                continue;
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORStateUndeclared", _pType->_site,
                                    "'%#' has no state declaration - a value the game must get back (save, streaming, rollback, hot reload; also a value the rules write after a tick "
                                    "and the next tick reads) is PROPERTY( RuntimeState ), or PROPERTY( CustomSave ) when serializeState must carry it by hand "
                                    "(definition pointer <-> id, read after the owner re-initializes, grid resize, world origin rebasing); "
                                    "a value the next tick rewrites before reading (cache, per-frame scratch, handle) is PROPERTY( NoSave ).",
                                    owner );
            bValid = false;
        }
        return bValid;
    }

    bool MemberCollector::validateInterfaces()
    {
        bool bValid = true;
        if ( _pType->_bInterface )
        {
            // 상태가 붙으면 인터페이스가 아니다(`I` 붙은 상태 베이스가 다시 생기지 않게) — 생성 코드의 `static_assert` 보다 먼저 고칠 자리를 말한다.
            if ( _listMember.empty() == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceHasState", _pType->_site,
                                        "REFLECT( Interface ) '%#' has a data member '%#' - an interface is pure virtual functions only; move the state to the implementing component.",
                                        _pType->_fullyQualifiedName, _listMember.front()._name );
                bValid = false;
            }
            if ( _pType->_baseCount != 0 )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceHasBase", _pType->_site,
                                        "REFLECT( Interface ) '%#' has a base '%#' - an interface stands alone; export each interface with its own PROPERTY( Interface ) port.",
                                        _pType->_fullyQualifiedName, _pType->_parentFullyQualifiedName );
                bValid = false;
            }
            if ( _pType->_listInterfaceExport.empty() == false )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceExports", _pType->_site,
                                        "REFLECT( Interface ) '%#' has PROPERTY( Interface ) - only components export interfaces through port members.", _pType->_fullyQualifiedName );
                bValid = false;
            }
            return bValid;
        }
        for ( size_t index = 0; index < _pType->_listInterfaceExport.size(); ++index )
        {
            ParsedTypeInfo::InterfaceExport& entry = _pType->_listInterfaceExport[index];
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( _pType->_listInterfaceExport[earlier]._interfaceSpelling == entry._interfaceSpelling )
                {
                    SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfaceExportedTwice", _pType->_site,
                                            "'%#' exports interface '%#' twice - keep one PROPERTY( Interface ) port per interface.", _pType->_fullyQualifiedName,
                                            entry._interfaceSpelling );
                    bValid = false;
                }
            }
            const CollectedField* pField = nullptr;
            for ( const CollectedField& field : _listMember )
            {
                if ( field._name == entry._portMember )
                    pField = &field;
            }
            // 포트 멤버를 못 찾으면 빈 이름이라 아래 오류로 간다
            entry._interfaceFullyQualifiedName = pField != nullptr ? MemberCollectorInternal::findPortInterface( pField->_type, entry._interfaceSpelling ) : string{};
            if ( entry._interfaceFullyQualifiedName.empty() )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORInterfacePortBase", _pType->_site,
                                        "port '%#' of '%#' does not derive from interface '%#' - make the port type a 'struct ...Port final : %#' (use the port template of the interface header, e.g. 'XxxPort<Owner>').", entry._portMember,
                                        _pType->_fullyQualifiedName, entry._interfaceSpelling, entry._interfaceSpelling );
                bValid = false;
            }
        }
        return bValid;
    }
} // namespace sw
