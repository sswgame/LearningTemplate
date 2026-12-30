#include "pch.h"

#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    namespace
    {
        /** @brief 필드 값이 생성 코드의 어디로 가는지입니다(PredefinedAnnotationField.xxx 의 Emit 열). */
        enum class AnnotationEmit : uint8
        {
            Display, ///< Editor 와 같은 자리에 쓰는 표시 메타 — 어느 멤버(이벤트 포함)에나 붙는다
            Editor,  ///< 개발 전용 단위(`<이름>.gen.meta.cpp`)의 에디터 메타데이터 줄(엔진 `EditorMetadataRowTable::Row`)
            Runtime, ///< 등록 단위(.gen.cpp)의 런타임 메타데이터 칸(엔진 `PropertyMetadataFlag` · `PropertyDesc::MetadataDesc::Text` · `FunctionMetadataFlag`)
            Manual,  ///< CodeGenerator 가 직접 쓴다(템플릿 변수 · 별칭 등록 · 범위처럼 메타데이터 멤버가 아닌 자리)
        };

        /** @brief 필드가 받는 값의 종류입니다(표의 Type 칸, 멤버 형식은 `AnnotationFieldType` 의 같은 이름). 토큰의 꼴(단독 · `키 = 값`)과 읽는 법을 정합니다. */
        enum class AnnotationValueType : uint8
        {
            Flag,
            Text,
            Name,
            OptionalText,
            Number,
            InspectorMode,
            CustomMeta,
            NameList,
            RedirectList,
            Range,
            Count,
            NetRole,
            Expression,
        };

        /** @brief 필드 한 줄입니다. 모든 칸이 `.xxx` 의 한 줄에서 만들어집니다. */
        template <typename TParsed>
        struct AnnotationField
        {
            string_view _id; ///< 소스에 적는 키 철자(`PredefinedAnnotationField.xxx` 의 Key)
            /** @brief 생성 코드가 칸을 고르는 이름입니다 — 런타임 글은 멤버 포인터(`PropertyMetadata::_x`)라 멤버 이름, 나머지(깃발 비트 · 에디터 줄의 칸)는 키 철자다. */
            string_view _outputName;
            /** @brief 토큰 값을 대상에 넣습니다. 단독 토큰이면 값은 빈 문자열입니다(깃발로는 참). */
            void ( *_pApply )( TParsed& target, string_view value ){ nullptr };
            /** @brief 값을 @p outOutput 에 모읍니다(값이 없으면 아무것도 안 모읍니다). */
            void ( *_pCollect )( AnnotationOutput& outOutput, string_view name, const TParsed& parsed ){ nullptr };
            AnnotationValueType _value{ AnnotationValueType::Flag };
            AnnotationEmit      _emit{ AnnotationEmit::Display };
        };

        /** @brief 한 스코프(REFLECT · ENUM · PROPERTY · FUNCTION)의 애노테이션 계약과 필드 표입니다. */
        template <typename TParsed>
        struct AnnotationScope
        {
            const ReflectAnnotationDesc*    _pDesc; ///< 매크로 · 애노테이션 접두사 · 에디터 칸 열거 이름
            const AnnotationField<TParsed>* _pField;
            uint32                          _fieldCount;

            const AnnotationField<TParsed>* begin() const noexcept { return _pField; }
            const AnnotationField<TParsed>* end() const noexcept { return _pField + _fieldCount; }

            /** @brief 키 철자로 줄을 찾습니다. 없으면 nullptr 입니다. */
            const AnnotationField<TParsed>* findField( const string_view id ) const noexcept
            {
                for ( const AnnotationField<TParsed>& field : *this )
                {
                    if ( field._id == id )
                        return &field;
                }
                return nullptr;
            }
        };

        struct AnnotationLookupInternal
        {
            // ------------------------------------------------------------------------------
            // A) 읽기 — 표의 Type 칸마다 한 갈래
            // ------------------------------------------------------------------------------
            /** @brief 목록 값(`"A, B; C"`)을 쉼표 · 세미콜론으로 나눈 조각입니다. 앞뒤 공백을 떼고 빈 조각은 버립니다. */
            static vector<string_view> splitList( const string_view value ) { return StringUtil::split( value, ",;", StringUtil::kSplitTrimDropEmpty ); }

            /** @brief @p text 를 첫 @p separator 에서 (앞, 뒤)로 나눠 붙입니다. 구분자가 없으면 뒤는 @p missingSecond 입니다. */
            static void appendPair( vector<pair<string, string>>& outList, const string_view text, const utf8 separator, const string_view missingSecond )
            {
                const size_t position = text.find( separator );
                if ( position == string_view::npos )
                    outList.emplace_back( string( text ), string( missingSecond ) );
                else
                    outList.emplace_back( string( StringUtil::trim( text.substr( 0, position ) ) ), string( StringUtil::trim( text.substr( position + 1 ) ) ) );
            }

            /**
             * @brief 토큰 값을 멤버에 넣습니다. 꼴이 틀린 값은 `apply` 가 이미 거절했습니다. 목록은 붙이고, 나머지는 덮어씁니다.
             * @details 멤버 형식은 `AnnotationFieldType` 의 같은 이름이 정한다. 형식이 같아도 읽는 법이 다른 종류(`CustomMeta` · `RedirectList`)가 있어 형식이 아니라 표의 낱말로 가른다.
             */
            template <AnnotationValueType kType, typename TMember>
            static void applyValue( TMember& outMember, const string_view value )
            {
                if constexpr ( kType == AnnotationValueType::Flag )
                {
                    // 값을 적지 않은 단독 토큰(`ReadOnly`)은 켠다는 뜻이다. `X = false` 는 끈다.
                    outMember = true;
                    if ( value.empty() == false && StringUtil::tryParseBool( value, outMember ) == false )
                        FatalFormat::reportFatalError( "애노테이션 불리언 값 '%#' 은 apply 가 먼저 거절해야 한다", value );
                }
                else if constexpr ( kType == AnnotationValueType::Number )
                {
                    float32 number{ 0.0f };
                    if ( StringUtil::parseFloat( value, number ) )
                        outMember = number;
                }
                else if constexpr ( kType == AnnotationValueType::CustomMeta )
                {
                    // `Key=Value, Key2` — 값이 없는 키는 "1" 이다. 키가 빈 조각(`=1`)은 버린다.
                    for ( const string_view token : splitList( value ) )
                    {
                        if ( StringUtil::trim( token.substr( 0, token.find( '=' ) ) ).empty() == false )
                            appendPair( outMember, token, '=', "1" );
                    }
                }
                else if constexpr ( kType == AnnotationValueType::NameList )
                {
                    for ( const string_view token : splitList( value ) )
                    {
                        outMember.emplace_back( token );
                    }
                }
                else if constexpr ( kType == AnnotationValueType::RedirectList )
                {
                    // 꼴이 틀린 항목도 빈 칸을 남겨 붙인다. 여기서 버리면 선언한 리다이렉트가 말없이 사라진다 — 꼴과 대상은 `DeclarationValidator` 가 열거자 목록과 함께 검사한다.
                    for ( const string_view token : splitList( value ) )
                    {
                        appendPair( outMember, token, ':', {} );
                    }
                }
                else if constexpr ( kType == AnnotationValueType::Range )
                {
                    // 글은 늘 남긴다(레이아웃 스키마가 읽는다). 숫자 하나면 그 값도 든다.
                    outMember       = AnnotationFieldType::Range{};
                    outMember._text = string( StringUtil::trim( value ) );
                    float32 number{ 0.0f };
                    if ( StringUtil::parseFloat( value, number ) )
                        outMember._number = number;
                }
                else if constexpr ( kType == AnnotationValueType::Count )
                {
                    const string_view trimmed = StringUtil::trim( value );
                    uint64            count{ 0 };
                    outMember = AnnotationFieldType::Count{};
                    if ( StringUtil::parseUint64( trimmed, count ) )
                        outMember._value = static_cast<uint32>( count );
                    else
                        outMember._constantName = string( trimmed );
                }
                else if constexpr ( kType == AnnotationValueType::NetRole )
                {
                    FunctionNetRole role = FunctionNetRole::Local; // 역할은 토큰 자체가 값이다(`FUNCTION( Server )` → "Server")
                    if ( tryParseFunctionNetRole( value, role ) )
                        outMember = role;
                }
                else
                {
                    outMember = string( value );
                }
            }

            // ------------------------------------------------------------------------------
            // B) 코드젠 — 표의 Type 칸마다 한 갈래
            // ------------------------------------------------------------------------------
            /** @brief 개발 전용 단위(`<이름>.gen.meta.cpp`)에 쓰는 에디터 메타데이터 줄인지 봅니다(Display · Editor). */
            static constexpr bool isEditorBlock( const AnnotationEmit emit ) { return emit == AnnotationEmit::Display || emit == AnnotationEmit::Editor; }

            /** @brief 적은 값을 종류에 맞는 목록에 모읍니다. 목록 · 범위 · 개수 · 넷 역할 · C++ 식은 Manual 줄에만 쓰므로 모으지 않습니다(에디터 줄로 적으면 `EditorFieldType` 에 없는 이름이라 엔진이 컴파일되지 않는다). */
            template <AnnotationValueType kType, typename TMember>
            static void collectValue( AnnotationOutput& outOutput, [[maybe_unused]] const string_view name, [[maybe_unused]] const TMember& member )
            {
                constexpr bool bNameOrText = kType == AnnotationValueType::Text || kType == AnnotationValueType::Name;
                if constexpr ( kType == AnnotationValueType::Flag )
                {
                    if ( member )
                        outOutput._listFlag.emplace_back( name );
                }
                else if constexpr ( bNameOrText || kType == AnnotationValueType::InspectorMode )
                {
                    if ( member.empty() == false )
                        outOutput._listText.emplace_back( string( name ), member );
                }
                else if constexpr ( kType == AnnotationValueType::OptionalText )
                {
                    if ( member.has_value() )
                        outOutput._listText.emplace_back( string( name ), *member );
                }
                else if constexpr ( kType == AnnotationValueType::Number )
                {
                    if ( member.has_value() )
                        outOutput._listNumber.emplace_back( string( name ), *member );
                }
                else if constexpr ( kType == AnnotationValueType::CustomMeta )
                {
                    outOutput._listCustomMeta.insert( outOutput._listCustomMeta.end(), member.begin(), member.end() );
                }
            }

            /** @brief 식별자 글을 FunctionNetRole 로 읽습니다. 소스 철자를 읽는 일은 파서만 한다(런타임 헤더에는 열거와 `toString` 만 둔다). */
            [[nodiscard]] static constexpr bool tryParseFunctionNetRole( const string_view spelling, FunctionNetRole& outRole ) noexcept
            {
#define REGISTER_FUNCTION_NET_ROLE( Name ) \
    if ( spelling == #Name )               \
    {                                      \
        outRole = FunctionNetRole::Name;   \
        return true;                       \
    }
#include "Core/ReflectionSchema/PredefinedFunctionNetRole.xxx"

#undef REGISTER_FUNCTION_NET_ROLE
                return false;
            }

            /** @brief @p spelling 을 읽으면 @p expected 가 되는지 봅니다(아래 static_assert 의 자체 검사). */
            static constexpr bool isParsedAs( const string_view spelling, const FunctionNetRole expected ) noexcept
            {
                FunctionNetRole role = FunctionNetRole::Local;
                return tryParseFunctionNetRole( spelling, role ) && role == expected;
            }

            // ------------------------------------------------------------------------------
            // C) 토큰 값의 꼴 검증
            // ------------------------------------------------------------------------------
            /**
             * @brief `key="value"` 또는 `key=value` 형태의 단일 토큰에서 따옴표를 고려하여 값 문자열을 추출합니다.
             */
            static string parseAnnotationStringValue( string_view token, size_t equalsPosition )
            {
                string value; // 반환은 모두 이 객체다(복사 없이 돌려준다)
                size_t valueStart = equalsPosition + 1;
                while ( valueStart < token.size() )
                {
                    const bool bBlank = token[valueStart] == ' ' || token[valueStart] == '\t';
                    if ( bBlank == false )
                        break;
                    ++valueStart;
                }

                if ( valueStart >= token.size() )
                    return value;

                if ( token[valueStart] == '"' )
                {
                    // 따옴표 안의 이스케이프를 푼다(`\"` · `\\` · `\n` · `\t` · `\r`) — 첫 안쪽 따옴표에서 값을 끝내면
                    // `Tooltip = "Say \"hi\""` 가 `Say \` 로 조용히 잘린다. 생성기는 값을 다시 C++ 문자열로 이스케이프한다(`CodeEmit::escapeCppString`).
                    for ( size_t charIndex = valueStart + 1; charIndex < token.size(); ++charIndex )
                    {
                        const utf8 character = token[charIndex];
                        if ( character == '"' )
                            return value;
                        if ( character == '\\' && charIndex + 1 < token.size() )
                        {
                            const utf8 escaped = token[++charIndex];
                            value.push_back( escaped == 'n' ? '\n' : escaped == 't' ? '\t'
                                                                 : escaped == 'r'   ? '\r'
                                                                                    : escaped );
                            continue;
                        }
                        value.push_back( character );
                    }
                    value.clear(); // 닫는 따옴표가 없다
                    return value;
                }

                size_t valueEnd = valueStart;
                while ( valueEnd < token.size() )
                {
                    const utf8 character = token[valueEnd];
                    if ( character == ' ' || character == '\t' )
                        break;
                    ++valueEnd;
                }
                value.assign( token.data() + valueStart, valueEnd - valueStart );
                return value;
            }

            /**
             * @brief 따옴표 없는 값이 공백으로 갈라졌는지 봅니다(`Units = m / s`).
             * @details 따옴표 없는 값은 첫 공백에서 끝나므로 뒷조각이 조용히 버려진다 — clang-format 은 `m/s` 를 `m / s` 로 띄우고, 그러면 `m` 이 단위 표를 통과한다.
             */
            static bool isUnquotedValueSplit( const string_view token, const size_t equalsPosition ) noexcept
            {
                const string_view value = StringUtil::trim( token.substr( equalsPosition + 1 ) );
                if ( value.empty() || value.front() == '"' )
                    return false;
                return value.find_first_of( " \t" ) != string_view::npos;
            }

            /**
             * @brief `MaxCount` 값의 꼴입니다. 1 이상의 32 비트 정수이거나, C++ 정수 상수 이름(`kMaxSlotCount`, `LedgerConstant::kMaxMemoSize`)이어야 합니다.
             * @details 실수는 읽어 반올림하지 않습니다. 이름이 가리키는 상수가 있는지 · 값이 범위 안인지는 선언을 아는 `AstVisitor` 가 봅니다.
             */
            static bool isCountValue( const string_view value )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) )
                    return 1 <= parsed && parsed <= static_cast<uint64>( std::numeric_limits<uint32>::max() );
                return TypeSpelling::isScopedIdentifier( trimmed );
            }

            /**
             * @brief `Min` · `Max` 값의 꼴입니다. 쉼표로 나눈 항마다 숫자 · 필드 이름(`-_halfSize`) · 상수 이름(`kMaxLevel`, `Ns::kMaxLevel`) 중 하나여야 합니다.
             * @details `0.5f` 처럼 C++ 습관의 접미사가 붙은 숫자는 어느 꼴도 아니라 거절합니다(조용히 0 이 되지 않게).
             */
            static bool isRangeExpression( const string_view value )
            {
                const vector<AnnotationFieldType::Range::Term> listTerm = AnnotationFieldType::Range::splitTerms( value );
                for ( const AnnotationFieldType::Range::Term& term : listTerm )
                {
                    if ( term._type == AnnotationFieldType::Range::Term::Type::Invalid )
                        return false;
                }
                return listTerm.empty() == false;
            }
        };

        // 철자 읽기는 표(.xxx)가 정한다. 맞는 철자는 그 값으로, 모르는 철자는 실패로 읽는지 파서 빌드가 본다.
        static_assert( AnnotationLookupInternal::isParsedAs( "Server", FunctionNetRole::Server ) && AnnotationLookupInternal::isParsedAs( "Client", FunctionNetRole::Client ) );
        static_assert( AnnotationLookupInternal::isParsedAs( "InvalidRole", FunctionNetRole::Local ) == false );

        // ------------------------------------------------------------------------------
        // 필드 표 — PredefinedAnnotationField.xxx 를 스코프마다 한 번씩 전개한다. 표가 정의하지 않은 스코프의 줄을 비우고 매크로도 스스로 지운다.
        // ------------------------------------------------------------------------------
#define SW_ANNOTATION_ROW( TParsed, Key, Type, Member, Emit )                                                                                                                              \
    { #Key, AnnotationEmit::Emit == AnnotationEmit::Runtime && AnnotationValueType::Type != AnnotationValueType::Flag ? #Member : #Key,                                                    \
      []( TParsed& target, string_view value ) { AnnotationLookupInternal::applyValue<AnnotationValueType::Type>( target.Member, value ); },                                               \
      []( AnnotationOutput& outOutput, string_view name, const TParsed& parsed ) { AnnotationLookupInternal::collectValue<AnnotationValueType::Type>( outOutput, name, parsed.Member ); }, \
      AnnotationValueType::Type, AnnotationEmit::Emit },

        constexpr AnnotationField<ParsedTypeInfo> kArrReflectRow[] = {
#define REGISTER_REFLECT_FIELD( Key, Type, Member, Emit ) SW_ANNOTATION_ROW( ParsedTypeInfo, Key, Type, Member, Emit )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
        constexpr AnnotationField<ParsedEnumInfo> kArrEnumRow[] = {
#define REGISTER_ENUM_FIELD( Key, Type, Member, Emit ) SW_ANNOTATION_ROW( ParsedEnumInfo, Key, Type, Member, Emit )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
        constexpr AnnotationField<ParsedPropertyInfo> kArrPropertyRow[] = {
#define REGISTER_PROPERTY_FIELD( Key, Type, Member, Emit ) SW_ANNOTATION_ROW( ParsedPropertyInfo, Key, Type, Member, Emit )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
        constexpr AnnotationField<ParsedFunctionInfo> kArrFunctionRow[] = {
#define REGISTER_FUNCTION_FIELD( Key, Type, Member, Emit ) SW_ANNOTATION_ROW( ParsedFunctionInfo, Key, Type, Member, Emit )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
        constexpr AnnotationField<ParsedEnumeratorInfo> kArrEnumeratorRow[] = {
#define REGISTER_ENUMERATOR_FIELD( Key, Type, Member, Emit ) SW_ANNOTATION_ROW( ParsedEnumeratorInfo, Key, Type, Member, Emit )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_ROW

        /** @brief 표의 Runtime 줄이 모두 @p arrType 의 값 종류인지 봅니다. 생성 코드의 상수 표가 실을 칸이 없는 값은 조용히 빠지지 않고 여기서 멈춘다. */
        template <typename TParsed, size_t N, size_t TypeCount>
        constexpr bool hasOnlyRuntimeTypes( const AnnotationField<TParsed> ( &arrRow )[N], const AnnotationValueType ( &arrType )[TypeCount] )
        {
            for ( const AnnotationField<TParsed>& field : arrRow )
            {
                bool bCarried = field._emit != AnnotationEmit::Runtime;
                for ( const AnnotationValueType type : arrType )
                {
                    bCarried = bCarried || field._value == type;
                }
                if ( bCarried == false )
                    return false;
            }
            return true;
        }

        /** @brief 표에 Runtime 줄이 없는지 봅니다 — 타입 · 열거형 · 열거자의 서술자는 애노테이션 표에서 오는 런타임 칸이 없다. */
        template <typename TParsed, size_t N>
        constexpr bool hasNoRuntimeField( const AnnotationField<TParsed> ( &arrRow )[N] )
        {
            for ( const AnnotationField<TParsed>& field : arrRow )
            {
                if ( field._emit == AnnotationEmit::Runtime )
                    return false;
            }
            return true;
        }

        constexpr AnnotationValueType kArrPropertyRuntimeType[] = { AnnotationValueType::Flag, AnnotationValueType::Text, AnnotationValueType::Name };
        constexpr AnnotationValueType kArrFunctionRuntimeType[] = { AnnotationValueType::Flag };
        static_assert( hasOnlyRuntimeTypes( kArrPropertyRow, kArrPropertyRuntimeType ), "PropertyDesc::MetadataDesc takes flags and texts only from the table - add a column before adding a Runtime PROPERTY row" );
        static_assert( hasOnlyRuntimeTypes( kArrFunctionRow, kArrFunctionRuntimeType ), "FunctionMetadataValues takes flags only from the table - add a column before adding a Runtime FUNCTION row" );
        static_assert( hasNoRuntimeField( kArrReflectRow ) && hasNoRuntimeField( kArrEnumRow ) && hasNoRuntimeField( kArrEnumeratorRow ),
                       "REFLECT, ENUM and ENUMERATOR rows are Display, Editor or Manual - the type and enum descriptors have no runtime annotation column" );

        /** @brief 수집 DTO 형식의 스코프입니다. 아래 다섯 DTO 만 채운다(명시적 인스턴스화도 그 다섯뿐이다). */
        template <typename TParsed>
        constexpr AnnotationScope<TParsed> kAnnotationScope{};
        template <>
        constexpr AnnotationScope<ParsedTypeInfo> kAnnotationScope<ParsedTypeInfo>{
            &annotation::kReflect, kArrReflectRow, static_cast<uint32>( SW_COUNT_OF( kArrReflectRow ) ) };
        template <>
        constexpr AnnotationScope<ParsedEnumInfo> kAnnotationScope<ParsedEnumInfo>{
            &annotation::kEnum, kArrEnumRow, static_cast<uint32>( SW_COUNT_OF( kArrEnumRow ) ) };
        template <>
        constexpr AnnotationScope<ParsedPropertyInfo> kAnnotationScope<ParsedPropertyInfo>{
            &annotation::kProperty, kArrPropertyRow, static_cast<uint32>( SW_COUNT_OF( kArrPropertyRow ) ) };
        template <>
        constexpr AnnotationScope<ParsedFunctionInfo> kAnnotationScope<ParsedFunctionInfo>{
            &annotation::kFunction, kArrFunctionRow, static_cast<uint32>( SW_COUNT_OF( kArrFunctionRow ) ) };
        template <>
        constexpr AnnotationScope<ParsedEnumeratorInfo> kAnnotationScope<ParsedEnumeratorInfo>{
            &annotation::kEnumerator, kArrEnumeratorRow, static_cast<uint32>( SW_COUNT_OF( kArrEnumeratorRow ) ) };
    } // namespace

    template <typename TParsed>
    AnnotationOutput AnnotationOutput::collectRuntime( const TParsed& parsed )
    {
        AnnotationOutput output;
        output._pFieldEnum = kAnnotationScope<TParsed>._pDesc->_pFieldEnum;
        for ( const AnnotationField<TParsed>& field : kAnnotationScope<TParsed> )
        {
            if ( field._emit == AnnotationEmit::Runtime )
                field._pCollect( output, field._outputName, parsed );
        }
        return output;
    }

    template <typename TParsed>
    AnnotationOutput AnnotationOutput::collectEditor( const TParsed& parsed )
    {
        AnnotationOutput output;
        output._pFieldEnum = kAnnotationScope<TParsed>._pDesc->_pFieldEnum;
        for ( const AnnotationField<TParsed>& field : kAnnotationScope<TParsed> )
        {
            if ( AnnotationLookupInternal::isEditorBlock( field._emit ) )
                field._pCollect( output, field._outputName, parsed );
        }
        return output;
    }

    template AnnotationOutput AnnotationOutput::collectRuntime<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    template AnnotationOutput AnnotationOutput::collectRuntime<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    template AnnotationOutput AnnotationOutput::collectEditor<ParsedTypeInfo>( const ParsedTypeInfo& );
    template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumInfo>( const ParsedEnumInfo& );
    template AnnotationOutput AnnotationOutput::collectEditor<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    template AnnotationOutput AnnotationOutput::collectEditor<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumeratorInfo>( const ParsedEnumeratorInfo& );

    bool AnnotationLookup::canAcceptOnEvent( const string_view propertyFieldID )
    {
        if ( propertyFieldID == "Name" )
            return true;
        const AnnotationField<ParsedPropertyInfo>* pField = kAnnotationScope<ParsedPropertyInfo>.findField( propertyFieldID );
        return pField != nullptr && pField->_emit == AnnotationEmit::Display;
    }

    string AnnotationLookup::makeEventFieldList()
    {
        StringBuilder<constant::buffer::kMax256> text;
        for ( const AnnotationField<ParsedPropertyInfo>& field : kAnnotationScope<ParsedPropertyInfo> )
        {
            if ( field._emit != AnnotationEmit::Display )
                continue;
            text.append( string_view( field._id.data(), field._id.size() ) );
            text.append( ", " );
        }
        text.append( "Name" );
        return text.toString();
    }

    string_view AnnotationLookup::annotationArgumentText( string_view spelling, string_view prefix )
    {
        // 철자는 머리 글로 찾은 것(`CursorReader::findAnnotateAttribute` · `readMarker`)만 온다. 머리가 맨 앞에 없으면 부른 쪽의 잘못이다.
        if ( StringUtil::startsWith( spelling, prefix ) == false )
            FatalFormat::reportFatalError( "애노테이션 '%#' 이 머리 글 '%#' 로 시작하지 않는다 - 머리 글로 찾은 철자만 넘긴다", spelling, prefix );
        return spelling.substr( prefix.size() );
    }

    vector<string> AnnotationLookup::splitAnnotationArgs( string_view args )
    {
        // 따옴표 안의 `\"` 는 따옴표를 닫지 않는다. 닫는 것으로 세면 그 뒤의 쉼표에서 토큰이 갈라진다(뒷조각은 "모르는 토큰").
        // 괄호 안의 쉼표도 값의 일부다(`Data = { 1, 2 }`).
        return StringUtil::splitToStrings( args, ",", { ._bTrim = true, ._bDropEmpty = true, ._quote = '"', ._bQuoteEscape = true, ._bracketPairs = "()[]{}" } );
    }

    /**
     * @details 토큰 하나는 두 꼴입니다 — 단독 토큰 `X`(플래그 · 글이 선택인 줄 · 넷 역할)와 `key = value`. 키 철자가 곧 필드 표(`PredefinedAnnotationField.xxx`)의
     *          줄 이름이고, 그 줄이 값을 넣습니다. 네 스코프가 이 루프 하나를 씁니다(같은 철자가 스코프마다 다르게 동작하지 않게).
     */
    template <typename TParsed>
    void AnnotationLookup::apply( const string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken )
    {
        const AnnotationScope<TParsed>& scope = kAnnotationScope<TParsed>;
        for ( const string& token : splitAnnotationArgs( annotationArgumentText( annotationSpelling, scope._pDesc->_pPrefix ) ) )
        {
            const size_t                    equalsPosition = token.find( '=' );
            const bool                      bBare          = ( equalsPosition == string::npos );
            const AnnotationField<TParsed>* pField         = nullptr;
            string                          valueText; // 이스케이프를 푼 값 — `value` 가 이것을 본다
            string_view                     value;
            if ( bBare )
            {
                // 단독 토큰은 플래그 줄 · 글이 선택인 줄, 아니면 넷 역할 이름이다(`FUNCTION( Server )` 는 NetRole 줄에 "Server" 를 넣는다).
                pField                = scope.findField( token );
                const bool bTakesBare = pField != nullptr && ( pField->_value == AnnotationValueType::Flag || pField->_value == AnnotationValueType::OptionalText );
                if ( bTakesBare == false )
                    pField = nullptr;
                FunctionNetRole role        = FunctionNetRole::Local;
                const bool      bRoleParsed = pField == nullptr && AnnotationLookupInternal::tryParseFunctionNetRole( token, role );
                if ( bRoleParsed && role != FunctionNetRole::Local )
                {
                    pField = scope.findField( annotation::kNetRoleField );
                    value  = token;
                }
            }
            else
            {
                // `키 = 값` — 넷 역할 줄은 키로 적지 않는다(역할 이름이 토큰이다).
                pField = scope.findField( StringUtil::trim( string_view( token.data(), equalsPosition ) ) );
                if ( pField != nullptr && pField->_value == AnnotationValueType::NetRole )
                    pField = nullptr;
                if ( pField != nullptr && pField->_value == AnnotationValueType::Expression )
                {
                    value = StringUtil::trim( string_view( token ).substr( equalsPosition + 1 ) ); // C++ 원문 그대로다. 공백 · 따옴표도 식의 일부다
                }
                else
                {
                    valueText = AnnotationLookupInternal::parseAnnotationStringValue( token, equalsPosition );
                    value     = valueText;
                }
            }

            if ( pField == nullptr )
            {
                outListUnknownToken.push_back( token );
                continue;
            }
            // 숫자를 받는 줄에 숫자가 아닌 값(`Min = 0.5f` · `Max = ten`)은 거절한다(조용히 0 이 되지 않게).
            const utf8* pRejectReason = nullptr;
            float32     number{ 0.0f };
            bool        bFlagValue{ false };
            const bool  bBoolText = bBare == false && pField->_value == AnnotationValueType::Flag;
            if ( pField->_value == AnnotationValueType::Expression )
                pRejectReason = value.empty() ? "value is empty - write a C++ expression" : nullptr;
            else if ( bBare == false && AnnotationLookupInternal::isUnquotedValueSplit( token, equalsPosition ) )
                pRejectReason = "value has spaces - quote it";
            else if ( bBoolText && StringUtil::tryParseBool( value, bFlagValue ) == false )
                pRejectReason = "value is not a boolean (true / false)";
            else if ( pField->_value == AnnotationValueType::Number && StringUtil::parseFloat( value, number ) == false )
                pRejectReason = "value is not a number";
            else if ( pField->_value == AnnotationValueType::Range && AnnotationLookupInternal::isRangeExpression( value ) == false )
                pRejectReason = "value is not a number or a list of numbers and field names";
            else if ( pField->_value == AnnotationValueType::Count && AnnotationLookupInternal::isCountValue( value ) == false )
                pRejectReason = "value is not a whole number of at least 1 or an integer constant name";
            if ( pRejectReason != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (%#)", token, pRejectReason );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            pField->_pApply( target, value );
        }
        if constexpr ( std::is_same_v<TParsed, ParsedPropertyInfo> )
            target.applyDerivedValues();
    }

    template void AnnotationLookup::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );

    void AnnotationLookup::reportUnknownTokens( const ReflectAnnotationDesc& desc, const string_view owner, const string_view site, const vector<string>& listUnknownToken )
    {
        for ( const string& token : listUnknownToken )
        {
            const size_t equalsPosition = token.find( '=' );
            if ( StringUtil::trim( string_view( token ).substr( 0, equalsPosition ) ) == annotation::kRemovedValidateKey )
            {
                SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORValidateKeyRemoved", site,
                                        "%#() on '%#' has '%#', but editor data validation is not an annotation key. Register the check in a development module "
                                        "(EngineDev, GameFrameworkDev or the kit's Dev/ folder) with SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorAutoRegister, ... ) "
                                        "from Foundation/Reflection/DataValidator.h.",
                                        desc._pMacroName, owner, token );
                continue;
            }
            SW_PARSER_LOG_ERROR_AT( "AstVisitor.ERRORUnknownTokenSpellings", site,
                                    "%#() on '%#' has an unknown token '%#'. Keys are listed in PredefinedAnnotationField.xxx [%#]; "
                                    "a free-form editor hint is written Meta = \"Key\" or Meta = \"Key=Value\".",
                                    desc._pMacroName, owner, token, desc._pMacroName );
        }
    }

    template <typename TParsed>
    bool AnnotationLookup::applyAnnotation( const string_view spelling, TParsed& target, const string_view owner, const string_view site )
    {
        vector<string> listUnknownToken;
        apply( spelling, target, listUnknownToken );
        reportUnknownTokens( *kAnnotationScope<TParsed>._pDesc, owner, site, listUnknownToken );
        return listUnknownToken.empty();
    }

    template bool AnnotationLookup::applyAnnotation<ParsedTypeInfo>( string_view, ParsedTypeInfo&, string_view, string_view );
    template bool AnnotationLookup::applyAnnotation<ParsedEnumInfo>( string_view, ParsedEnumInfo&, string_view, string_view );
    template bool AnnotationLookup::applyAnnotation<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, string_view, string_view );
    template bool AnnotationLookup::applyAnnotation<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, string_view, string_view );
    template bool AnnotationLookup::applyAnnotation<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, string_view, string_view );
} // namespace sw
