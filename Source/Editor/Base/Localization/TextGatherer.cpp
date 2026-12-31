#include "pch.h"

#include "Editor/Base/Localization/TextGatherer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Container/set.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Text/Localization/LocalizationProject.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/Text/TextItemizer.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 열거형 본문에서 읽은 열거자 하나입니다(`ENUMERATOR( … )` 의 보일 글 · 툴팁 · 숨김). */
        struct GatheredEnumerator
        {
            string_view            _name;
            string                 _displayName;
            string                 _tooltip;
            uint32                 _line{ 0 };
            uint8                  _bHasDisplayName : 1;
            uint8                  _bHidden         : 1;
            [[maybe_unused]] uint8 _reserved        : 6;

            GatheredEnumerator()
                : _bHasDisplayName{ SW_FALSE }
                , _bHidden{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        /**
         * @class TextGathererCodeScanner
         * @brief C++ 텍스트를 한 번 훑으며 주석, 문자열, 전처리 줄을 건너뛰고 매크로 호출의 문자열 리터럴 인자를 읽습니다.
         * @details `ENUM()` 열거형 본문의 `ENUMERATOR( DisplayName = "…" )` 도 읽어 키 `Enum.<열거형>.<열거자>` 로 모은다(`LocalizedText::makeEnumKey`).
         */
        class TextGathererCodeScanner
        {
        public:
            static constexpr utf8 kDoubleQuote = 0x22; ///< `"` 입니다. 문자 리터럴로 적으면 린트의 텍스트 토큰이 어긋납니다.
            static constexpr utf8 kSingleQuote = 0x27;

            TextGathererCodeScanner( string_view text, string_view originName, TextGatherer& gatherer )
                : _cursor{ text }
                , _originName{ originName }
                , _pGatherer{ &gatherer }
                , _line{ 1 }
                , _bLineStart{ SW_TRUE }
                , _bPreprocessorLine{ SW_FALSE }
                , _bEnumMacroPending{ SW_FALSE }
            {
            }

            void scan()
            {
                while ( _cursor.isAtEnd() == false )
                {
                    const utf8 character = _cursor.peek();
                    if ( character == '\n' )
                    {
                        advanceLine();
                        continue;
                    }
                    if ( isPair( '/', '/' ) )
                    {
                        skipToLineEnd();
                        continue;
                    }
                    if ( isPair( '/', '*' ) )
                    {
                        skipBlockComment();
                        continue;
                    }
                    if ( character == '#' && _bLineStart )
                    {
                        _bPreprocessorLine = SW_TRUE;
                        _cursor.advance();
                        continue;
                    }
                    const bool bWhitespaceCharacter = character == ' ' || character == '\t' || character == '\r';
                    if ( bWhitespaceCharacter )
                    {
                        _cursor.advance();
                        continue;
                    }
                    _bLineStart              = SW_FALSE;
                    const bool bLiteralStart = character == kDoubleQuote || character == kSingleQuote || isRawStringStart();
                    if ( bLiteralStart )
                    {
                        string ignored;
                        (void)readLiteral( ignored ); // 건너뛰는 리터럴이다. 닫히지 않았으면 그 줄 끝에서 멈추고 훑기를 이어 간다
                        continue;
                    }
                    const string_view identifier = _cursor.readIdentifier();
                    if ( identifier.empty() == false )
                    {
                        if ( _bPreprocessorLine != SW_FALSE )
                            continue;
                        if ( isCodeMacro( identifier ) )
                            readMacroCall( identifier );
                        else if ( identifier == kCommandMacro )
                            readRegistration( kCommandMacro, 2, "Editor command name", "Editor command tooltip" ); // 앞 두 칸은 이름 · id
                        else if ( identifier == kPanelMacro )
                            readRegistration( kPanelMacro, 1, "Editor panel name", "Editor panel tooltip" ); // 앞 한 칸은 클래스
                        else if ( identifier == kToolModeMacro )
                            readRegistration( kToolModeMacro, 1, "Editor tool mode name", "Editor tool mode tooltip" ); // 앞 한 칸은 모드 형식
                        else if ( identifier == kEnumMacro )
                            _bEnumMacroPending = SW_TRUE;
                        else if ( identifier == kEnumKeyword )
                            readEnumDeclaration();
                        continue;
                    }
                    _cursor.advance();
                }
            }

        private:
            static constexpr string_view kCommandMacro    = "SW_EDITOR_COMMAND";
            static constexpr string_view kPanelMacro      = "SW_EDITOR_PANEL";
            static constexpr string_view kToolModeMacro   = "SW_EDITOR_TOOL_MODE";
            static constexpr string_view kEnumMacro       = "ENUM";
            static constexpr string_view kEnumKeyword     = "enum";
            static constexpr string_view kEnumeratorMacro = "ENUMERATOR";

            static bool isCodeMacro( string_view identifier )
            {
                for ( const utf8* pMacro : TextGatherer::kArrCodeMacro )
                {
                    if ( identifier == pMacro )
                        return true;
                }
                return false;
            }

            /** @brief 지금 위치의 두 글자가 @p first 와 @p second 인지 확인합니다(주석 표시이며, 텍스트로 적으면 린트가 그것을 주석으로 읽습니다). */
            bool isPair( utf8 first, utf8 second ) const { return _cursor.peek() == first && _cursor.peek( 1 ) == second; }

            /** @brief 지금 위치 바로 앞 글자가 줄을 잇는 `\` 인지입니다. */
            bool isAfterLineContinuation() const { return _cursor.getPosition() > 0 && _cursor.getText()[_cursor.getPosition() - 1] == '\\'; }

            void advanceLine()
            {
                // 줄 끝의 `\` 는 전처리 줄을 잇는다.
                const bool bContinued = isAfterLineContinuation();
                _cursor.advance();
                ++_line;
                _bLineStart = SW_TRUE;
                if ( bContinued == false )
                    _bPreprocessorLine = SW_FALSE;
            }

            /** @brief 줄 바꿈 앞까지 건너뜁니다(줄 주석 · 전처리 줄). */
            void skipToLineEnd()
            {
                _cursor.skipWhile( []( utf8 ch )
                { return ch != '\n'; } );
            }

            void skipBlockComment()
            {
                _cursor.advance( 2 );
                while ( _cursor.isAtEnd() == false && isPair( '*', '/' ) == false )
                {
                    if ( _cursor.peek() == '\n' )
                        ++_line;
                    _cursor.advance();
                }
                _cursor.advance( 2 );
            }

            void skipSpaceAndComments()
            {
                while ( _cursor.isAtEnd() == false )
                {
                    const utf8 character    = _cursor.peek();
                    const bool bInlineSpace = character == ' ' || character == '\t' || character == '\r';
                    if ( character == '\n' )
                    {
                        ++_line;
                        _cursor.advance();
                    }
                    else if ( bInlineSpace )
                    {
                        _cursor.advance();
                    }
                    else if ( isPair( '/', '/' ) )
                    {
                        skipToLineEnd();
                    }
                    else if ( isPair( '/', '*' ) )
                    {
                        skipBlockComment();
                    }
                    else
                    {
                        break;
                    }
                }
            }

            bool isRawStringStart() const
            {
                return _cursor.startsWith( "R\"" ) || _cursor.startsWith( "u8R\"" ) || _cursor.startsWith( "LR\"" );
            }

            bool isStringLiteralStart() const { return _cursor.peek() == kDoubleQuote || _cursor.startsWith( "u8\"" ) || _cursor.startsWith( "L\"" ) || isRawStringStart(); }

            /** @brief 지금 위치의 문자열이나 문자 리터럴 하나를 읽어 해석한 텍스트를 @p outValue 에 붙입니다. */
            [[nodiscard]] bool readLiteral( string& outValue )
            {
                if ( _cursor.consume( "u8" ) == false )
                    (void)_cursor.consume( 'L' );
                if ( _cursor.startsWith( "R\"" ) )
                    return readRawLiteral( outValue );
                const utf8 quote = _cursor.peek();
                _cursor.advance();
                while ( _cursor.isAtEnd() == false && _cursor.peek() != quote )
                {
                    const utf8 character = _cursor.peek();
                    if ( character == '\n' )
                        return false; // 닫히지 않은 리터럴이다
                    if ( character != '\\' )
                    {
                        outValue.push_back( character );
                        _cursor.advance();
                        continue;
                    }
                    readEscape( outValue );
                }
                return _cursor.consume( quote );
            }

            void readEscape( string& outValue )
            {
                _cursor.advance(); // '\'
                if ( _cursor.isAtEnd() )
                    return;
                const utf8 escaped = _cursor.peek();
                _cursor.advance();
                switch ( escaped )
                {
                    case 'n':
                    {
                        outValue.push_back( '\n' );
                        break;
                    }
                    case 't':
                    {
                        outValue.push_back( '\t' );
                        break;
                    }
                    case 'r':
                    {
                        outValue.push_back( '\r' );
                        break;
                    }
                    case '0':
                    {
                        outValue.push_back( '\0' );
                        break;
                    }
                    case 'x':
                    {
                        appendHexEscape( outValue, 2, false );
                        break;
                    }
                    case 'u':
                    {
                        appendHexEscape( outValue, 4, true );
                        break;
                    }
                    case 'U':
                    {
                        appendHexEscape( outValue, 8, true );
                        break;
                    }
                    default:
                    {
                        outValue.push_back( escaped );
                        break;
                    }
                }
            }

            void appendHexEscape( string& outValue, uint32 maxDigits, bool bCodepoint )
            {
                uint32 value{ 0 };
                uint32 digitCount{ 0 };
                uint32 digit{ 0 };
                while ( digitCount < maxDigits && CharUtil::tryParseHexDigit( _cursor.peek(), digit ) )
                {
                    value = value * StringUtil::kHexBase + digit;
                    ++digitCount;
                    _cursor.advance();
                }
                if ( bCodepoint )
                    StringUtil::appendUTF8( outValue, value );
                else
                    outValue.push_back( static_cast<utf8>( value ) );
            }

            [[nodiscard]] bool readRawLiteral( string& outValue )
            {
                _cursor.advance( 2 ); // R"
                const string_view rest         = _cursor.getRest();
                const size_t      delimiterEnd = rest.find( '(' );
                if ( delimiterEnd == string_view::npos )
                    return false;
                // 구분자는 C++ 규칙으로 16 자까지다. 더 길면 원시 문자열이 아니므로(잘못 읽은 `R"`) 리터럴로 읽지 않는다.
                fixed_string<constant::buffer::kMax32> closing;
                if ( formatstring( closing, ")%#\"", rest.substr( 0, delimiterEnd ) ).isTruncated() )
                    return false;
                const size_t bodyStart = delimiterEnd + 1;
                const size_t bodyEnd   = rest.find( closing.view(), bodyStart );
                if ( bodyEnd == string_view::npos )
                    return false;
                const string_view body = rest.substr( bodyStart, bodyEnd - bodyStart );
                _line += StringUtil::countChar( body, '\n' );
                outValue.append( body );
                _cursor.advance( bodyEnd + closing.size() );
                return true;
            }

            /** @brief 이어 붙은 문자열 리터럴(`"a" "b"`)을 하나로 읽습니다. 리터럴이 아니면 false 입니다. */
            [[nodiscard]] bool readConcatenatedLiteral( string& outValue )
            {
                skipSpaceAndComments();
                if ( isStringLiteralStart() == false )
                    return false;
                while ( isStringLiteralStart() )
                {
                    if ( readLiteral( outValue ) == false )
                        return false;
                    skipSpaceAndComments();
                }
                return true;
            }

            /** @brief 코드의 키(`SW_LOCTEXT( "Namespace", "Key", … )`)를 표의 키(`Namespace.Key`)로 잇습니다. 이름공간이 비면 키 그대로입니다. */
            static string makeFullKey( string_view textNamespace, string_view key )
            {
                if ( textNamespace.empty() )
                    return string( key );
                string fullKey( textNamespace );
                fullKey.push_back( '.' );
                fullKey.append( key );
                return fullKey;
            }

            string makeLocation( uint32 line ) const
            {
                StringBuilder<constant::buffer::kMax256> location;
                location.appendFormat( "%#:%#", string( _originName ), line );
                return location.toString();
            }

            void readMacroCall( string_view macroName )
            {
                const uint32 callLine = _line;
                skipSpaceAndComments();
                if ( _cursor.consume( '(' ) == false )
                    return; // 매크로 이름만 쓴 경우다(문서나 다른 매크로의 인자)
                // `SW_LOCKEY` 와 `SW_LOCKEYFORMAT` 은 원문을 코드에 두지 않는다. 키만 읽어 "테이블에 있어야 하는 참조" 로 모은다.
                const bool   bKeyOnly     = macroName == "SW_LOCKEY" || macroName == "SW_LOCKEYFORMAT" || macroName == "SW_LOCKEYREF" || macroName == "SW_LOCALIZED_MESSAGE";
                const uint32 literalCount = bKeyOnly ? 2u : 3u;
                string       arrArgument[3];
                for ( uint32 argumentIndex = 0; argumentIndex < literalCount; ++argumentIndex )
                {
                    if ( readConcatenatedLiteral( arrArgument[argumentIndex] ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> issueText;
                        formatstring( issueText, "%# arguments must be string literals - the text is not gathered", macroName );
                        _pGatherer->addIssue( makeLocation( callLine ), issueText, LogLevel::Error );
                        return;
                    }
                    const bool bLast       = argumentIndex + 1 == literalCount;
                    const bool bBrokenList = _cursor.isAtEnd() || ( bLast == false && _cursor.peek() != ',' );
                    if ( bBrokenList )
                    {
                        fixed_string<constant::buffer::kMax256> issueText;
                        formatstring( issueText, "%#%#", macroName,
                                      bKeyOnly ? " needs ( \"Namespace\", \"Key\" )" : " needs ( \"Namespace\", \"Key\", \"Source\" )" );
                        _pGatherer->addIssue( makeLocation( callLine ), issueText, LogLevel::Error );
                        return;
                    }
                    if ( bLast == false )
                        _cursor.advance();
                }
                if ( arrArgument[1].empty() )
                {
                    fixed_string<constant::buffer::kMax256> issueText;
                    formatstring( issueText, "%# has an empty key", macroName );
                    _pGatherer->addIssue( makeLocation( callLine ), issueText, LogLevel::Error );
                    return;
                }
                if ( bKeyOnly )
                {
                    _pGatherer->addKeyReference( makeFullKey( arrArgument[0], arrArgument[1] ), _originName );
                    return;
                }
                const expected<void> valid = TextFormatter::validatePattern( arrArgument[2] );
                if ( valid.has_value() == false )
                {
                    fixed_string<constant::buffer::kMax512> issueText;
                    formatstring( issueText, "source text is not a valid message pattern: %#", valid.error().detail() );
                    _pGatherer->addIssue( makeLocation( callLine ), issueText, LogLevel::Error );
                }
                _pGatherer->addKeyedText( makeFullKey( arrArgument[0], arrArgument[1] ), arrArgument[2], {}, _originName );
            }

            /**
             * @brief 에디터 등록 줄(`SW_EDITOR_COMMAND( 이름, id, 라벨, 툴팁, … )` · `SW_EDITOR_PANEL( 클래스, 이름, 툴팁, … )` · `SW_EDITOR_TOOL_MODE( 형식, 이름, 툴팁, … )`)의 이름과 툴팁을 모읍니다. 영어 원문이 키다
             *        (`EditorDataLocalization::localize`).
             * @details 언리얼 `UI_COMMAND` 의 글을 GatherText 가 모으는 자리다. 글 앞의 칸 @p skippedCount 개는 상수일 수 있어 읽지 않고 건너뛴다.
             */
            void readRegistration( string_view macroName, uint32 skippedCount, string_view labelContext, string_view tooltipContext )
            {
                const uint32 callLine = _line;
                skipSpaceAndComments();
                if ( _cursor.consume( '(' ) == false )
                    return;
                for ( uint32 index = 0; index < skippedCount; ++index )
                {
                    skipValue();
                    (void)_cursor.consume( ',' );
                }
                string     label;
                string     tooltip;
                const bool bRead = readConcatenatedLiteral( label ) && _cursor.consume( ',' ) && readConcatenatedLiteral( tooltip );
                if ( bRead == false )
                {
                    fixed_string<constant::buffer::kMax256> issueText;
                    formatstring( issueText, "%# 의 이름과 툴팁은 문자열 리터럴이어야 한다 - 글을 모으지 못했다", macroName );
                    _pGatherer->addIssue( makeLocation( callLine ), issueText, LogLevel::Error );
                    return;
                }
                _pGatherer->addTextOrKey( label, labelContext, _originName );
                _pGatherer->addTextOrKey( tooltip, tooltipContext, _originName );
            }

            /** @brief 전처리 줄 하나를 건너뜁니다(X 매크로로 열거자를 펼치는 본문). 줄 끝의 `\` 는 줄을 잇는다. */
            void skipPreprocessorLine()
            {
                while ( _cursor.isAtEnd() == false )
                {
                    skipToLineEnd();
                    const bool bContinued = isAfterLineContinuation();
                    if ( _cursor.consume( '\n' ) )
                        ++_line;
                    if ( bContinued == false )
                        return;
                }
            }

            /**
             * @brief `enum [class] 이름 [: 형] { … }` 을 읽습니다. 앞 선언(`;`)이면 아무것도 하지 않습니다.
             * @details 바로 앞에 `ENUM()` 이 있었는지는 `_bEnumMacroPending` 이 든다 — 리플렉션이 없는 열거형은 실행 중에 키를 만들 이름이 없다.
             */
            void readEnumDeclaration()
            {
                const bool   bReflected = _bEnumMacroPending != SW_FALSE;
                const uint32 line       = _line;
                _bEnumMacroPending      = SW_FALSE;
                string_view enumName;
                bool        bAfterColon{ false };
                while ( true )
                {
                    skipSpaceAndComments();
                    if ( _cursor.isAtEnd() )
                        return;
                    const utf8 character = _cursor.peek();
                    if ( character == '{' )
                        break;
                    const bool bNotDefinition = character == ';' || character == ')' || character == ',' || character == '>' || character == '=';
                    if ( bNotDefinition )
                        return;
                    const string_view word = _cursor.readIdentifier();
                    if ( word.empty() == false )
                    {
                        const bool bNameExpected = bAfterColon == false && enumName.empty();
                        const bool bTypeKeyword  = word == "class" || word == "struct";
                        if ( bNameExpected && bTypeKeyword == false )
                            enumName = word;
                        continue;
                    }
                    bAfterColon = bAfterColon || character == ':';
                    _cursor.advance();
                }
                _cursor.advance(); // '{'
                vector<GatheredEnumerator> listEnumerator;
                readEnumBody( listEnumerator );
                addEnumTexts( enumName, bReflected, line, listEnumerator );
            }

            /** @brief 열거형 본문을 닫는 `}` 까지 읽어 열거자를 모읍니다. 값 식 · 매크로 인자는 괄호 깊이를 세며 건너뜁니다. */
            void readEnumBody( vector<GatheredEnumerator>& outListEnumerator )
            {
                while ( true )
                {
                    skipSpaceAndComments();
                    if ( _cursor.isAtEnd() || _cursor.consume( '}' ) )
                        return;
                    if ( _cursor.peek() == '#' )
                    {
                        skipPreprocessorLine();
                        continue;
                    }
                    const string_view name = _cursor.readIdentifier();
                    if ( name.empty() )
                    {
                        _cursor.advance(); // 쉼표
                        continue;
                    }
                    GatheredEnumerator& enumerator = outListEnumerator.emplace_back();
                    enumerator._line               = _line;
                    enumerator._name               = name;
                    skipSpaceAndComments();
                    if ( _cursor.startsWith( kEnumeratorMacro ) )
                    {
                        (void)_cursor.readIdentifier(); // 위에서 본 매크로 이름을 넘긴다
                        readEnumeratorArguments( enumerator );
                    }
                    skipValue();
                }
            }

            /** @brief `ENUMERATOR( DisplayName = "…", Tooltip = "…", Hidden, Meta = "…" )` 의 인자를 읽습니다. 글이 아닌 값은 건너뜁니다. */
            void readEnumeratorArguments( GatheredEnumerator& outEnumerator )
            {
                skipSpaceAndComments();
                if ( _cursor.consume( '(' ) == false )
                    return;
                while ( true )
                {
                    skipSpaceAndComments();
                    if ( _cursor.isAtEnd() || _cursor.consume( ')' ) )
                        return;
                    const string_view key = _cursor.readIdentifier();
                    if ( key.empty() )
                    {
                        _cursor.advance(); // 쉼표
                        continue;
                    }
                    skipSpaceAndComments();
                    string value;
                    bool   bText{ false };
                    if ( _cursor.consume( '=' ) )
                    {
                        bText = readConcatenatedLiteral( value );
                        if ( bText == false )
                        {
                            value = string( _cursor.readIdentifier() ); // `Hidden = false` 처럼 글이 아닌 값
                            skipValue();                                // `Data = { NAME( A, b ), nullptr }` 의 안쪽 쉼표 · 괄호는 다음 인자가 아니다
                        }
                    }
                    if ( key == "DisplayName" && bText )
                    {
                        outEnumerator._displayName     = std::move( value );
                        outEnumerator._bHasDisplayName = SW_TRUE;
                    }
                    else if ( key == "Tooltip" && bText )
                    {
                        outEnumerator._tooltip = std::move( value );
                    }
                    else if ( key == "Hidden" )
                    {
                        outEnumerator._bHidden = value != "false" ? SW_TRUE : SW_FALSE;
                    }
                }
            }

            /** @brief 값 식 하나(열거자의 `= 값` · 매크로 인자)를 바깥 쉼표나 바깥을 닫는 `)` · `}` 앞까지 건너뜁니다. */
            void skipValue()
            {
                uint32 depth{ 0 };
                while ( true )
                {
                    skipSpaceAndComments();
                    if ( _cursor.isAtEnd() )
                        return;
                    const utf8 character = _cursor.peek();
                    const bool bOpen     = character == '(' || character == '{';
                    const bool bClose    = character == ')' || character == '}';
                    const bool bValueEnd = character == ',' || bClose;
                    if ( depth == 0 && bValueEnd )
                        return;
                    if ( character == kDoubleQuote || character == kSingleQuote )
                    {
                        string ignored;
                        (void)readLiteral( ignored ); // 닫히지 않은 리터럴은 그 줄 끝에서 멈춘다
                        continue;
                    }
                    if ( bOpen )
                        ++depth;
                    else if ( bClose )
                        --depth;
                    _cursor.advance();
                }
            }

            /**
             * @brief 열거형 하나의 보일 글을 모읍니다. 한 열거자라도 `DisplayName` 을 적었으면 숨기지 않은 열거자 모두가 적어야 한다(`Count` 표식 제외).
             * @details 실행 중 조회(`LocalizedText::findEnum`)는 값마다 키를 찾는다. 빠진 열거자는 배포에서 이름 글자가 그대로 보이므로 수집 오류로 막는다.
             */
            void addEnumTexts( string_view enumName, bool bReflected, uint32 line, const vector<GatheredEnumerator>& listEnumerator )
            {
                const bool bAnyDisplayName = ContainerUtil::containsIf( listEnumerator, []( const GatheredEnumerator& enumerator )
                { return enumerator._bHasDisplayName != SW_FALSE; } );
                if ( bAnyDisplayName == false )
                    return;
                if ( bReflected == false || enumName.empty() )
                {
                    fixed_string<constant::buffer::kMax256> issueText;
                    formatstring( issueText, "enum '%#' has ENUMERATOR( DisplayName ) but no ENUM() - the runtime has no name to build the key from", enumName );
                    _pGatherer->addIssue( makeLocation( line ), issueText, LogLevel::Error );
                    return;
                }
                for ( const GatheredEnumerator& enumerator : listEnumerator )
                {
                    const string key = LocalizedText::makeEnumKey( enumName, enumerator._name );
                    if ( enumerator._bHasDisplayName == SW_FALSE )
                    {
                        if ( enumerator._bHidden != SW_FALSE || enumerator._name == "Count" )
                            continue;
                        fixed_string<constant::buffer::kMax512> issueText;
                        formatstring( issueText, "enumerator '%#::%#' has no DisplayName while others in the enum do - add one (key %#) or mark it Hidden", enumName,
                                      enumerator._name, key );
                        _pGatherer->addIssue( makeLocation( enumerator._line ), issueText, LogLevel::Error );
                        continue;
                    }
                    const expected<void> valid = TextFormatter::validatePattern( enumerator._displayName );
                    if ( valid.has_value() == false )
                    {
                        fixed_string<constant::buffer::kMax512> issueText;
                        formatstring( issueText, "DisplayName of '%#' is not a valid message pattern: %#", key, valid.error().detail() );
                        _pGatherer->addIssue( makeLocation( enumerator._line ), issueText, LogLevel::Error );
                    }
                    _pGatherer->addKeyedText( key, enumerator._displayName, {}, _originName );
                    if ( enumerator._tooltip.empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> tooltipKey;
                        tooltipKey.appendFormat( "%#.%#", key, editor::EditorDataLocalization::kEnumTooltipSuffix );
                        _pGatherer->addKeyedText( tooltipKey.view(), enumerator._tooltip, {}, _originName );
                    }
                }
            }

        private:
            TextCursor    _cursor;
            string_view   _originName;
            TextGatherer* _pGatherer;
            uint32        _line; ///< 훑으며 센다 — 위치마다 처음부터 세면(`TextCursor::getLineAndColumn`) 리터럴 수만큼 파일을 다시 읽는다
            uint8         _bLineStart        : 1;
            uint8         _bPreprocessorLine : 1;
            uint8         _bEnumMacroPending : 1; ///< 바로 앞에 `ENUM(` 이 있었다 — 다음 `enum` 이 리플렉션 열거형이다
        };

        struct TextGathererInternal
        {
            static bool isStringProperty( const PropertyInfo& property )
            {
                // 글 타입 판정은 내장 타입 표의 자리로 한다(별칭도 같은 자리) — 이름 리터럴을 두지 않는다. 키를 드는 칸은 hashed_string 이기도 하다(오디오 자막 키).
                if ( property._container._category != ContainerCategory::None )
                    return false;
                const ReflectBuiltinIndex builtinIndex = property.resolveValueTypes( editor::EditorSubsystem::getSubsystem<TypeRegistry>() )._builtinIndex;
                return builtinIndex == ReflectBuiltinOf<string>::kIndex || builtinIndex == ReflectBuiltinOf<hashed_string>::kIndex;
            }

            static string_view readPropertyValue( const XMLNode& node, const PropertyInfo& property )
            {
                string_view value = node.getAttributeText( property._name.c_str() );
                if ( value.empty() )
                {
                    const utf8* pChildText = node.findChildText( property._name.c_str() );
                    if ( pChildText != nullptr )
                        value = string_view( pChildText );
                }
                return value;
            }

            /** @brief `LocalizableIf` 가 가리키는 불리언 칸이 @p node 에 거짓으로 적혔는지 봅니다. 적지 않았거나 바인딩 식이면 번역한다. */
            static bool isTurnedOff( const XMLNode& node, const TypeInfo& type, const PropertyInfo& property )
            {
                const string* pSwitchName = property._metadata->getEditor()._customMeta.find( hashed_string( TextGatherer::kMetaLocalizableIf ) );
                if ( pSwitchName == nullptr )
                    return false;
                const PropertyInfo& switchProperty = type.requireCodeProperty( hashed_string( pSwitchName->c_str() ) ); // 메타의 이름은 코드가 적었다
                bool                bLocalized{ true };
                return StringUtil::tryParseBool( readPropertyValue( node, switchProperty ), bLocalized ) && bLocalized == false;
            }

            /** @brief 글 칸 값 하나를 `Localizable` 이면 모으고, 메타가 없는데 사람이 읽는 글로 보이면 경고합니다. @p bTurnedOff 는 `LocalizableIf` 가 끈 것이다. */
            static void gatherValue( const PropertyInfo& property, string_view value, string_view context, bool bTurnedOff, string_view originName, TextGatherer& gatherer )
            {
                const PropertyEditorMetadata& editorMeta = property._metadata->getEditor();
                if ( editorMeta._customMeta.find( hashed_string( TextGatherer::kMetaLocalizable ) ) != nullptr )
                {
                    if ( bTurnedOff )
                        return;
                    const string* pMaxLength = editorMeta._customMeta.find( hashed_string( TextGatherer::kMetaMaxLength ) );
                    int32         maxLength{ 0 };
                    if ( pMaxLength != nullptr && StringUtil::parseInt( *pMaxLength, maxLength ) == false )
                        maxLength = 0;
                    gatherer.addTextOrKey( value, context, originName, static_cast<uint32>( maxLength > 0 ? maxLength : 0 ) );
                    return;
                }
                const bool bExempt = editorMeta._customMeta.find( hashed_string( TextGatherer::kMetaNotLocalizable ) ) != nullptr;
                if ( bExempt == false && TextGatherer::isLikelyUserFacingText( value ) )
                {
                    fixed_string<constant::buffer::kMax512> issueText;
                    formatstring( issueText, "possible hardcoded user-facing text in %#: '%#' - mark the property Meta = \"Localizable\" (or \"NotLocalizable\")", context, value );
                    gatherer.addIssue( originName, issueText, LogLevel::Warning );
                }
            }

            /**
             * @brief 동작 목록 칸(`GameActionList`) 값의 호출마다 칸 구조체를 풀어 글 칸을 `gatherValue` 로 넘깁니다. 맥락은 `동작이름.칸이름` 이다.
             * @details 읽지 못한 호출은 경고만 한다 — 오류는 그 칸을 읽는 런타임(`GameActionCall::compileText`)이 낸다.
             */
            static void gatherActionList( string_view value, string_view originName, TextGatherer& gatherer )
            {
                const SerializeContext& serializeContext = SerializeContext::getDefault( SerializePurpose::Authoring );
                for ( const string_view callText : GameActionCall::splitCallList( value ) )
                {
                    const ActionEntry*   pEntry = nullptr;
                    InstancedStruct      params;
                    const expected<void> read = GameActionCall::tryReadProperties( callText, pEntry, params );
                    if ( read.has_value() == false )
                    {
                        fixed_string<constant::buffer::kMax512> issueText;
                        formatstring( issueText, "action '%#' cannot be read for text gathering: %#", callText, read.error() );
                        gatherer.addIssue( originName, issueText, LogLevel::Warning );
                        continue;
                    }
                    params.getType()->forEachProperty( [&]( const PropertyInfo& param )
                    {
                        if ( isStringProperty( param ) == false )
                            return;
                        const string text = PropertySerializer::formatPropertyText( param, ObjectAddress{ params.getInstance() }, serializeContext );
                        if ( text.empty() )
                            return;
                        StringBuilder<constant::buffer::kMax256> context; // 번역 표에 남는 맥락이라 자르지 않는다
                        context.appendFormat( "%#.%#", pEntry->_pName, param._name.c_str() );
                        gatherValue( param, text, context.view(), false, originName, gatherer );
                    } );
                }
            }

            /**
             * @brief `Localizable` 인 글 목록 칸(`vector<string>`)의 항목(`<칸><item>글</item></칸>`)을 하나씩 모은다.
             * @details 메타 없는 목록은 이름 · id 목록이 대부분이라 보지 않는다(글 추정 경고도 없다).
             */
            static void gatherTextList( const XMLNode& node, const TypeInfo& type, const PropertyInfo& property, string_view originName, TextGatherer& gatherer )
            {
                const bool bLocalizable = property._metadata->getEditor()._customMeta.find( hashed_string( TextGatherer::kMetaLocalizable ) ) != nullptr;
                if ( bLocalizable == false || property.findFlatSequence() == nullptr )
                    return;
                StringBuilder<constant::buffer::kMax256> context; // 번역 표에 남는 맥락이라 자르지 않는다
                context.appendFormat( "%#.%#", type._name.c_str(), property._name.c_str() );
                const bool bTurnedOff = isTurnedOff( node, type, property );
                for ( const XMLNode item : node.findChild( property._name.c_str() ).children( kXMLItemTag ) )
                {
                    const string_view value{ item.getText() };
                    if ( value.empty() == false && value.front() != '{' )
                        gatherValue( property, value, context.view(), bTurnedOff, originName, gatherer );
                }
            }

            static void gatherNode( const XMLNode& node, string_view originName, TextGatherer& gatherer, uint32 depth )
            {
                if ( gatherer.allowsXMLDepth( originName, depth ) == false )
                    return;
                const utf8*     pName = node.getName();
                const TypeInfo* pType = StringUtil::isNullOrEmpty( pName ) ? nullptr : editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( pName ) );
                if ( pType != nullptr )
                {
                    pType->forEachProperty( [&node, originName, &gatherer, pType]( const PropertyInfo& property )
                    {
                        if ( isStringProperty( property ) == false )
                        {
                            gatherTextList( node, *pType, property, originName, gatherer );
                            return;
                        }
                        const string_view value = readPropertyValue( node, property );
                        // `{` 로 시작하는 값은 UI 문서의 바인딩 식이다(`{bind:_health}`). 텍스트가 아니다.
                        if ( value.empty() || value.front() == '{' )
                            return;
                        if ( property._metadata->getEditor()._customMeta.find( hashed_string( GameActionCall::kListMetaName ) ) != nullptr )
                        {
                            gatherActionList( value, originName, gatherer );
                            return;
                        }
                        StringBuilder<constant::buffer::kMax256> context; // 번역 표에 남는 맥락이라 자르지 않는다
                        context.appendFormat( "%#.%#", pType->_name.c_str(), property._name.c_str() );
                        gatherValue( property, value, context.view(), isTurnedOff( node, *pType, property ), originName, gatherer );
                    } );
                }
                for ( const XMLNode child : node.children() )
                {
                    gatherNode( child, originName, gatherer, depth + 1 );
                }
            }

            static void appendOrigin( vector<string>& inoutListOrigin, string_view origin )
            {
                if ( origin.empty() == false )
                    VectorUtil::addUnique( inoutListOrigin, origin );
            }

            static bool hasKey( const vector<const SourceStringTable*>& listTable, string_view key )
            {
                return ContainerUtil::containsIf( listTable, [key]( const SourceStringTable* pTable )
                { return pTable != nullptr && pTable->findEntry( key ) != nullptr; } );
            }

            /** @brief 한글(음절 · 자모)이 한 글자라도 있으면 true 입니다. */
            static bool containsHangul( string_view text )
            {
                static constexpr TextItemizer::CodepointRange kArrHangul[] = {
                    {0x1100u, 0x11FFu}, // 자모
                    {0x3130u, 0x318Fu}, // 호환 자모
                    {0xA960u, 0xA97Fu}, // 자모 확장 A
                    {0xAC00u, 0xD7FFu}, // 음절 · 자모 확장 B
                };
                for ( size_t offset = 0; offset < text.size(); )
                {
                    const uint32 codepoint = StringUtil::decodeUTF8( text, offset );
                    for ( const TextItemizer::CodepointRange& range : kArrHangul )
                    {
                        if ( range.contains( codepoint ) )
                            return true;
                    }
                }
                return false;
            }
        };
    } // namespace

    bool TextGatherReport::hasErrors() const
    {
        return ContainerUtil::containsIf( _listIssue, [&]( const TextGatherIssue& issue )
        { return issue._severity == LogLevel::Error; } );
    }

    TextGatherer::TextGatherer()
        : _listText{}
        , _mapTextIndex{}
        , _listIssue{}
        , _fileCount{ 0 }
    {
    }

    void TextGatherer::gatherCodeText( string_view sourceText, string_view originName )
    {
        TextGathererCodeScanner scanner( sourceText, originName, *this );
        scanner.scan();
    }

    void TextGatherer::gatherReflectedXML( const XMLNode& root, string_view originName )
    {
        TextGathererInternal::gatherNode( root, originName, *this, 0 );
    }

    bool TextGatherer::isLikelyUserFacingText( string_view value )
    {
        const bool bPathLike = value.find( '/' ) != string_view::npos || value.find( '\\' ) != string_view::npos || value.find( '_' ) != string_view::npos;
        if ( bPathLike || value.find( ' ' ) == string_view::npos )
            return false;
        uint32 wordCount{ 0 };
        uint32 letterRun{ 0 };
        for ( const utf8 character : value )
        {
            const bool bLetter = CharUtil::isAlpha( character ) || CharUtil::isASCII( character ) == false;
            if ( bLetter )
            {
                ++letterRun;
                continue;
            }
            wordCount += letterRun >= 2 ? 1u : 0u;
            letterRun = 0;
        }
        wordCount += letterRun >= 2 ? 1u : 0u;
        return wordCount >= 2;
    }

    GatheredText& TextGatherer::getOrCreateText( string_view key, GatheredTextType type, string_view origin, bool& outbAdded )
    {
        const auto it = _mapTextIndex.find( key );
        outbAdded     = it == _mapTextIndex.end();
        if ( outbAdded == false )
        {
            GatheredText& existing = _listText[it->second];
            TextGathererInternal::appendOrigin( existing._listOrigin, origin );
            // 키가 있는 글(코드)이 참조보다 강하다.
            if ( type == GatheredTextType::Keyed )
                existing._type = type;
            return existing;
        }
        _mapTextIndex[string( key )] = _listText.size();
        GatheredText& added          = _listText.emplace_back();
        added._key                   = string( key );
        added._type                  = type;
        TextGathererInternal::appendOrigin( added._listOrigin, origin );
        return added;
    }

    void TextGatherer::addKeyedText( string_view key, string_view source, string_view context, string_view origin, uint32 maxLength )
    {
        bool          bAdded{ false };
        GatheredText& text               = getOrCreateText( key, GatheredTextType::Keyed, origin, bAdded );
        const bool    bConflictingSource = bAdded == false && text._source.empty() == false && text._source != source;
        if ( bConflictingSource )
        {
            fixed_string<constant::buffer::kMax1024> issueText;
            formatstring( issueText, "key '%#' has two different source texts ('%#' and '%#') - the first one is kept", key, text._source, source );
            addIssue( origin, issueText, LogLevel::Error );
            return;
        }
        text._source = string( source );
        if ( text._context.empty() )
            text._context = string( context );
        if ( maxLength != 0 )
            text._maxLength = maxLength;
    }

    void TextGatherer::addTextOrKey( string_view textOrKey, string_view context, string_view origin, uint32 maxLength )
    {
        bool          bAdded{ false };
        GatheredText& text = getOrCreateText( textOrKey, GatheredTextType::TextOrKey, origin, bAdded );
        if ( bAdded )
        {
            text._source  = string( textOrKey );
            text._context = string( context );
        }
        const bool bShorter = text._maxLength == 0 || maxLength < text._maxLength;
        if ( maxLength != 0 && bShorter )
            text._maxLength = maxLength;
        if ( bAdded == false )
            return;
        const expected<void> valid = TextFormatter::validatePattern( textOrKey );
        if ( valid.has_value() == false )
        {
            fixed_string<constant::buffer::kMax512> issueText;
            formatstring( issueText, "text '%#' is not a valid message pattern: %#", textOrKey, valid.error().detail() );
            addIssue( origin, issueText, LogLevel::Error );
        }
    }

    void TextGatherer::addKeyReference( string_view key, string_view origin )
    {
        bool bAdded{ false };
        (void)getOrCreateText( key, GatheredTextType::KeyReference, origin, bAdded );
    }

    void TextGatherer::addIssue( string_view location, string_view message, LogLevel severity )
    {
        TextGatherIssue& issue = _listIssue.emplace_back();
        issue._location        = string( location );
        issue._message         = string( message );
        issue._severity        = severity;
    }

    bool TextGatherer::allowsXMLDepth( string_view location, uint32 depth )
    {
        if ( kXMLLimits.allowsDepth( depth ) )
            return true;
        StringBuilder<constant::buffer::kMax128> message;
        message.appendFormat( "XML is nested deeper than %# levels - the deeper text was not gathered", kXMLLimits._maxDepth );
        addIssue( location, message.view(), LogLevel::Error );
        return false;
    }

    TextGatherReport TextGatherer::mergeInto( SourceStringTable& inoutGatherTable, const vector<const SourceStringTable*>& listOtherTable ) const
    {
        TextGatherReport report;
        report._listIssue = _listIssue;
        set<string>   uniqueSeen;
        const string& culture       = inoutGatherTable.getCulture();
        const bool    bEnglishTable = culture == "en" || StringUtil::startsWith( culture, "en-" );

        for ( const GatheredText& text : _listText )
        {
            const bool bInOther = TextGathererInternal::hasKey( listOtherTable, text._key );
            if ( bInOther )
            {
                // 손으로 쓴 다른 테이블의 키는 참조일 뿐이다. 코드가 다른 원문을 적었으면 알린다.
                for ( const SourceStringTable* pTable : listOtherTable )
                {
                    const SourceTextEntry* pEntry   = pTable != nullptr ? pTable->findEntry( text._key ) : nullptr;
                    const bool             bDiffers = pEntry != nullptr && text._type == GatheredTextType::Keyed && pEntry->_source != text._source;
                    if ( bDiffers )
                    {
                        StringBuilder<constant::buffer::kMax256> issueBuilder;
                        issueBuilder.appendFormat( "key '%#' is defined by another string table with a different source - the table wins", text._key );
                        report._listIssue.push_back( { text._listOrigin.empty() ? string{} : text._listOrigin.front(), issueBuilder.toString(), LogLevel::Warning } );
                    }
                }
                continue;
            }

            const auto       entryIt = inoutGatherTable.getMutableEntries().find( text._key );
            SourceTextEntry* pEntry  = entryIt != inoutGatherTable.getMutableEntries().end() ? &entryIt->second : nullptr;
            if ( pEntry == nullptr && text._type == GatheredTextType::KeyReference )
            {
                StringBuilder<constant::buffer::kMax256> issueBuilder;
                issueBuilder.appendFormat( "key '%#' is referenced but no string table defines it", text._key );
                report._listIssue.push_back( { text._listOrigin.empty() ? string{} : text._listOrigin.front(), issueBuilder.toString(), LogLevel::Error } );
                continue;
            }
            uniqueSeen.insert( text._key );
            // 원문 언어가 영어인 표에 한글 원문은 들이지 않는다 — 영어 화면과 번역의 원문에 한글이 그대로 나간다. 있던 줄은 고치지도 지우지도 않는다.
            const string& sourceText = pEntry != nullptr && text._type != GatheredTextType::Keyed ? pEntry->_source : text._source;
            if ( bEnglishTable && TextGathererInternal::containsHangul( sourceText ) )
            {
                StringBuilder<constant::buffer::kMax256> issueBuilder;
                issueBuilder.appendFormat( "원문 언어가 '%#' 인 프로젝트에 한글 원문이 있다(키 '%#') - 영어로 적고 한국어는 번역 표(PO)에 둔다", culture, text._key );
                report._listIssue.push_back( { text._listOrigin.empty() ? string{} : text._listOrigin.front(), issueBuilder.toString(), LogLevel::Error } );
                continue;
            }
            if ( pEntry == nullptr )
            {
                SourceTextEntry& added = inoutGatherTable.getOrCreateEntry( text._key );
                added._source          = text._source;
                added._context         = text._context;
                added._maxLength       = text._maxLength;
                added._listOrigin      = text._listOrigin;
                VectorUtil::sort( added._listOrigin );
                report._listAdded.push_back( text._key );
                continue;
            }
            if ( text._type == GatheredTextType::Keyed && pEntry->_source != text._source )
            {
                pEntry->_source = text._source;
                report._listChanged.push_back( text._key );
            }
            else
            {
                ++report._unchangedCount;
            }
            if ( pEntry->_context.empty() )
                pEntry->_context = text._context;
            if ( pEntry->_maxLength == 0 )
                pEntry->_maxLength = text._maxLength;
            pEntry->_listOrigin = text._listOrigin;
            VectorUtil::sort( pEntry->_listOrigin );
        }

        // 수집이 진 파일(읽기 · 파싱 실패, 깊이 초과)의 키는 "이번에 안 나온 키" 와 가를 수 없다. 수집 오류가 하나라도 있으면 지우지 않는다.
        const bool bGatherFailed = ContainerUtil::containsIf( _listIssue, []( const TextGatherIssue& issue )
        { return issue._severity == LogLevel::Error; } );
        if ( bGatherFailed )
        {
            report._listIssue.push_back( { string{}, string( "stale keys were not removed because gathering had errors" ), LogLevel::Error } );
            return report;
        }
        // 수집기가 넣었던 줄(위치가 있는 줄)이 이번에 나오지 않았으면 지운다. 손으로 넣은 줄은 둔다.
        vector<string> listStale;
        for ( const auto& [key, entry] : inoutGatherTable.getEntries() )
        {
            if ( entry._listOrigin.empty() == false && ContainerUtil::contains( uniqueSeen, key ) == false )
                listStale.push_back( key );
        }
        for ( const string& key : listStale )
        {
            (void)inoutGatherTable.removeEntry( key ); // 방금 테이블에서 찾은 키라 항상 지워진다
            report._listRemoved.push_back( key );
        }
        return report;
    }
} // namespace sw
