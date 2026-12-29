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
            Editor,  ///< 개발 전용 단위(`<이름>.gen.meta.cpp`)의 에디터 메타데이터 줄(엔진 `EditorMetadataRowTable::Row::Field`)
            Runtime, ///< 등록 단위(.gen.cpp)의 런타임 메타데이터 칸(엔진 `PropertyMetadataFlag` · `PropertyDesc::MetadataDesc::Text` · `FunctionMetadataFlag`)
            Manual,  ///< CodeGenerator 가 직접 쓴다(템플릿 변수 · 별칭 등록 · 범위처럼 메타데이터 멤버가 아닌 자리)
        };

        /** @brief 필드가 받는 값의 종류입니다. DTO 멤버 타입에서 나오며, 토큰의 꼴(단독 · `키 = 값`)을 정합니다. */
        enum class AnnotationValue : uint8
        {
            Bool,           ///< uint8 비트필드 플래그 ← flag · bool
            String,         ///< string · 목록 ← string
            OptionalString, ///< optional<string> ← flag(빈 글) · string
            Float,          ///< float32 ← float
            NetRole,        ///< FunctionNetRole ← netrole
            Range,          ///< ParsedPropertyInfo::RangeExpr ← float. 숫자 하나, 또는 숫자 · 필드 이름(`-_halfSize`)을 쉼표로 나눈 목록입니다
            Count,          ///< uint32 ← count. 1 이상의 정수입니다
        };

        /** @brief 필드 한 줄입니다. 함수 포인터 둘은 `.xxx` 의 한 줄에서 만들어집니다. */
        template <typename TParsed>
        struct AnnotationField
        {
            string_view _id; ///< 소스에 적는 키 철자(`PredefinedAnnotationField.xxx` 의 Key)
            /** @brief 토큰 값을 대상에 넣습니다. 단독 토큰이면 값은 빈 문자열입니다(bool 로는 참). */
            void ( *_pApply )( TParsed& target, string_view value ){ nullptr };
            /** @brief 값을 @p outOutput 에 모읍니다(값이 없으면 아무것도 안 모읍니다). Manual 이면 nullptr 입니다. */
            void ( *_pCollect )( AnnotationOutput& outOutput, const TParsed& parsed ){ nullptr };
            AnnotationValue _value{ AnnotationValue::Bool };
            AnnotationEmit  _emit{ AnnotationEmit::Display };
        };

        /** @brief 한 스코프(REFLECT · ENUM · PROPERTY · FUNCTION)의 애노테이션 계약과 필드 표입니다. */
        template <typename TParsed>
        struct AnnotationScope
        {
            const ReflectAnnotationDesc*    _pDesc; ///< 매크로 · 애노테이션 접두사 · 스코프 이름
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
            // A) 값의 종류 — DTO 멤버 타입이 정한다
            // ------------------------------------------------------------------------------
            /** @brief 멤버 타입이 받는 값의 종류입니다. 목록(vector)은 문자열 하나를 나눠 담으므로 String 입니다. */
            template <typename TMember>
            static constexpr AnnotationValue getValueType() noexcept
            {
                if constexpr ( std::is_same_v<TMember, uint8> )
                    return AnnotationValue::Bool;
                else if constexpr ( std::is_same_v<TMember, float32> )
                    return AnnotationValue::Float;
                else if constexpr ( std::is_same_v<TMember, FunctionNetRole> )
                    return AnnotationValue::NetRole;
                else if constexpr ( std::is_same_v<TMember, ParsedPropertyInfo::RangeExpr> )
                    return AnnotationValue::Range;
                else if constexpr ( std::is_same_v<TMember, uint32> )
                    return AnnotationValue::Count;
                else if constexpr ( std::is_same_v<TMember, optional<string>> )
                    return AnnotationValue::OptionalString;
                else
                    return AnnotationValue::String;
            }

            /**
             * @brief 그대로 넣는 줄(`REGISTER_ANNOTATION_FIELD`)의 값 변환입니다.
             * @details 단독 토큰은 값이 비어 있고, 빈 값은 참입니다(`PROPERTY( ReadOnly )`). `X = false` 는 거짓을 넣습니다 — 네 스코프
             *          모두 같은 규칙입니다.
             */
            template <typename TMember>
            static TMember convertValue( const string_view value )
            {
                if constexpr ( std::is_same_v<TMember, uint8> )
                {
                    bool bFlag = true; // 값을 적지 않은 단독 토큰(`Flag`)은 켠다는 뜻이다. `X = 글` 의 글이 불리언이 아니면 `apply` 가 이미 거절했다
                    if ( value.empty() == false && StringUtil::tryParseBool( value, bFlag ) == false )
                        FatalFormat::reportFatalError( "애노테이션 불리언 값 '%#' 은 apply 가 먼저 거절해야 한다", value );
                    return static_cast<uint8>( bFlag ? SW_TRUE : SW_FALSE );
                }
                else
                {
                    static_assert( std::is_same_v<TMember, string> || std::is_same_v<TMember, optional<string>>,
                                   "REGISTER_ANNOTATION_FIELD stores uint8 flags and strings only - use REGISTER_ANNOTATION_FIELD_FN" );
                    return TMember( string( value ) );
                }
            }

            // ------------------------------------------------------------------------------
            // B) 코드젠 — 멤버 타입마다 한 벌
            // ------------------------------------------------------------------------------
            /** @brief 개발 전용 단위(`<이름>.gen.meta.cpp`)에 쓰는 에디터 메타데이터 줄인지 봅니다(Display · Editor). */
            static constexpr bool isEditorBlock( const AnnotationEmit emit ) { return emit == AnnotationEmit::Display || emit == AnnotationEmit::Editor; }

            /** @brief 멤버 이름(`_bReadOnly` · `_tooltip`)에서 접두어를 떼어 엔진 쪽 상수 이름(`ReadOnly` · `Tooltip`)을 만듭니다. */
            static string makeOutputName( const string_view member, const string_view memberPrefix )
            {
                string name{ member.substr( memberPrefix.size() ) };
                if ( name.empty() == false )
                    name.front() = CharUtil::toUpper( name.front() );
                return name;
            }

            static void collectValue( AnnotationOutput& outOutput, const string_view member, const uint8 value )
            {
                if ( value == SW_TRUE )
                    outOutput._listFlag.push_back( makeOutputName( member, "_b" ) );
            }

            static void collectValue( AnnotationOutput& outOutput, const string_view member, const string& value )
            {
                if ( value.empty() == false )
                    outOutput._listText.emplace_back( string( member ), value );
            }

            static void collectValue( AnnotationOutput& outOutput, const string_view member, const optional<string>& value )
            {
                if ( value.has_value() )
                    outOutput._listText.emplace_back( string( member ), *value );
            }

            static void collectValue( AnnotationOutput& outOutput, const string_view, const vector<pair<string, string>>& listPair )
            {
                outOutput._listCustomMeta.insert( outOutput._listCustomMeta.end(), listPair.begin(), listPair.end() );
            }

            static void collectValue( AnnotationOutput& outOutput, const string_view, const FunctionNetRole role ) { outOutput._netRole = role; }

            // ------------------------------------------------------------------------------
            // C) 손으로 넣는 줄(`REGISTER_ANNOTATION_FIELD_FN`)의 Fn
            // ------------------------------------------------------------------------------
            /** @brief 목록 값(`"A, B; C"`)을 쉼표 · 세미콜론으로 나눈 조각입니다. 앞뒤 공백을 떼고 빈 조각은 버립니다. */
            static vector<string_view> splitList( const string_view value ) { return StringUtil::split( value, ",;", StringUtil::kSplitTrimDropEmpty ); }

            /** @brief 쉼표 · 세미콜론으로 나눈 이름들을 @p outList 에 붙입니다. */
            static void appendNameList( vector<string>& outList, const string_view value )
            {
                for ( const string_view token : splitList( value ) )
                {
                    outList.emplace_back( token );
                }
            }

            /** @brief 쉼표 · 세미콜론으로 나눈 별칭(이름을 바꾸기 전의 이름)들을 붙입니다. `Alias = "OldA, OldB"`. */
            template <typename TParsed>
            static void appendAlias( TParsed& target, const string_view value )
            {
                appendNameList( target._listAlias, value );
            }

            /** @brief 지운 필드 이름입니다. `RemovedField = "_<옛 이름>, _<옛 이름>"`. */
            static void appendRemovedField( ParsedTypeInfo& target, const string_view value )
            {
                appendNameList( target._listRemovedProperty, value );
            }

            /** @brief 지운 타입 이름입니다. `RemovedType = "sw::OldThing"`. */
            static void appendRemovedType( ParsedTypeInfo& target, const string_view value )
            {
                appendNameList( target._listRemovedType, value );
            }

            /** @brief `Key=Value, Key2` 를 커스텀 메타 쌍으로 붙입니다. 값이 없는 키는 "1" 입니다. */
            template <typename TParsed>
            static void appendCustomMeta( TParsed& target, const string_view value )
            {
                for ( const string_view token : splitList( value ) )
                {
                    const size_t equalsPosition = token.find( '=' );
                    if ( equalsPosition == string_view::npos )
                    {
                        target._listCustomMeta.emplace_back( string( token ), "1" );
                        continue;
                    }
                    const string_view key       = StringUtil::trim( token.substr( 0, equalsPosition ) );
                    const string_view metaValue = StringUtil::trim( token.substr( equalsPosition + 1 ) );
                    if ( key.empty() == false )
                        target._listCustomMeta.emplace_back( string( key ), string( metaValue ) );
                }
            }

            /**
             * @brief 이름을 바꾸거나 지운 열거자(`ValueAlias = "OldIdle:Idle"`)를 (옛 이름, 대상 열거자) 쌍으로 붙입니다. 꼴이 틀린 항목도 빈 칸을 남겨 그대로 붙입니다.
             * @details 여기서 버리면 선언한 리다이렉트가 말없이 사라집니다. 꼴과 대상은 `DeclarationValidator` 가 열거자 목록과 함께 검사해 그 헤더를 실패로 끝냅니다.
             */
            static void appendValueAlias( ParsedEnumInfo& target, const string_view value )
            {
                for ( const string_view token : splitList( value ) )
                {
                    const size_t colon = token.find( ':' );
                    if ( colon == string_view::npos )
                    {
                        target._listValueAlias.emplace_back( string( token ), string() );
                        continue;
                    }
                    target._listValueAlias.emplace_back( string( StringUtil::trim( token.substr( 0, colon ) ) ), string( StringUtil::trim( token.substr( colon + 1 ) ) ) );
                }
            }

            /** @brief 직접 적은 이름입니다. 데이터의 키도 이 글 그대로다. */
            static void applyPropertyName( ParsedPropertyInfo& target, const string_view value )
            {
                target._name       = string( value );
                target._bExactName = SW_TRUE;
            }

            /** @brief 받은 값의 알림 함수를 적으면 복제 대상이기도 합니다. */
            static void applyRepNotify( ParsedPropertyInfo& target, const string_view value )
            {
                target._repNotify   = string( value );
                target._bReplicated = SW_TRUE;
            }

            /**
             * @brief 범위 경계 하나를 적습니다. 허용 범위(`Min` · `Max`)와 슬라이더 범위(`UIMin` · `UIMax`)가 이 함수 하나를 쓰고, 한쪽만 적은 범위는 그쪽만 막습니다.
             * @details 꼴이 틀리면 `apply` 가 이미 거절했습니다. 허용 범위는 글을 늘 남깁니다(레이아웃 스키마가 읽습니다). 같은 타입의 필드
             *          하나면 생성기가 그 필드를 읽는 함수를 냅니다(`CodeGenerator` 의 범위 읽기 함수). 슬라이더 범위는 숫자만 받습니다.
             *          표의 Fn 칸에는 인자를 적을 수 없어 줄마다 아래 한 줄짜리 함수가 이것을 부른다(플래그가 비트필드라 멤버 포인터도 못 쓴다).
             */
            static void applyRange( ParsedPropertyInfo& target, const string_view value, const bool bUI, const bool bMax )
            {
                if ( bUI == false )
                    ( bMax ? target._maxRangeExpr : target._minRangeExpr )._text = string( StringUtil::trim( value ) );
                float32 parsed{ 0.0f };
                if ( StringUtil::parseFloat( value, parsed ) == false )
                    return;
                if ( bUI )
                    ( bMax ? target._uiMaxRange : target._uiMinRange ) = parsed;
                else
                    ( bMax ? target._maxRange : target._minRange ) = parsed;
                if ( bUI && bMax )
                    target._bHasUIMaxRange = SW_TRUE;
                else if ( bUI )
                    target._bHasUIMinRange = SW_TRUE;
                else if ( bMax )
                    target._bHasMaxRange = SW_TRUE;
                else
                    target._bHasMinRange = SW_TRUE;
            }

            static void applyMinRange( ParsedPropertyInfo& target, const string_view value ) { applyRange( target, value, false, false ); }
            static void applyMaxRange( ParsedPropertyInfo& target, const string_view value ) { applyRange( target, value, false, true ); }
            static void applyUIMinRange( ParsedPropertyInfo& target, const string_view value ) { applyRange( target, value, true, false ); }
            static void applyUIMaxRange( ParsedPropertyInfo& target, const string_view value ) { applyRange( target, value, true, true ); }

            /** @brief 레이아웃 스키마의 양자화 간격입니다. 숫자인지는 `apply` 가 이미 봤습니다. */
            static void applyStep( ParsedPropertyInfo& target, const string_view value )
            {
                float32 parsed{ 0.0f };
                if ( StringUtil::parseFloat( value, parsed ) == false )
                    return;
                target._step     = parsed;
                target._bHasStep = SW_TRUE;
            }

            /**
             * @brief `Count` 줄의 값을 읽습니다. 꼴(1 이상의 32 비트 정수 또는 상수 이름)은 `apply` 가 이미 봤습니다.
             * @details 상수 이름이면 @p outName 에 이름만 남깁니다. 값은 선언을 아는 `PropertyResolver` 가 그 상수를 찾아 채웁니다.
             */
            static void readCountValue( const string_view value, uint32& outCount, string& outName )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) )
                    outCount = static_cast<uint32>( parsed );
                else
                    outName = string( trimmed );
            }

            /** @brief 문자열 · 컨테이너 최대 길이입니다. */
            static void applyMaxCount( ParsedPropertyInfo& target, const string_view value )
            {
                readCountValue( value, target._maxCount, target._maxCountName );
                if ( target._maxCountName.empty() )
                    target._bHasMaxCount = SW_TRUE;
            }

            /** @brief 타입의 저장 판입니다(`REFLECT( Version = 3 )`). */
            static void applyTypeVersion( ParsedTypeInfo& target, const string_view value ) { readCountValue( value, target._version, target._versionName ); }

            /** @brief 원격 호출의 함수별 초당 상한입니다. */
            static void applyMaxCallsPerSecond( ParsedFunctionInfo& target, const string_view value )
            {
                readCountValue( value, target._maxCallsPerSecond, target._maxCallsPerSecondName );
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

            /** @brief 식별자 글을 ContainerCategory 로 읽습니다(`REFLECT_CONTAINER( Map )`). */
            [[nodiscard]] static constexpr bool tryParseContainerCategory( const string_view spelling, ContainerCategory& outType ) noexcept
            {
#define REGISTER_CONTAINER_CATEGORY( Name ) \
    if ( spelling == #Name )                \
    {                                       \
        outType = ContainerCategory::Name;  \
        return true;                        \
    }
#include "Core/ReflectionSchema/PredefinedContainerCategory.xxx"

#undef REGISTER_CONTAINER_CATEGORY
                return false;
            }

            /** @brief @p spelling 을 읽으면 @p expected 가 되는지 봅니다(아래 static_assert 의 자체 검사). */
            static constexpr bool isParsedAs( const string_view spelling, const FunctionNetRole expected ) noexcept
            {
                FunctionNetRole role = FunctionNetRole::Local;
                return tryParseFunctionNetRole( spelling, role ) && role == expected;
            }
            static constexpr bool isParsedAs( const string_view spelling, const ContainerCategory expected ) noexcept
            {
                ContainerCategory category = ContainerCategory::None;
                return tryParseContainerCategory( spelling, category ) && category == expected;
            }

            /** @brief 줄기를 적지 않은 `REFLECT_CONTAINER` 의 래퍼 줄기입니다(MapWrapper · VectorWrapper). */
            static const utf8* getDefaultWrapperStem( const ContainerCategory category ) noexcept { return category == ContainerCategory::Map ? "Map" : "Vector"; }

            /** @brief 넷 역할은 토큰 자체가 값입니다(`FUNCTION( Server )` → "Server"). */
            static void applyNetRole( ParsedFunctionInfo& target, const string_view value )
            {
                FunctionNetRole role = FunctionNetRole::Local;
                if ( tryParseFunctionNetRole( value, role ) )
                    target._netRole = role;
            }

            // ------------------------------------------------------------------------------
            // D) 토큰 값의 꼴 검증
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
                const vector<ParsedPropertyInfo::RangeExpr::Term> listTerm = ParsedPropertyInfo::RangeExpr::splitTerms( value );
                for ( const ParsedPropertyInfo::RangeExpr::Term& term : listTerm )
                {
                    if ( term._type == ParsedPropertyInfo::RangeExpr::Term::Type::Invalid )
                        return false;
                }
                return listTerm.empty() == false;
            }
        };

        // 철자 읽기는 표(.xxx)가 정한다. 맞는 철자는 그 값으로, 모르는 철자는 실패로 읽는지 파서 빌드가 본다.
        static_assert( AnnotationLookupInternal::isParsedAs( "Server", FunctionNetRole::Server ) && AnnotationLookupInternal::isParsedAs( "Client", FunctionNetRole::Client ) );
        static_assert( AnnotationLookupInternal::isParsedAs( "InvalidRole", FunctionNetRole::Local ) == false );
        static_assert( AnnotationLookupInternal::isParsedAs( "Sequence", ContainerCategory::Sequence ) && AnnotationLookupInternal::isParsedAs( "Map", ContainerCategory::Map ) );
        static_assert( AnnotationLookupInternal::isParsedAs( "InvalidType", ContainerCategory::None ) == false );

        // ------------------------------------------------------------------------------
        // 필드 표 — PredefinedAnnotationField.xxx 를 스코프마다 한 번씩 전개한다.
        //
        // 플래그 멤버가 `uint8 : 1` 비트필드라 멤버 포인터를 만들 수 없다. 그래서 줄마다 대입 · 조회 · 출력 코드를 매크로가
        // 만든다. 표가 구조체 밖에 있는 까닭: 정적 constexpr 멤버의 초기화식에서는 같은 구조체의 constexpr 함수
        // (`getValueType`)를 아직 부를 수 없다(구조체가 완성되기 전이다).
        // ------------------------------------------------------------------------------
#define SW_ANNOTATION_TARGET_Reflect    ParsedTypeInfo
#define SW_ANNOTATION_TARGET_Enum       ParsedEnumInfo
#define SW_ANNOTATION_TARGET_Property   ParsedPropertyInfo
#define SW_ANNOTATION_TARGET_Function   ParsedFunctionInfo
#define SW_ANNOTATION_TARGET_Enumerator ParsedEnumeratorInfo

#define SW_ANNOTATION_OUTPUT_Editor( TParsed, Member ) \
    []( AnnotationOutput& outOutput, const TParsed& parsed ) { AnnotationLookupInternal::collectValue( outOutput, #Member, parsed.Member ); }
#define SW_ANNOTATION_OUTPUT_Runtime                   SW_ANNOTATION_OUTPUT_Editor
#define SW_ANNOTATION_OUTPUT_Display                   SW_ANNOTATION_OUTPUT_Editor
#define SW_ANNOTATION_OUTPUT_Manual( TParsed, Member ) nullptr

#define SW_ANNOTATION_ROW( TParsed, ID, Member, ApplyStatement, Emit )                                                   \
    { #ID, []( TParsed& target, string_view value ) { ApplyStatement; }, SW_ANNOTATION_OUTPUT_##Emit( TParsed, Member ), \
      AnnotationLookupInternal::getValueType<decltype( TParsed::Member )>(), AnnotationEmit::Emit },

#define REGISTER_ANNOTATION_FIELD( Scope, ID, Member, Emit )                                                                                 \
    SW_ANNOTATION_IN_##Scope( SW_ANNOTATION_ROW( SW_ANNOTATION_TARGET_##Scope, ID, Member,                                                   \
                                                 target.Member = AnnotationLookupInternal::convertValue<decltype( target.Member )>( value ), \
                                                 Emit ) )
#define REGISTER_ANNOTATION_FIELD_FN( Scope, ID, Member, Fn, Emit ) \
    SW_ANNOTATION_IN_##Scope( SW_ANNOTATION_ROW( SW_ANNOTATION_TARGET_##Scope, ID, Member, AnnotationLookupInternal::Fn( target, value ), Emit ) )

        // ── REFLECT ──
#define SW_ANNOTATION_IN_Enumerator( Row )
#define SW_ANNOTATION_IN_Reflect( Row ) Row
#define SW_ANNOTATION_IN_Enum( Row )
#define SW_ANNOTATION_IN_Property( Row )
#define SW_ANNOTATION_IN_Function( Row )
        constexpr AnnotationField<ParsedTypeInfo> kArrReflectRow[] = {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Reflect
#undef SW_ANNOTATION_IN_Enum

        // ── ENUM ──
#define SW_ANNOTATION_IN_Reflect( Row )
#define SW_ANNOTATION_IN_Enum( Row ) Row
        constexpr AnnotationField<ParsedEnumInfo> kArrEnumRow[] = {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Enum
#undef SW_ANNOTATION_IN_Property

        // ── PROPERTY ──
#define SW_ANNOTATION_IN_Enum( Row )
#define SW_ANNOTATION_IN_Property( Row ) Row
        constexpr AnnotationField<ParsedPropertyInfo> kArrPropertyRow[] = {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Property
#undef SW_ANNOTATION_IN_Function

        // ── FUNCTION ──
#define SW_ANNOTATION_IN_Property( Row )
#define SW_ANNOTATION_IN_Function( Row ) Row
        constexpr AnnotationField<ParsedFunctionInfo> kArrFunctionRow[] = {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Function
#undef SW_ANNOTATION_IN_Enumerator

        // ── ENUMERATOR ──
#define SW_ANNOTATION_IN_Function( Row )
#define SW_ANNOTATION_IN_Enumerator( Row ) Row
        constexpr AnnotationField<ParsedEnumeratorInfo> kArrEnumeratorRow[] = {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
        };

#undef SW_ANNOTATION_IN_Reflect
#undef SW_ANNOTATION_IN_Enum
#undef SW_ANNOTATION_IN_Property
#undef SW_ANNOTATION_IN_Function
#undef SW_ANNOTATION_IN_Enumerator
#undef REGISTER_ANNOTATION_FIELD
#undef REGISTER_ANNOTATION_FIELD_FN
#undef SW_ANNOTATION_ROW
#undef SW_ANNOTATION_OUTPUT_Editor
#undef SW_ANNOTATION_OUTPUT_Runtime
#undef SW_ANNOTATION_OUTPUT_Display
#undef SW_ANNOTATION_OUTPUT_Manual
#undef SW_ANNOTATION_TARGET_Reflect
#undef SW_ANNOTATION_TARGET_Enum
#undef SW_ANNOTATION_TARGET_Property
#undef SW_ANNOTATION_TARGET_Function
#undef SW_ANNOTATION_TARGET_Enumerator

        /** @brief 표의 Runtime 줄이 모두 @p arrType 의 값 종류인지 봅니다. 생성 코드의 상수 표가 실을 칸이 없는 값은 조용히 빠지지 않고 여기서 멈춘다. */
        template <typename TParsed, size_t N, size_t TypeCount>
        constexpr bool hasOnlyRuntimeTypes( const AnnotationField<TParsed> ( &arrRow )[N], const AnnotationValue ( &arrType )[TypeCount] )
        {
            for ( const AnnotationField<TParsed>& field : arrRow )
            {
                bool bCarried = field._emit != AnnotationEmit::Runtime;
                for ( const AnnotationValue type : arrType )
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

        constexpr AnnotationValue kArrPropertyRuntimeType[] = { AnnotationValue::Bool, AnnotationValue::String };
        constexpr AnnotationValue kArrFunctionRuntimeType[] = { AnnotationValue::Bool, AnnotationValue::NetRole };
        static_assert( hasOnlyRuntimeTypes( kArrPropertyRow, kArrPropertyRuntimeType ), "PropertyDesc::MetadataDesc carries flags and texts only - add a column before adding a Runtime PROPERTY row" );
        static_assert( hasOnlyRuntimeTypes( kArrFunctionRow, kArrFunctionRuntimeType ), "FunctionDesc carries flags and a net role only - add a column before adding a Runtime FUNCTION row" );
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
        for ( const AnnotationField<TParsed>& field : kAnnotationScope<TParsed> )
        {
            if ( field._emit == AnnotationEmit::Runtime )
                field._pCollect( output, parsed );
        }
        return output;
    }

    template <typename TParsed>
    AnnotationOutput AnnotationOutput::collectEditor( const TParsed& parsed )
    {
        AnnotationOutput output;
        for ( const AnnotationField<TParsed>& field : kAnnotationScope<TParsed> )
        {
            if ( AnnotationLookupInternal::isEditorBlock( field._emit ) )
                field._pCollect( output, parsed );
        }
        for ( auto& [name, text] : output._listText )
        {
            name = AnnotationLookupInternal::makeOutputName( name, "_" ); // 에디터 줄은 멤버 포인터가 아니라 `EditorMetadataRowTable::Row::Field` 로 칸을 고른다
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
        while ( args.empty() == false )
        {
            const bool bClosing = args.back() == ')' || args.back() == ';';
            if ( bClosing == false )
                break;
            args.remove_suffix( 1 );
        }
        while ( args.empty() == false )
        {
            const bool bOpening = args.front() == '(' || args.front() == ';';
            if ( bOpening == false )
                break;
            args.remove_prefix( 1 );
        }

        // 따옴표 안의 `\"` 는 따옴표를 닫지 않는다. 닫는 것으로 세면 그 뒤의 쉼표에서 토큰이 갈라진다(뒷조각은 "모르는 토큰").
        return StringUtil::splitToStrings( args, ",", { ._bTrim = true, ._bDropEmpty = true, ._quote = '"', ._bQuoteEscape = true } );
    }

    bool AnnotationLookup::parseReflectContainer( const string_view spelling, ContainerCategory& outType, string& outWrapperStem )
    {
        const vector<string> listToken = splitAnnotationArgs( annotationArgumentText( spelling, annotation::kReflectContainer._pPrefix ) );
        if ( listToken.empty() || listToken.size() > 2 )
            return false;
        if ( AnnotationLookupInternal::tryParseContainerCategory( listToken[0], outType ) == false || outType == ContainerCategory::None )
            return false;
        outWrapperStem = ( listToken.size() == 2 ) ? listToken[1] : string( AnnotationLookupInternal::getDefaultWrapperStem( outType ) );
        return true;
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
                const bool bTakesBare = pField != nullptr && ( pField->_value == AnnotationValue::Bool || pField->_value == AnnotationValue::OptionalString );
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
                if ( pField != nullptr && pField->_value == AnnotationValue::NetRole )
                    pField = nullptr;
                valueText = AnnotationLookupInternal::parseAnnotationStringValue( token, equalsPosition );
                value     = valueText;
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
            const bool  bBoolText = bBare == false && pField->_value == AnnotationValue::Bool;
            if ( bBare == false && AnnotationLookupInternal::isUnquotedValueSplit( token, equalsPosition ) )
                pRejectReason = "value has spaces - quote it";
            else if ( bBoolText && StringUtil::tryParseBool( value, bFlagValue ) == false )
                pRejectReason = "value is not a boolean (true / false)";
            else if ( pField->_value == AnnotationValue::Float && StringUtil::parseFloat( value, number ) == false )
                pRejectReason = "value is not a number";
            else if ( pField->_value == AnnotationValue::Range && AnnotationLookupInternal::isRangeExpression( value ) == false )
                pRejectReason = "value is not a number or a list of numbers and field names";
            else if ( pField->_value == AnnotationValue::Count && AnnotationLookupInternal::isCountValue( value ) == false )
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
                                    desc._pMacroName, owner, token, desc._pScope );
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
