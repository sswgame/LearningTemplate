#include "pch.h"

#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/ReflectionEnumNames.h"

#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

namespace sw
{
    namespace
    {
        struct AnnotationLookupInternal
        {
            // ------------------------------------------------------------------------------
            // A) 값의 종류 — DTO 멤버 타입이 정한다
            // ------------------------------------------------------------------------------
            /** @brief 멤버 타입이 받는 값의 종류입니다. 목록(vector)은 문자열 하나를 나눠 담으므로 String 입니다. */
            template <typename TMember>
            static constexpr AnnotationValue getValueKind() noexcept
            {
                if constexpr ( std::is_same_v<TMember, uint8> )
                    return AnnotationValue::Bool;
                else if constexpr ( std::is_same_v<TMember, float32> )
                    return AnnotationValue::Float;
                else if constexpr ( std::is_same_v<TMember, FunctionNetRole> )
                    return AnnotationValue::NetRole;
                else if constexpr ( std::is_same_v<TMember, ParsedRangeExpr> )
                    return AnnotationValue::Range;
                else if constexpr ( std::is_same_v<TMember, uint32> )
                    return AnnotationValue::Count;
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
                    bool bFlag = true; // 값을 적지 않은 어노테이션(`Flag`)은 켠다는 뜻이다 — 읽을 수 없는 글도 같은 규칙(도구 입력이라 오류로 멈추지 않는다)
                    if ( StringUtil::tryParseBool( value, bFlag ) == false )
                        bFlag = true;
                    return static_cast<uint8>( bFlag ? SW_TRUE : SW_FALSE );
                }
                else
                {
                    static_assert( std::is_same_v<TMember, string>,
                                   "REGISTER_ANNOTATION_FIELD stores uint8 flags and strings only - use REGISTER_ANNOTATION_FIELD_FN" );
                    return TMember( value );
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
                    outOutput._listText.emplace_back( makeOutputName( member, "_" ), value );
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
                    outList.emplace_back( token );
            }

            /** @brief 쉼표 · 세미콜론으로 나눈 별칭(이름을 바꾸기 전의 이름)들을 붙입니다. `Alias = "OldA, OldB"`. */
            template <typename TParsed>
            static void appendAlias( TParsed& target, const string_view value )
            {
                appendNameList( target._listAlias, value );
            }

            /** @brief 지운 필드 이름입니다. `RemovedField = "_oldA, _oldB"`. */
            static void appendRemovedField( ParsedTypeInfo& target, const string_view value )
            {
                appendNameList( target._listRemovedField, value );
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
                    const size_t eqPos = token.find( '=' );
                    if ( eqPos == string_view::npos )
                    {
                        target._listCustomMeta.emplace_back( string( token ), "1" );
                        continue;
                    }
                    const string_view key = StringUtil::trim( token.substr( 0, eqPos ) );
                    const string_view val = StringUtil::trim( token.substr( eqPos + 1 ) );
                    if ( key.empty() == false )
                        target._listCustomMeta.emplace_back( string( key ), string( val ) );
                }
            }

            /**
             * @brief `Old:Target` 목록을 (옛 이름, 대상 열거자) 쌍으로 붙입니다. 꼴이 틀린 항목도 빈 칸을 남겨 그대로 붙입니다.
             * @details 여기서 버리면 선언한 리다이렉트가 말없이 사라집니다. 꼴과 대상은 `DeclarationValidator` 가 열거자 목록과 함께 검사해 그 헤더를 실패로 끝냅니다.
             */
            static void appendEnumeratorRedirect( vector<pair<string, string>>& outListRedirect, const string_view value )
            {
                for ( const string_view token : splitList( value ) )
                {
                    const size_t colon = token.find( ':' );
                    if ( colon == string_view::npos )
                    {
                        outListRedirect.emplace_back( string( token ), string() );
                        continue;
                    }
                    outListRedirect.emplace_back( string( StringUtil::trim( token.substr( 0, colon ) ) ), string( StringUtil::trim( token.substr( colon + 1 ) ) ) );
                }
            }

            /** @brief 이름을 바꾼 열거자입니다. `ValueAlias = "OldIdle:Idle"`. */
            static void appendValueAlias( ParsedEnumInfo& target, const string_view value )
            {
                appendEnumeratorRedirect( target._listValueAlias, value );
            }

            /** @brief 지운 열거자와 대신 읽을 열거자입니다. `Removed = "OldRunning:Moving"`. */
            static void appendRemovedEnumerator( ParsedEnumInfo& target, const string_view value )
            {
                appendEnumeratorRedirect( target._listRemovedEnumerator, value );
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
             *          하나면 생성기가 그 필드를 읽는 함수를 냅니다(`CodeGenerator` 의 `emitRangeReader`). 슬라이더 범위는 숫자만 받습니다.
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
             * @brief 문자열 · 컨테이너 최대 길이입니다. 꼴(1 이상의 32 비트 정수 또는 상수 이름)은 `apply` 가 이미 봤습니다.
             * @details 상수 이름이면 이름만 남깁니다. 값은 선언을 아는 `PropertyResolver` 가 그 상수를 찾아 채웁니다(`_maxCountName`).
             */
            static void applyMaxCount( ParsedPropertyInfo& target, const string_view value )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) == false )
                {
                    target._maxCountName = string( trimmed );
                    return;
                }
                target._maxCount     = static_cast<uint32>( parsed );
                target._bHasMaxCount = SW_TRUE;
            }

            /** @brief 타입의 저장 판입니다(`REFLECT( Version = 3 )`). 꼴(1 이상의 32 비트 정수 또는 상수 이름)은 `apply` 가 이미 봤습니다. 이름이면 이름만 남깁니다. */
            static void applyTypeVersion( ParsedTypeInfo& target, const string_view value )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) == false )
                {
                    target._versionName = string( trimmed );
                    return;
                }
                target._version = static_cast<uint32>( parsed );
            }

            /** @brief 원격 호출의 함수별 초당 상한입니다. 꼴(1 이상의 32 비트 정수 또는 상수 이름)은 `apply` 가 이미 봤습니다. 이름이면 이름만 남깁니다. */
            static void applyMaxCallsPerSecond( ParsedFunctionInfo& target, const string_view value )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) == false )
                {
                    target._maxCallsPerSecondName = string( trimmed );
                    return;
                }
                target._maxCallsPerSecond = static_cast<uint32>( parsed );
            }

            /** @brief 넷 역할은 토큰 자체가 값입니다(`FUNCTION( Server )` → "Server"). */
            static void applyNetRole( ParsedFunctionInfo& target, const string_view value )
            {
                FunctionNetRole role = FunctionNetRole::Local;
                if ( tryParseFunctionNetRole( value, role ) )
                    target._netRole = role;
            }

            // ------------------------------------------------------------------------------
            // D) 토큰 값의 꼴 검증 · AST 찾기
            // ------------------------------------------------------------------------------
            /**
             * @brief `key="value"` 또는 `key=value` 형태의 단일 토큰에서 따옴표를 고려하여 값 문자열을 추출합니다.
             */
            static string parseAnnotationStringValue( string_view token, size_t eqPos )
            {
                string value; // 반환은 모두 이 객체다(복사 없이 돌려준다)
                size_t valueStart = eqPos + 1;
                while ( valueStart < token.size() && ( token[valueStart] == ' ' || token[valueStart] == '\t' ) )
                {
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
            static bool isUnquotedValueSplit( const string_view token, const size_t eqPos ) noexcept
            {
                const string_view value = StringUtil::trim( token.substr( eqPos + 1 ) );
                if ( value.empty() || value.front() == '"' )
                    return false;
                return value.find_first_of( " \t" ) != string_view::npos;
            }

            /** @brief 식별자를 `::` 로만 이은 C++ 이름(`kMaxX`, `Ns::kMaxX`)인지 봅니다. 빈 조각 · 부호 · 공백은 거절합니다. */
            static bool isQualifiedName( const string_view name )
            {
                for ( const string_view part : TypeSpelling::splitScopes( name ) )
                {
                    if ( StringUtil::isIdentifier( part ) == false )
                        return false;
                }
                return true;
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
                return isQualifiedName( trimmed );
            }

            /**
             * @brief `Min` · `Max` 값의 꼴입니다. 쉼표로 나눈 항마다 숫자 · 필드 이름(`-_halfSize`) · 상수 이름(`kMaxLevel`, `Ns::kMaxLevel`) 중 하나여야 합니다.
             * @details `0.5f` 처럼 C++ 습관의 접미사가 붙은 숫자는 어느 꼴도 아니라 거절합니다(조용히 0 이 되지 않게).
             */
            static bool isRangeExpression( const string_view value )
            {
                const vector<ParsedRangeTerm> listTerm = ParsedRangeExpr::splitTerms( value );
                for ( const ParsedRangeTerm& term : listTerm )
                {
                    if ( term._kind == RangeTermKind::Invalid )
                        return false;
                }
                return listTerm.empty() == false;
            }

            struct AttrSearch
            {
                string_view _prefix;
                string      _spelling;
            };

            /** @brief 어휘 부모의 자식을 차례로 보며 @p _target 바로 앞 형제를 찾습니다. */
            struct SiblingSearch
            {
                CXCursor               _target;
                CXCursor               _previous;
                CXCursor               _found;
                uint8                  _bHasPrevious : 1;
                uint8                  _bFound       : 1;
                [[maybe_unused]] uint8 _reserved     : 6;
            };

            static CXChildVisitResult attrSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                const CXCursorKind kind = clang_getCursorKind( cursor );
                if ( kind != CXCursor_AnnotateAttr && kind != CXCursor_UnexposedAttr )
                    return CXChildVisit_Continue;

                AttrSearch*    pSearch    = static_cast<AttrSearch*>( data );
                const CXString cxSpelling = clang_getCursorSpelling( cursor );
                const utf8*    pText      = clang_getCString( cxSpelling );
                const bool     bMatch     = pText != nullptr && string_view( pText ).find( pSearch->_prefix ) != string_view::npos;
                if ( bMatch )
                    pSearch->_spelling = pText;
                clang_disposeString( cxSpelling );
                return bMatch ? CXChildVisit_Break : CXChildVisit_Continue;
            }

            static CXChildVisitResult stringLiteralVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_StringLiteral )
                    return CXChildVisit_Continue;
                *static_cast<string*>( data ) = CursorReader::getCursorSpelling( cursor );
                return CXChildVisit_Break;
            }

            /** @brief libclang 이 다시 쓴 문자열 리터럴 철자(`"…"`, C 이스케이프 · 팔진 `\ooo`)를 원본 바이트로 풉니다. 모양이 다르면 빈 문자열입니다. */
            static string unescapeLiteralSpelling( const string_view spelling )
            {
                // clang `StringLiteral::outputString` 의 거꾸로다: 앞뒤 따옴표, `\\` `\"` `\a\b\f\n\r\t\v`, 인쇄할 수 없는 바이트는 `\ooo`(팔진 셋).
                const bool bQuoted = spelling.size() >= 2 && spelling.front() == '"' && spelling.back() == '"';
                if ( bQuoted == false )
                    return {};
                const string_view body = spelling.substr( 1, spelling.size() - 2 );
                string            result;
                result.reserve( body.size() );
                for ( size_t index = 0; index < body.size(); ++index )
                {
                    const utf8 character = body[index];
                    if ( character != '\\' )
                    {
                        result.push_back( character );
                        continue;
                    }
                    if ( ++index >= body.size() )
                        return {};
                    const utf8 escaped = body[index];
                    switch ( escaped )
                    {
                        case 'a':
                            result.push_back( '\a' );
                            break;
                        case 'b':
                            result.push_back( '\b' );
                            break;
                        case 'f':
                            result.push_back( '\f' );
                            break;
                        case 'n':
                            result.push_back( '\n' );
                            break;
                        case 'r':
                            result.push_back( '\r' );
                            break;
                        case 't':
                            result.push_back( '\t' );
                            break;
                        case 'v':
                            result.push_back( '\v' );
                            break;
                        default:
                        {
                            const bool bOctal = escaped >= '0' && escaped <= '7';
                            if ( bOctal == false )
                            {
                                result.push_back( escaped ); // `\\` · `\"` · `\'`
                                break;
                            }
                            uint32 value  = 0;
                            size_t digits = 0;
                            while ( digits < 3 && index < body.size() && body[index] >= '0' && body[index] <= '7' )
                            {
                                value = value * 8 + static_cast<uint32>( body[index] - '0' );
                                ++index;
                                ++digits;
                            }
                            --index;
                            result.push_back( static_cast<utf8>( value & 0xFFu ) );
                            break;
                        }
                    }
                }
                return result;
            }

            static CXChildVisitResult siblingSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                SiblingSearch* pSearch = static_cast<SiblingSearch*>( data );
                if ( clang_equalCursors( cursor, pSearch->_target ) != 0 )
                {
                    pSearch->_bFound = SW_TRUE;
                    if ( pSearch->_bHasPrevious == SW_TRUE )
                        pSearch->_found = pSearch->_previous;
                    return CXChildVisit_Break;
                }
                pSearch->_previous     = cursor;
                pSearch->_bHasPrevious = SW_TRUE;
                return CXChildVisit_Continue;
            }

            static CXChildVisitResult bodyMarkerVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXMethod || CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kReflectBodyMarkerFn ) == false )
                    return CXChildVisit_Continue;
                *static_cast<bool*>( data ) = AnnotationLookup::findAnnotateAttr( cursor, annotation::kReflectBodyPrefix ).empty() == false;
                return CXChildVisit_Break;
            }
        };

        // ------------------------------------------------------------------------------
        // 필드 표 — PredefinedAnnotationField.xxx 를 스코프마다 한 번씩 전개한다.
        //
        // 플래그 멤버가 `uint8 : 1` 비트필드라 멤버 포인터를 만들 수 없다. 그래서 줄마다 대입 · 조회 · 출력 코드를 매크로가
        // 만든다. 표가 구조체 밖에 있는 까닭: 정적 constexpr 멤버의 초기화식에서는 같은 구조체의 constexpr 함수
        // (`getValueKind`)를 아직 부를 수 없다(구조체가 완성되기 전이다).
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
      AnnotationLookupInternal::getValueKind<decltype( TParsed::Member )>(), AnnotationEmit::Emit },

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
        constexpr AnnotationField<ParsedTypeInfo> kArrReflectField[] = {
#include "Core/Predefined/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Reflect
#undef SW_ANNOTATION_IN_Enum

        // ── ENUM ──
#define SW_ANNOTATION_IN_Reflect( Row )
#define SW_ANNOTATION_IN_Enum( Row ) Row
        constexpr AnnotationField<ParsedEnumInfo> kArrEnumField[] = {
#include "Core/Predefined/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Enum
#undef SW_ANNOTATION_IN_Property

        // ── PROPERTY ──
#define SW_ANNOTATION_IN_Enum( Row )
#define SW_ANNOTATION_IN_Property( Row ) Row
        constexpr AnnotationField<ParsedPropertyInfo> kArrPropertyField[] = {
#include "Core/Predefined/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Property
#undef SW_ANNOTATION_IN_Function

        // ── FUNCTION ──
#define SW_ANNOTATION_IN_Property( Row )
#define SW_ANNOTATION_IN_Function( Row ) Row
        constexpr AnnotationField<ParsedFunctionInfo> kArrFunctionField[] = {
#include "Core/Predefined/PredefinedAnnotationField.xxx"
        };
#undef SW_ANNOTATION_IN_Function
#undef SW_ANNOTATION_IN_Enumerator

        // ── ENUMERATOR ──
#define SW_ANNOTATION_IN_Function( Row )
#define SW_ANNOTATION_IN_Enumerator( Row ) Row
        constexpr AnnotationField<ParsedEnumeratorInfo> kArrEnumeratorField[] = {
#include "Core/Predefined/PredefinedAnnotationField.xxx"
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

        /** @brief 표의 Runtime 줄이 모두 @p arrKind 의 값 종류인지 봅니다. 생성 코드의 상수 표가 실을 칸이 없는 값은 조용히 빠지지 않고 여기서 멈춘다. */
        template <typename TParsed, size_t N, size_t KindCount>
        constexpr bool hasOnlyRuntimeKinds( const AnnotationField<TParsed> ( &arrField )[N], const AnnotationValue ( &arrKind )[KindCount] )
        {
            for ( const AnnotationField<TParsed>& field : arrField )
            {
                bool bCarried = field._emit != AnnotationEmit::Runtime;
                for ( const AnnotationValue kind : arrKind )
                {
                    bCarried = bCarried || field._value == kind;
                }
                if ( bCarried == false )
                    return false;
            }
            return true;
        }

        /** @brief 표에 Runtime 줄이 없는지 봅니다 — 타입 · 열거형 · 열거자의 서술자는 애노테이션 표에서 오는 런타임 칸이 없다. */
        template <typename TParsed, size_t N>
        constexpr bool hasNoRuntimeField( const AnnotationField<TParsed> ( &arrField )[N] )
        {
            for ( const AnnotationField<TParsed>& field : arrField )
            {
                if ( field._emit == AnnotationEmit::Runtime )
                    return false;
            }
            return true;
        }

        constexpr AnnotationValue kArrPropertyRuntimeKind[] = { AnnotationValue::Bool, AnnotationValue::String };
        constexpr AnnotationValue kArrFunctionRuntimeKind[] = { AnnotationValue::Bool, AnnotationValue::NetRole };
        static_assert( hasOnlyRuntimeKinds( kArrPropertyField, kArrPropertyRuntimeKind ), "PropertyMetadataDesc carries flags and texts only - add a column before adding a Runtime PROPERTY row" );
        static_assert( hasOnlyRuntimeKinds( kArrFunctionField, kArrFunctionRuntimeKind ), "FunctionDesc carries flags and a net role only - add a column before adding a Runtime FUNCTION row" );
        static_assert( hasNoRuntimeField( kArrReflectField ) && hasNoRuntimeField( kArrEnumField ) && hasNoRuntimeField( kArrEnumeratorField ),
                       "REFLECT, ENUM and ENUMERATOR rows are Display, Editor or Manual - the type and enum descriptors have no runtime annotation column" );

        constexpr AnnotationScope<ParsedTypeInfo> kReflectScope{
            &annotation::kReflect, kArrReflectField, static_cast<uint32>( SW_COUNT_OF( kArrReflectField ) ) };
        constexpr AnnotationScope<ParsedEnumInfo> kEnumScope{
            &annotation::kEnum, kArrEnumField, static_cast<uint32>( SW_COUNT_OF( kArrEnumField ) ) };
        constexpr AnnotationScope<ParsedPropertyInfo> kPropertyScope{
            &annotation::kProperty, kArrPropertyField, static_cast<uint32>( SW_COUNT_OF( kArrPropertyField ) ) };
        constexpr AnnotationScope<ParsedFunctionInfo> kFunctionScope{
            &annotation::kFunction, kArrFunctionField, static_cast<uint32>( SW_COUNT_OF( kArrFunctionField ) ) };
        constexpr AnnotationScope<ParsedEnumeratorInfo> kEnumeratorScope{
            &annotation::kEnumerator, kArrEnumeratorField, static_cast<uint32>( SW_COUNT_OF( kArrEnumeratorField ) ) };
    } // namespace
} // namespace sw

namespace sw
{
    template <>
    const AnnotationScope<ParsedTypeInfo>& getAnnotationScope<ParsedTypeInfo>()
    {
        return kReflectScope;
    }

    template <>
    const AnnotationScope<ParsedEnumInfo>& getAnnotationScope<ParsedEnumInfo>()
    {
        return kEnumScope;
    }

    template <>
    const AnnotationScope<ParsedPropertyInfo>& getAnnotationScope<ParsedPropertyInfo>()
    {
        return kPropertyScope;
    }

    template <>
    const AnnotationScope<ParsedFunctionInfo>& getAnnotationScope<ParsedFunctionInfo>()
    {
        return kFunctionScope;
    }

    template <>
    const AnnotationScope<ParsedEnumeratorInfo>& getAnnotationScope<ParsedEnumeratorInfo>()
    {
        return kEnumeratorScope;
    }

    template <typename TParsed>
    AnnotationOutput AnnotationOutput::collectRuntime( const TParsed& parsed )
    {
        AnnotationOutput output;
        for ( const AnnotationField<TParsed>& field : getAnnotationScope<TParsed>() )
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
        for ( const AnnotationField<TParsed>& field : getAnnotationScope<TParsed>() )
        {
            if ( AnnotationLookupInternal::isEditorBlock( field._emit ) )
                field._pCollect( output, parsed );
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
        const AnnotationField<ParsedPropertyInfo>* pField = kPropertyScope.findField( propertyFieldID );
        return pField != nullptr && pField->_emit == AnnotationEmit::Display;
    }

    string AnnotationLookup::makeEventFieldList()
    {
        StringBuilder<constant::buffer::kMax256> text;
        for ( const AnnotationField<ParsedPropertyInfo>& field : kPropertyScope )
        {
            if ( field._emit != AnnotationEmit::Display )
                continue;
            text.append( string_view( field._id.data(), field._id.size() ) );
            text.append( ", " );
        }
        text.append( "Name" );
        return string( text.view() );
    }

    vector<ParsedRangeTerm> ParsedRangeExpr::splitTerms( const string_view text )
    {
        vector<ParsedRangeTerm> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", StringUtil::kSplitTrimDropEmpty ) )
        {
            ParsedRangeTerm& term = listTerm.emplace_back();
            term._text            = part;
            term._number          = 0.0;
            term._kind            = RangeTermKind::Invalid;
            term._bNegate         = SW_FALSE;
            if ( StringUtil::parseDouble( part, term._number ) )
            {
                term._kind = RangeTermKind::Number;
                continue;
            }
            const bool bNegate = part.front() == '-';
            term._bNegate      = bNegate ? SW_TRUE : SW_FALSE;
            term._name         = bNegate ? part.substr( 1 ) : part;
            // 필드 이름은 `_` 로 시작한다(필드 이름 규칙). 그 밖의 이름은 상수다.
            if ( term._name.empty() == false && term._name.front() == '_' )
                term._kind = StringUtil::isIdentifier( term._name ) ? RangeTermKind::Field : RangeTermKind::Invalid;
            else if ( AnnotationLookupInternal::isQualifiedName( term._name ) )
                term._kind = RangeTermKind::Constant;
        }
        return listTerm;
    }

    string_view AnnotationLookup::annotationArgumentText( string_view spelling, string_view prefix )
    {
        const size_t pos = spelling.find( prefix );
        if ( pos == string_view::npos )
            return {};
        return spelling.substr( pos + prefix.size() );
    }

    vector<string> AnnotationLookup::splitAnnotationArgs( string_view args )
    {
        while ( args.empty() == false && ( args.back() == ')' || args.back() == ';' ) )
        {
            args.remove_suffix( 1 );
        }
        while ( args.empty() == false && ( args.front() == '(' || args.front() == ';' ) )
        {
            args.remove_prefix( 1 );
        }

        // 따옴표 안의 `\"` 는 따옴표를 닫지 않는다. 닫는 것으로 세면 그 뒤의 쉼표에서 토큰이 갈라진다(뒷조각은 "모르는 토큰").
        vector<string> listToken;
        for ( const string_view token : StringUtil::split( args, ",", { ._bTrim = true, ._bDropEmpty = true, ._quote = '"', ._bQuoteEscape = true } ) )
            listToken.emplace_back( token );
        return listToken;
    }

    /**
     * @details 토큰 하나는 두 꼴입니다 — 단독 토큰 `X`(플래그 · 넷 역할)와 `key = value`. 키 철자가 곧 필드 표(`PredefinedAnnotationField.xxx`)의
     *          줄 이름이고, 그 줄이 값을 넣습니다. 네 스코프가 이 루프 하나를 씁니다(같은 철자가 스코프마다 다르게 동작하지 않게).
     */
    template <typename TParsed>
    void AnnotationLookup::apply( const string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken )
    {
        const AnnotationScope<TParsed>& scope  = getAnnotationScope<TParsed>();
        const string_view               prefix = scope._pDesc->_pPrefix;
        const size_t                    begin  = annotationSpelling.find( prefix );
        if ( begin == string_view::npos )
            return;

        for ( const string& token : splitAnnotationArgs( annotationSpelling.substr( begin + prefix.size() ) ) )
        {
            const size_t                    eqPos  = token.find( '=' );
            const bool                      bBare  = ( eqPos == string::npos );
            const AnnotationField<TParsed>* pField = nullptr;
            string                          valueText; // 이스케이프를 푼 값 — `value` 가 이것을 본다
            string_view                     value;
            if ( bBare )
            {
                // 단독 토큰은 플래그 줄, 아니면 넷 역할 이름이다(`FUNCTION( Server )` 는 NetRole 줄에 "Server" 를 넣는다).
                pField = scope.findField( token );
                if ( pField != nullptr && pField->_value != AnnotationValue::Bool )
                    pField = nullptr;
                FunctionNetRole role = FunctionNetRole::Local;
                if ( pField == nullptr && tryParseFunctionNetRole( token, role ) && role != FunctionNetRole::Local )
                {
                    pField = scope.findField( annotation::kNetRoleField );
                    value  = token;
                }
            }
            else
            {
                // `키 = 값` — 넷 역할 줄은 키로 적지 않는다(역할 이름이 토큰이다).
                pField = scope.findField( StringUtil::trim( string_view( token.data(), eqPos ) ) );
                if ( pField != nullptr && pField->_value == AnnotationValue::NetRole )
                    pField = nullptr;
                valueText = AnnotationLookupInternal::parseAnnotationStringValue( token, eqPos );
                value     = valueText;
            }

            if ( pField == nullptr )
            {
                outListUnknownToken.push_back( token );
                continue;
            }
            if ( bBare == false && AnnotationLookupInternal::isUnquotedValueSplit( token, eqPos ) )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value has spaces - quote it)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }

            // 숫자를 받는 줄에 숫자가 아닌 값(`Min = 0.5f` · `Max = ten`)은 거절한다(조용히 0 이 되지 않게).
            float32 number{ 0.0f };
            if ( pField->_value == AnnotationValue::Float && StringUtil::parseFloat( value, number ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a number)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            if ( pField->_value == AnnotationValue::Range && AnnotationLookupInternal::isRangeExpression( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a number or a list of numbers and field names)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            if ( pField->_value == AnnotationValue::Count && AnnotationLookupInternal::isCountValue( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a whole number of at least 1 or an integer constant name)", token );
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

    string AnnotationLookup::findAnnotateAttr( const CXCursor cursor, const string_view prefix )
    {
        AnnotationLookupInternal::AttrSearch search{ prefix, {} };
        clang_visitChildren( cursor, AnnotationLookupInternal::attrSearchVisitor, &search );
        return std::move( search._spelling );
    }

    string AnnotationLookup::readMarker( const CXCursor cursor, const ReflectAnnotationDesc& desc )
    {
        if ( clang_getCursorKind( cursor ) != CXCursor_StaticAssert )
            return {};
        string literal;
        clang_visitChildren( cursor, AnnotationLookupInternal::stringLiteralVisitor, &literal );
        string spelling = AnnotationLookupInternal::unescapeLiteralSpelling( literal );
        if ( StringUtil::startsWith( spelling, desc._pPrefix ) == false )
            return {};
        return spelling;
    }

    string AnnotationLookup::findPreviousSiblingMarker( const CXCursor declaration, const ReflectAnnotationDesc& desc )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return {};
        const CXCursor                          definition = clang_getCursorDefinition( declaration );
        AnnotationLookupInternal::SiblingSearch search{};
        search._target       = clang_Cursor_isNull( definition ) == 0 ? definition : declaration;
        search._previous     = clang_getNullCursor();
        search._found        = clang_getNullCursor();
        search._bHasPrevious = SW_FALSE;
        search._bFound       = SW_FALSE;
        clang_visitChildren( clang_getCursorLexicalParent( search._target ), AnnotationLookupInternal::siblingSearchVisitor, &search );
        if ( search._bFound == SW_FALSE || clang_Cursor_isNull( search._found ) != 0 )
            return {};
        return readMarker( search._found, desc );
    }

    bool AnnotationLookup::isReflectedRecord( const CXCursor declaration )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return false;
        const CXCursor definition = clang_getCursorDefinition( declaration );
        if ( clang_Cursor_isNull( definition ) != 0 )
            return false; // 정의를 못 보는 선언(전방 선언만)은 본문 표식을 볼 수 없다
        bool bBody = false;
        clang_visitChildren( definition, AnnotationLookupInternal::bodyMarkerVisitor, &bBody );
        return bBody;
    }

    void AnnotationLookup::reportUnknownTokens( const ReflectAnnotationDesc& desc, const string_view owner, const vector<string>& listUnknownToken )
    {
        for ( const string& token : listUnknownToken )
        {
            SW_LOG_ERROR_ID( "AstVisitor.ERRORUnknownTokenSpellings", "ERROR: %#() on '%#' has an unknown token '%#'. Keys are listed in PredefinedAnnotationField.xxx [%#]; "
                                                                      "a free-form editor hint is written Meta = \"Key\" or Meta = \"Key=Value\".",
                             desc._pMacroName, owner, token, desc._pScope );
        }
    }
} // namespace sw
