#include "pch.h"

#include "Core/CommandLine/CommandLine.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct CommandLineInternal
        {
            /** @brief 거절 이유 한 줄을 서식으로 만들어 @p outErrors 에 붙입니다. */
            template <typename... Args>
            static void appendParseError( vector<string>& outErrors, const string_view format, Args&&... args )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( format, std::forward<Args>( args )... );
                outErrors.push_back( textBuilder.toString() );
            }

            /** @brief argv 의 빈 칸이 아닌 인자를 UTF-8 로 @p outArguments 에 붙입니다(Windows 의 UTF-16 argv 는 바꿔 담는다). */
            template <typename TChar>
            static void appendOriginalArguments( vector<string>& outArguments, const int32 argc, TChar* pPpArgv[] )
            {
                for ( int32 tokenIndex = 1; tokenIndex < argc; ++tokenIndex )
                {
                    if ( pPpArgv[tokenIndex] == nullptr || pPpArgv[tokenIndex][0] == TChar( '\0' ) )
                        continue;
                    if constexpr ( std::is_same_v<TChar, utf16> )
                        outArguments.push_back( StringUtil::utf16ToUTF8( pPpArgv[tokenIndex] ) );
                    else
                        outArguments.push_back( string{ pPpArgv[tokenIndex] } );
                }
            }

            /** @brief 엔진이 서기 전 @p option 이 적힌 첫 줄(앞뒤 공백을 뗀 글)입니다. 없으면 빈 값이다 — `isFlagGivenBeforeParse` · `findValueBeforeParse` 의 찾기 하나. */
            static optional<string_view> findLineBeforeParse( int32 argc, utf8* pPpArgv[], const CommandLineOption& option )
            {
                const string_view spelling = option._pSpelling;
                for ( int32 tokenIndex = 1; tokenIndex < argc && pPpArgv != nullptr; ++tokenIndex )
                {
                    if ( pPpArgv[tokenIndex] == nullptr )
                        continue;
                    const string_view line = StringUtil::trim( string_view{ pPpArgv[tokenIndex] } );
                    if ( CommandLine::getArgumentName( line ) == spelling )
                        return line;
                }
                return nullopt;
            }
        };
    } // namespace

    // ============================================================================
    // initialize
    // 미리 정의된 커맨드라인 인자 표(ArgumentList.xxx)를 읽어, 모든 인자의 초기 정보와 명령줄 철자를 _argumentMap 에 등록한다.
    // 열거자 이름(WIDTH · WORKERS …)은 등록하지 않는다 — 명령줄 철자는 표의 줄마다 적은 것 하나다.
    //
    // 줄마다 "지금 넣는 위치 == 그 줄의 열거값" 인지 확인한다. 이 일치 덕분에 findArgument(enum) 이 이름 없이 O(1)
    // 인덱싱으로 끝난다. 이 일치가 깨지는 경우는 하나뿐이다. initialize 를 두 번 부르거나, 그 전에 addArgument 를
    // 먼저 부르는 것이다.
    //
    // 그래서 표를 먼저 비운다. 줄마다 거는 assert 는 Debug 에서만 살아 있고, Shipping 에서 어긋난 표는 조용히
    // 다른 인자의 값을 돌려준다. `tryGetArgument(WIDTH)` 가 VSYNC 를 읽는 식이다. 비우고 시작하면 최악의 경우라도
    // "먼저 넣은 커스텀 인자가 사라진다" 로 끝나고, initialize 는 몇 번을 불러도 같은 표가 된다.
    //
    // 개발 도구 · 테스트 · 서버의 인자는 이 표에 없다. 그 층이 `CommandLineOptionAutoRegister` 로 올린 것을 핵심 표 뒤에 붙인다 — 그 이미지가 없는 구성(배포)에서 그 철자를 주면 parse 가 모르는 인자로 거절한다.
    // ============================================================================
    void CommandLine::initialize()
    {
        _arguments.clear();
        _argumentMap.clear();
        _pendingGlobalMap.clear();
        _originalArguments.clear();
        _parseErrors.clear();
        _stageGlobalList.clear();
        _arguments.reserve( kEnumCount<CommandLineArgument> );

// 줄마다 단언을 펼치지 않고 함수 하나(`assertRegistrationOrder`)를 부른다 — 단언은 서식 버퍼를 지역에 두고, 최적화하지 않는 Debug 는 펼친 줄마다 따로 자리를 잡아
// 이 함수의 스택 틀이 인자 수에 비례해 자랐다(인자 여섯을 더하자 주 스레드 스택 1 MB 를 넘어 기동 전에 0xC00000FD 로 죽었다).
#define SW_REGISTER_ARGUMENT( name, valueSample, ... )           \
    assertRegistrationOrder( CommandLineArgument::name, #name ); \
    addArgument( std::initializer_list<string_view>{ __VA_ARGS__ }, valueSample );
#include "Core/CommandLine/ArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT

        for ( const CommandLineArgumentRange& range : kCommandLineArgumentRanges )
        {
            ArgumentRecord& argument = _arguments[static_cast<size_t>( range._argument )];
            SW_LOG_ASSERT( std::holds_alternative<int32>( argument._valueSample ) && range._minValue <= range._maxValue, "A range row needs an int32 argument and Min <= Max: %#",
                           getArgumentSpelling( range._argument ) );
            argument._minValue = range._minValue;
            argument._maxValue = range._maxValue;
        }

        // 층이 선언한 인자는 핵심 표 뒤에 붙는다(사슬은 읽기만 한다 — 다시 불러도 같은 표).
        for ( const CommandLineOptionAutoRegister* pAutoRegister = CommandLineOptionAutoRegister::getChain().getHead(); pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
        {
            addOption( *pAutoRegister );
        }
    }

    void CommandLine::addOption( const CommandLineOptionAutoRegister& autoRegister )
    {
        const CommandLineOption& option = autoRegister._option;
        SW_LOG_ASSERT( option._minValue <= option._maxValue, "A range needs Min <= Max: %#", option._pSpelling );
        if ( addArgument( { string_view{ option._pSpelling } }, autoRegister._valueSample ) == false )
            return;

        ArgumentRecord& argument = _arguments.back();
        argument._pSpelling      = option._pSpelling;
        argument._minValue       = option._minValue;
        argument._maxValue       = option._maxValue;
        argument._bUnattendedRun = option._runMode == CommandLineRunMode::Unattended ? SW_TRUE : SW_FALSE;
        argument._bNonEmptyText  = option._textRule == CommandLineTextRule::NonEmpty ? SW_TRUE : SW_FALSE;
    }

    CommandLineOptionAutoRegister::CommandLineOptionAutoRegister( const CommandLineOption& option, CommandLineValue valueSample ) noexcept
        : _option{ option }
        , _valueSample{ std::move( valueSample ) }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    SW_DEFINE_REGISTRATION_CHAIN( CommandLineOptionAutoRegister::getChain, CommandLineOptionAutoRegister )

    void CommandLine::assertRegistrationOrder( const CommandLineArgument expected, const utf8* pName ) const
    {
        SW_LOG_ASSERT( _arguments.size() == static_cast<size_t>( expected ), "Argument registration order does not match the CommandLineArgument enum: %#", pName );
    }

    string CommandLine::makeUsageText() const
    {
        // 표는 범위를 보는 `findArgument` 로 읽는다. `initialize` 전(빈 표)에 불러도 줄을 건너뛸 뿐 범위 밖을 읽지 않는다(LoadBot 의 오류 경로가 그렇게 부른다).
        string text{ "Usage: <executable> [-argument | -argument=value] ...\n" };
#define SW_REGISTER_ARGUMENT( name, valueSample, ... )                                                       \
    if ( const ArgumentRecord* pArgument = findArgument( CommandLineArgument::name ); pArgument != nullptr ) \
        appendUsageLine( text, { __VA_ARGS__ }, *pArgument );
#include "Core/CommandLine/ArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT

        // 층이 선언한 인자는 정적 초기화 순서로 올라오므로 철자순으로 찍는다.
        vector<const ArgumentRecord*> arguments;
        for ( const ArgumentRecord& argument : _arguments )
        {
            if ( argument._pSpelling != nullptr )
                arguments.push_back( &argument );
        }
        VectorUtil::sort( arguments, []( const ArgumentRecord* pLeft, const ArgumentRecord* pRight )
        { return string_view{ pLeft->_pSpelling } < string_view{ pRight->_pSpelling }; } );
        for ( const ArgumentRecord* pOption : arguments )
        {
            appendUsageLine( text, { string_view{ pOption->_pSpelling } }, *pOption );
        }

        text += "  -gv_<name>=<value>  (global variable)\n";
        return text;
    }

    void CommandLine::appendUsageLine( string& inoutText, const std::initializer_list<string_view>& aliases, const ArgumentRecord& argument )
    {
        const utf8* pValueShape = "";
        if ( std::holds_alternative<int32>( argument._valueSample ) )
            pValueShape = "=<int>";
        else if ( std::holds_alternative<float32>( argument._valueSample ) )
            pValueShape = "=<number>";
        else if ( std::holds_alternative<string>( argument._valueSample ) )
            pValueShape = "=<text>";
        else if ( std::holds_alternative<CommandLineDiskPath>( argument._valueSample ) )
            pValueShape = "=<path>";
        else if ( std::holds_alternative<vector<string>>( argument._valueSample ) )
            pValueShape = "=<text> (repeatable)";
        else if ( std::holds_alternative<vector<CommandLineDiskPath>>( argument._valueSample ) )
            pValueShape = "=<path> (repeatable)";
        inoutText += " ";
        for ( const string_view alias : aliases )
        {
            inoutText += " -";
            inoutText += alias;
            inoutText += pValueShape;
        }
        inoutText += "\n";
    }

    // ============================================================================
    // parse
    // 표준 C++ · Linux 의 UTF-8 argv 와 Windows(WinMain · wmain)의 UTF-16 argv 를 UTF-8 원본 인자로 모은 뒤 응답 파일을 펼쳐 파싱한다.
    // ============================================================================
    void CommandLine::parse( const int32 argc, utf8* pPpArgv[], const AbsolutePath& baseFolder, const AbsolutePath& outputFolder )
    {
        _outputFolder = outputFolder;
        parseArgv( argc, pPpArgv, baseFolder );
    }

    void CommandLine::parse( const int32 argc, utf16* pPpArgv[], const AbsolutePath& baseFolder, const AbsolutePath& outputFolder )
    {
        _outputFolder = outputFolder;
        parseArgv( argc, pPpArgv, baseFolder );
    }

    template <typename TChar>
    void CommandLine::parseArgv( const int32 argc, TChar* pPpArgv[], const AbsolutePath& baseFolder )
    {
        if ( argc < 2 || pPpArgv == nullptr )
            return;

        vector<string> givenArguments;
        CommandLineInternal::appendOriginalArguments( givenArguments, argc, pPpArgv );

        // 응답 파일을 먼저 펼친다. 값이 다음 인자인 꼴(`--input <파일>`)은 펼친 뒤의 차례로 짝을 맞춘다(응답 파일 끝의 키가 다음 인자를 값으로 가져간다).
        // 원본 인자도 펼친 것이다. 그 목록을 자식 프로세스에 넘기거나 이름으로 거르는 쪽이 `@파일` 안의 인자를 놓치지 않는다.
        const size_t firstIndex = _originalArguments.size();
        for ( string& argument : givenArguments )
        {
            if ( argument.front() == '@' )
                appendResponseFileArguments( string_view{ argument }.substr( 1 ), baseFolder, _originalArguments );
            else
                _originalArguments.push_back( std::move( argument ) );
        }

        for ( size_t index = firstIndex; index < _originalArguments.size(); ++index )
        {
            const string* pNextArgument = index + 1 < _originalArguments.size() ? &_originalArguments[index + 1] : nullptr;
            if ( parseArgumentLine( _originalArguments[index], pNextArgument, baseFolder ) )
                ++index;
        }
    }

    void CommandLine::appendResponseFileArguments( const string_view filePath, const AbsolutePath& baseFolder, vector<string>& outArguments )
    {
        const optional<AbsolutePath> resolvedPath = AbsolutePath::tryResolve( filePath, baseFolder );
        string                       text;
        const bool                   bReadable = _pResponseFileReader != nullptr && resolvedPath.has_value();
        if ( bReadable == false || _pResponseFileReader( *resolvedPath, text ) == false )
        {
            CommandLineInternal::appendParseError( _parseErrors,
                                                   _pResponseFileReader == nullptr ? "Response files are not accepted here: @%#" : "Could not read the response file @%#", filePath );
            return;
        }

        for ( string_view line : StringUtil::split( text, "\n", StringUtil::kSplitTrimDropEmpty ) )
        {
            const bool bQuoted = line.size() >= 2 && line.front() == '"' && line.back() == '"';
            if ( bQuoted == false )
            {
                outArguments.emplace_back( line );
                continue;
            }
            // 줄 전체를 감싼 따옴표만 뗀다. 안의 `\"` · `\\` 는 한 글자로 푼다(나머지 `\` 는 Windows 경로 구분자라 그대로 둔다).
            line.remove_prefix( 1 );
            line.remove_suffix( 1 );
            string argument;
            argument.reserve( line.size() );
            for ( size_t charIndex = 0; charIndex < line.size(); ++charIndex )
            {
                const bool bBackslashBeforeChar = line[charIndex] == '\\' && charIndex + 1 < line.size();
                const bool bEscapeSequence      = bBackslashBeforeChar && ( line[charIndex + 1] == '"' || line[charIndex + 1] == '\\' );
                if ( bEscapeSequence )
                    ++charIndex;
                argument.push_back( line[charIndex] );
            }
            outArguments.push_back( std::move( argument ) );
        }
    }

    bool CommandLine::isFlagGivenBeforeParse( const int32 argc, utf8* pPpArgv[], const CommandLineOption& option )
    {
        const optional<string_view> line = CommandLineInternal::findLineBeforeParse( argc, pPpArgv, option );
        if ( line.has_value() == false )
            return false;
        string_view key;
        string_view value;
        const bool  bHasValue = StringUtil::trySplitKeyValue( *line, key, value );
        bool        bValue    = true;
        return bHasValue == false || ( StringUtil::tryParseBool( value, bValue ) && bValue );
    }

    optional<string> CommandLine::findValueBeforeParse( const int32 argc, utf8* pPpArgv[], const CommandLineOption& option )
    {
        const optional<string_view> line = CommandLineInternal::findLineBeforeParse( argc, pPpArgv, option );
        if ( line.has_value() == false )
            return nullopt;
        string_view key;
        string_view value;
        if ( StringUtil::trySplitKeyValue( *line, key, value ) )
            return string{ value };
        return string{};
    }

    string_view CommandLine::getArgumentName( string_view argumentLine )
    {
        string_view name = StringUtil::trim( argumentLine );
        string_view value;
        (void)StringUtil::trySplitKeyValue( name, name, value ); // `=` 가 없으면(또는 키가 비면) 줄 전체가 이름이다(`--key`)
        while ( name.empty() == false && name.front() == '-' )
        {
            name.remove_prefix( 1 );
        }
        return name;
    }

    // ============================================================================
    // parseArgumentLine
    // 인자 한 줄(예: "--width=1280", "-fullscreen", "r_vsync=1")을 해석해 표에 반영한다.
    //
    // 단계:
    // 1. 앞뒤 공백을 잘라 낸다
    // 2. '=' 가 있으면 키와 값으로 나눈다(없으면 bool 플래그로 본다)
    // 3. 키 앞의 하이픈('-', '--')을 떼어 순수한 키 이름을 얻는다
    // 4. 이종 조회로 _argumentMap 에서 인자 인덱스를 O(1) 로 찾는다
    // 5. 찾은 ArgumentRecord 에 타입에 맞게 값을 넣는다
    // ============================================================================
    bool CommandLine::parseArgumentLine( string_view argumentLine, const string* pNextArgument, const AbsolutePath& baseFolder )
    {
        // 1단계: 앞뒤 공백 자르기
        const string_view line = StringUtil::trim( argumentLine );
        if ( line.empty() )
            return false;

        // 2단계: '=' 구분자 찾기
        string_view rawKey = line;
        string_view valueString;
        bool        bHasValue = StringUtil::trySplitKeyValue( line, rawKey, valueString );

        // 3단계: 앞의 하이픈('-') 제거 — 이름 규칙은 `getArgumentName` 하나다
        const string_view cleanKey = getArgumentName( rawKey );

        // 4단계: 등록된 인자 목록에서 찾기(하이픈을 제거한 키로 먼저 찾고, 없으면 원래 키로)
        auto iter = ContainerUtil::find( _argumentMap, cleanKey );
        if ( iter == _argumentMap.end() )
            iter = ContainerUtil::find( _argumentMap, rawKey );

        if ( iter == _argumentMap.end() )
        {
            // 모듈(EditorModule · SWGame)이 선언하는 전역 변수는 이 시점에 아직 없다. 커맨드라인은 모듈이 로드되기 전에
            // 파싱되기 때문이다. 버리면 그 스위치는 영영 적용되지 않으므로 보류표에 남겨 두고, 모듈이 나중에 등록할 때
            // GlobalVariableManager::registerVariable 이 꺼내 적용한다.
            // 표는 비우지 않는다. 핫 리로드로 모듈이 다시 올라와도 커맨드라인 값은 프로세스가 끝날 때까지 유효해야 한다.
            // 대신 오타를 놓치지 않도록, 모듈 로드가 끝난 뒤 아무도 가져가지 않은 키를 App 이 한 번 경고한다
            // (collectPendingGlobalNames).
            if ( StringUtil::startsWith( cleanKey, kGlobalVariablePrefix ) )
            {
                // 값 없이 적은 `-gv_flag` 는 플래그다. setValue 와 같은 뜻으로 "true" 를 남긴다.
                _pendingGlobalMap[string{ cleanKey }] = bHasValue ? string{ valueString } : string{ "true" };
                return false;
            }

            CommandLineInternal::appendParseError( _parseErrors, "No argument matches %# (see -help)", rawKey );
            return false;
        }

        ArgumentRecord& argument = _arguments[iter->second];

        // `JoinedOrSeparate` 인자를 `=` 없이 적었으면 다음 인자가 값이다(clang 의 `-o <파일>`). 그 글은 키로 다시 읽지 않는다.
        bool       bConsumedNext        = false;
        const bool bTakesSeparateValue  = argument._bSeparateValue != SW_FALSE && argument.isFlagArgument() == false;
        const bool bValueInNextArgument = bHasValue == false && pNextArgument != nullptr;
        if ( bTakesSeparateValue && bValueInNextArgument )
        {
            valueString   = *pNextArgument;
            bHasValue     = true;
            bConsumedNext = true;
        }

        // 필수 값이 빠졌는지 검사한다. 값 없이 적어도 되는 것은 bool 뿐이다. `-dx12` 는 "true" 라는 뜻이지만 `-W` 나
        // `-gv_stressTestMeshes` 에는 그런 뜻이 없다. 판단은 타입이 한다(`isFlagArgument`) — 받아 주면 값을 빠뜨린 `-gv_stressTestMeshes` 가
        // int32 항목에 bool 을 밀어 넣고 경고 한 줄 없이 아무 일도 하지 않는다(readValue 의 get_if 가 nullptr).
        if ( bHasValue == false && argument.isFlagArgument() == false )
        {
            CommandLineInternal::appendParseError( _parseErrors, "No value was given for %#", rawKey );
            return false;
        }

        // 5단계: 타입별로 값을 넣는다. 값 없이 적은 것은 플래그이므로 true 로 켠다.
        if ( bHasValue )
        {
            const expected<void> result = trySetValue( argument, valueString, baseFolder, _outputFolder );
            if ( result.has_value() == false )
            {
                CommandLineInternal::appendParseError( _parseErrors, "%#: %#", cleanKey, result.error() );
                return bConsumedNext;
            }
        }
        else
        {
            argument._value = true;
        }

        argument._bParsed = SW_TRUE;
        return bConsumedNext;
    }

    const CommandLine::ArgumentRecord* CommandLine::findArgument( string_view key ) const
    {
        SW_LOG_ASSERT( key.empty() == false, "The given value must not be empty" );

        const auto iter = ContainerUtil::find( _argumentMap, key );
        if ( iter == _argumentMap.end() )
            return nullptr;

        return &_arguments[iter->second];
    }

    const CommandLine::ArgumentRecord* CommandLine::findArgument( const CommandLineArgument argument ) const
    {
        // ArgumentList.xxx 한 줄이 열거 멤버 하나와 _arguments 원소 하나를 같은 순서로 만든다(initialize 가 줄마다
        // 그 일치를 assert 한다). 그래서 이름을 만들어 해시할 필요가 없다. Count 나 initialize 이전의 조회는 여기서
        // nullptr 로 걸러진다. 열거 줄 뒤에는 층이 등록한 인자 · 더한 인자가 이어지므로 Count 이상은 크기만으로 못 거른다.
        const size_t argumentIndex = static_cast<size_t>( argument );
        if ( argumentIndex >= static_cast<size_t>( CommandLineArgument::Count ) || _arguments.size() <= argumentIndex )
            return nullptr;

        return &_arguments[argumentIndex];
    }

    bool CommandLine::isArgumentProvided( string_view key ) const
    {
        const ArgumentRecord* pArgument = findArgument( key );
        return pArgument != nullptr && pArgument->_bParsed != SW_FALSE;
    }

    bool CommandLine::isArgumentProvided( const CommandLineArgument argument ) const
    {
        const ArgumentRecord* pArgument = findArgument( argument );
        return pArgument != nullptr && pArgument->_bParsed != SW_FALSE;
    }

    bool CommandLine::isAutomatedRun() const
    {
        if ( isArgumentProvided( CommandLineArgument::UNATTENDED ) )
            return true;
        return ContainerUtil::containsIf( _arguments, []( const ArgumentRecord& argument )
        { return argument._bUnattendedRun != SW_FALSE && argument._bParsed != SW_FALSE; } );
    }

    bool CommandLine::tryGetPendingGlobalValue( string_view name, string& outValue ) const
    {
        const auto iter = ContainerUtil::find( _pendingGlobalMap, name );
        if ( iter == _pendingGlobalMap.end() )
            return false;

        outValue = iter->second;
        return true;
    }

    bool CommandLine::isGlobalVariableProvided( string_view name ) const
    {
        // 등록된 변수(Engine 전역 변수 — registerToCommandLine 이 인자로 넣었다)는 표에서, 아직 없는 변수(모듈 것)는 보류표에서 찾는다.
        if ( name.empty() )
            return false;
        if ( VectorUtil::contains( _stageGlobalList, name ) )
            return true;
        return ContainerUtil::find( _pendingGlobalMap, name ) != _pendingGlobalMap.end() || isArgumentProvided( name );
    }

    vector<string> CommandLine::collectPendingGlobalNames() const
    {
        vector<string> names;
        names.reserve( _pendingGlobalMap.size() );
        for ( const auto& entry : _pendingGlobalMap )
        {
            names.push_back( entry.first );
        }
        return names;
    }

    /**
     * @brief 문자열 값을 대상 인자의 기본값 타입에 맞게 변환해 저장합니다.
     *
     * StringUtil::parse* 로 임시 문자열을 할당하지 않고 바로 변환합니다. 변환에 실패하면 0 이 조용히 들어가지 않도록
     * 경고를 남깁니다. `-W=abc` 가 아무 말 없이 폭 0 이 되면 창이 왜 뜨지 않는지 알 길이 없기 때문입니다.
     */
    expected<void> CommandLine::trySetValue( ArgumentRecord& argument, string_view newValue, const AbsolutePath& baseFolder, const AbsolutePath& outputFolder )
    {
        if ( std::holds_alternative<bool>( argument._valueSample ) )
        {
            bool bParsed = false;
            if ( StringUtil::tryParseBool( newValue, bParsed ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "not a boolean", newValue } );
            argument._value = bParsed;
            return {};
        }
        if ( std::holds_alternative<int32>( argument._valueSample ) )
        {
            int32 parsedValue{ 0 };
            if ( StringUtil::parseInt( newValue, parsedValue ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "not an integer", newValue } );
            if ( parsedValue < argument._minValue || parsedValue > argument._maxValue )
            {
                StringBuilder<constant::buffer::kMax128> rangeText;
                rangeText.appendFormat( "%# is not in %# to %#", parsedValue, argument._minValue, argument._maxValue );
                return unexpected( Error{ ErrorType::InvalidArgument, "out of range", rangeText.view() } );
            }
            argument._value = parsedValue;
            return {};
        }
        if ( std::holds_alternative<float32>( argument._valueSample ) )
        {
            float32 parsedValue{ 0.0f };
            if ( StringUtil::parseFloat( newValue, parsedValue ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "not a real number", newValue } );
            argument._value = parsedValue;
            return {};
        }
        const bool bPath     = std::holds_alternative<CommandLineDiskPath>( argument._valueSample );
        const bool bPathList = std::holds_alternative<vector<CommandLineDiskPath>>( argument._valueSample );
        if ( bPath || bPathList )
        {
            if ( newValue.empty() )
                return unexpected( Error{ ErrorType::InvalidArgument, "the path is empty" } );
            // 받는 자리에서 한 번 절대화한다(R5) - 기준은 기동 때 넘긴 폴더이고, 이름만 받은 출력은 `<폴더>` 다.
            const CommandLineDiskPath*   pSample     = std::get_if<CommandLineDiskPath>( &argument._valueSample );
            const bool                   bBareOutput = pSample != nullptr && pSample->_pOutputFolder != nullptr && outputFolder.empty() == false && newValue != "." && newValue != ".." &&
                                                       newValue.find_first_of( "/\\:" ) == string_view::npos;
            const optional<AbsolutePath> resolved    = AbsolutePath::tryResolve( newValue, bBareOutput ? outputFolder.join( pSample->_pOutputFolder ) : baseFolder );
            if ( resolved.has_value() == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "neither absolute nor relative (drive-relative or rootless)", newValue } );
            CommandLineDiskPath diskPath;
            diskPath._path = *resolved;
            if ( bPath )
            {
                argument._value = std::move( diskPath );
                return {};
            }
            if ( std::holds_alternative<vector<CommandLineDiskPath>>( argument._value ) == false )
                argument._value = vector<CommandLineDiskPath>{};
            std::get<vector<CommandLineDiskPath>>( argument._value ).push_back( std::move( diskPath ) );
            return {};
        }
        if ( std::holds_alternative<vector<string>>( argument._valueSample ) )
        {
            if ( std::holds_alternative<vector<string>>( argument._value ) == false )
                argument._value = vector<string>{};
            std::get<vector<string>>( argument._value ).emplace_back( newValue );
            return {};
        }
        if ( argument._bNonEmptyText == SW_TRUE && newValue.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "the text is empty" } );
        argument._value = string( newValue );
        return {};
    }
} // namespace sw
