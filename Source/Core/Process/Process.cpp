#include "pch.h"

#include "Core/Process/Process.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include <cstdio>

namespace sw
{
    namespace
    {
        /**
         * @brief 인자 하나를 CommandLineToArgvW(= MSVC C 런타임) 규칙으로 인용해 붙입니다.
         * @details 공백 · 따옴표가 없으면 그대로 붙인다. 있으면 큰따옴표로 감싸고, 따옴표 앞의 역슬래시 n 개는 2n+1 개(따옴표를 글자로),
         *          닫는 따옴표 앞의 역슬래시 n 개는 2n 개로 늘린다. 다른 글자 앞의 역슬래시는 그대로다(`C:\a b\` 같은 경로가 깨지지 않는다).
         *          `& | < > ^` 가 든 인자도 감싼다 — 표준 규칙으로는 필요 없지만 자식이 `cmd.exe /c` 이면 따옴표 밖의 그 글자가 명령을 나눈다(`code.cmd` 를 띄우는 IDE 열기).
         *          `%` 는 따옴표 안에서도 cmd 가 펼치므로 막지 못한다 — cmd 를 실행 파일로 고르는 쪽이 바깥 글의 `%` 를 거절한다(IDE 열기 `EditorSourceLocation::makeOpenCommand`).
         */
        void appendQuotedProcessArgument( string_view argument, string& inoutLine )
        {
            const bool bNeedsQuotes = argument.empty() || argument.find_first_of( " \t\n\v\"&|<>^" ) != string_view::npos;
            if ( bNeedsQuotes == false )
            {
                inoutLine += argument;
                return;
            }
            inoutLine += '"';
            size_t backslashCount = 0;
            for ( const utf8 character : argument )
            {
                if ( character == '\\' )
                {
                    ++backslashCount;
                    continue;
                }
                inoutLine.append( character == '"' ? backslashCount * 2 + 1 : backslashCount, '\\' );
                inoutLine += character;
                backslashCount = 0;
            }
            inoutLine.append( backslashCount * 2, '\\' );
            inoutLine += '"';
        }
    } // namespace

    ProcessCommand::ProcessCommand()
        : _executable{}
        , _listArgument{}
        , _bSearchPath{ SW_FALSE }
    {
    }

} // namespace sw

namespace sw
{
    ProcessCommand ProcessCommand::at( const AbsolutePath& executable, vector<string> listArgument )
    {
        ProcessCommand command;
        command._executable   = executable.str();
        command._listArgument = std::move( listArgument );
        command._bSearchPath  = SW_FALSE;
        return command;
    }

    ProcessCommand ProcessCommand::fromSearchPath( string_view executableName, vector<string> listArgument )
    {
        ProcessCommand command;
        command._executable   = string{ executableName };
        command._listArgument = std::move( listArgument );
        command._bSearchPath  = SW_TRUE;
        return command;
    }

    string ProcessCommand::findInSearchPath( string_view fileName, string_view searchPath, bool ( *isExecutableFile )( const string& path ) )
    {
#if defined( SW_PLATFORM_WINDOWS )
        static constexpr string_view kSeparator   = ";";
        static constexpr bool        kStripQuotes = true; // cmd 는 따옴표로 감싼 칸을 받는다
#elif defined( SW_PLATFORM_POSIX )
        static constexpr string_view kSeparator   = ":";
        static constexpr bool        kStripQuotes = false;
#else
    #error "Unsupported platform"
#endif
        string found;
        StringUtil::forEachToken( searchPath, kSeparator, StringUtil::kSplitDropEmpty, [&]( string_view token )
        {
            const string_view folder = kStripQuotes ? StringUtil::trimQuotes( token ) : token;
            if ( AbsolutePath::isStrictAbsolute( folder ) == false )
                return true; // 빈 칸 · `.` · 상대 칸은 작업 폴더 기준이다
            string candidate( folder );
            if ( PathRules::isSeparator( candidate.back() ) == false )
                candidate += PathRules::kNativeSeparator;
            candidate += fileName;
            if ( isExecutableFile( candidate ) == false )
                return true;
            found = std::move( candidate );
            return false;
        } );
        return found;
    }

    string ProcessCommand::toCommandLine() const
    {
        // 첫 토큰(실행 파일)은 CommandLineToArgvW 가 역슬래시를 풀지 않고 따옴표만 본다 — Windows 경로에는 따옴표가 없으므로 같은 함수로 감싸도 같다.
        string line;
        appendQuotedProcessArgument( _executable, line );
        for ( const string& argument : _listArgument )
        {
            line += ' ';
            appendQuotedProcessArgument( argument, line );
        }
        return line;
    }

} // namespace sw

namespace sw
{
    Process::Process()
        : _pNativeHandle{ nullptr }
        , _pStdOutRead{ nullptr }
        , _pNativeThread{ nullptr }
        , _pNativeJob{ nullptr }
        , _pStdInWrite{ nullptr }
        , _bufferedOutput{}
        , _processID{ 0 }
        , _releaseMode{ ProcessReleaseMode::WaitForExit }
        , _bNewProcessGroup{ false }
        , _bEndWithParent{ false }
    {
    }

    Process::~Process()
    {
        shutdown();
    }

    Process::Process( Process&& other ) noexcept
        : Process()
    {
        swapWith( other );
    }

    Process& Process::operator=( Process&& other ) noexcept
    {
        if ( this != &other )
        {
            shutdown(); // 이 쪽 자식을 놓은 뒤 맞바꾼다 — @p other 는 빈 핸들(자식 없음)을 받는다
            swapWith( other );
        }
        return *this;
    }

    void Process::swapWith( Process& other ) noexcept
    {
        std::swap( _pNativeHandle, other._pNativeHandle );
        std::swap( _pStdOutRead, other._pStdOutRead );
        std::swap( _pNativeThread, other._pNativeThread );
        std::swap( _pNativeJob, other._pNativeJob );
        std::swap( _pStdInWrite, other._pStdInWrite );
        std::swap( _bufferedOutput, other._bufferedOutput );
        std::swap( _releaseMode, other._releaseMode );
        std::swap( _bNewProcessGroup, other._bNewProcessGroup );
        std::swap( _bEndWithParent, other._bEndWithParent );
        _processID.store( other._processID.exchange( _processID.load() ) );
    }

    bool Process::validateLaunchRequest( const ProcessCommand& command, const ProcessParams& params )
    {
        if ( command._executable.empty() )
        {
            SW_LOG_ERROR_ID( "Process.NoExecutable", "Process launch needs an executable" );
            return false;
        }
        for ( const ProcessEnvironmentEntry& entry : params._listEnvironment )
        {
            if ( isValidEnvironmentName( entry._name ) == false )
            {
                SW_LOG_ERROR_ID( "Process.InvalidEnvironmentName", "Process launch got an environment entry with an empty name or '=' in the name" );
                return false;
            }
        }
        return true;
    }

    bool Process::validateDetachedLaunchRequest( const ProcessCommand& command, const ProcessParams& params )
    {
        if ( params._bEndWithParent )
        {
            SW_LOG_ERROR_ID( "Process.DetachedEndWithParent", "A detached process cannot end with its parent - launch it attached" );
            return false;
        }
        if ( params._listEnvironment.empty() == false )
        {
            SW_LOG_ERROR_ID( "Process.DetachedEnvironment", "Detached process launch does not take environment overrides - use Process::launch" );
            return false;
        }
        return validateLaunchRequest( command, params );
    }

    expected<int32> Process::execute( const ProcessCommand& command, const ProcessParams& params, const ProcessOutputDelegate& onOutput )
    {
        Process proc;
        if ( proc.launch( command, params ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not launch the command", command.toCommandLine() } );

        string line;
        while ( proc.readOutputLine( line ) )
        {
            if ( onOutput.isBound() )
                onOutput( line );
        }

        return proc.waitForExit();
    }
} // namespace sw

namespace sw
{
    bool Process::takeBufferedLine( string& inoutBuffer, bool bEndOfStream, string& outLine )
    {
        const size_t newlinePosition = inoutBuffer.find_first_of( "\r\n" );
        if ( newlinePosition == string::npos )
        {
            // 개행 없이 상한을 넘은 조각은 상한(글자 경계)에서 잘라 한 줄로 낸다. 기다리면 개행을 보내지 않는 쪽(자식 · 입력)이 버퍼를 끝없이 키운다.
            if ( inoutBuffer.size() >= kMaxBufferedLineBytes )
            {
                const size_t cut = StringUtil::floorToUTF8Boundary( inoutBuffer, kMaxBufferedLineBytes );
                outLine          = inoutBuffer.substr( 0, cut );
                inoutBuffer.erase( 0, cut );
                return true;
            }
            if ( bEndOfStream == false || inoutBuffer.empty() )
                return false;
            outLine = std::move( inoutBuffer );
            inoutBuffer.clear();
            return true;
        }
        const bool bCarriageReturnAtEnd = inoutBuffer[newlinePosition] == '\r' && newlinePosition + 1 == inoutBuffer.length();
        if ( bCarriageReturnAtEnd && bEndOfStream == false )
            return false; // 다음 조각이 \n 이면 CRLF 다 — 기다린다
        outLine          = inoutBuffer.substr( 0, newlinePosition );
        const bool bCrLf = inoutBuffer[newlinePosition] == '\r' && newlinePosition + 1 < inoutBuffer.length() && inoutBuffer[newlinePosition + 1] == '\n';
        inoutBuffer.erase( 0, newlinePosition + ( bCrLf ? 2 : 1 ) );
        return true;
    }

    bool Process::readOutputLine( string& outLine )
    {
        outLine.clear();
        if ( _pStdOutRead == nullptr )
            return false;
        if ( takeBufferedLine( _bufferedOutput, false, outLine ) )
            return true;
        utf8 arrReadBuffer[constant::buffer::kMax4096];
        for ( ;; )
        {
            const size_t bytesRead = readOutputBytes( arrReadBuffer, sizeof( arrReadBuffer ) );
            if ( bytesRead == 0 )
                break;
            _bufferedOutput.append( arrReadBuffer, bytesRead );
            if ( takeBufferedLine( _bufferedOutput, false, outLine ) )
                return true;
        }
        return takeBufferedLine( _bufferedOutput, true, outLine );
    }

    bool Process::isOpenableURL( string_view url )
    {
        static constexpr string_view kAllowedPunctuation = "-._~:/?#[]@!&()*+,;=%"; // RFC 3986 의 예약 · 비예약 글자에서 따옴표와 `$` 를 뺐다
        static constexpr size_t      kMaxLength          = 8192;                    // 로그인 주소는 2 KB 안팎이다. 처리기에 넘기는 글의 상한
        if ( url.size() > kMaxLength )
            return false;
        string_view rest;
        if ( StringUtil::startsWith( url, "https://", TextCase::IgnoreCase ) )
            rest = url.substr( 8 );
        else if ( StringUtil::startsWith( url, "http://", TextCase::IgnoreCase ) )
            rest = url.substr( 7 );
        else
            return false;
        const bool bHostMissing = rest.empty() || rest.front() == '/' || rest.front() == '?' || rest.front() == '#';
        if ( bHostMissing )
            return false;
        for ( const utf8 ch : url )
        {
            if ( CharUtil::isAlphaNumeric( ch ) == false && CharUtil::isAnyOf( ch, kAllowedPunctuation ) == false )
                return false;
        }
        return true;
    }

    bool Process::launchURL( string_view url )
    {
        if ( isOpenableURL( url ) == false )
        {
            // 주소 글은 남기지 않는다 — 로그인 주소에는 state · nonce 가 실린다.
            SW_LOG_ERROR_ID( "Process.RefusedURL", "Refused to open a URL that is not plain http(s) (%# bytes)", static_cast<uint64>( url.size() ) );
            return false;
        }
        return launchURLPlatform( url );
    }
} // namespace sw

// ------------------------------------------------------------------------------
// 엔진 자식 명령
// ------------------------------------------------------------------------------
namespace sw
{
    ProcessCommand ProcessCommand::forEngineChild( const CommandLine& parent, const AbsolutePath& executablePath, vector<string> listArgument )
    {
        if ( executablePath.empty() )
            return {};
        if ( parent.isAutomatedRun() )
        {
            StringBuilder<constant::buffer::kMax64> unattended;
            unattended.appendFormat( "-%#", CommandLine::getArgumentSpelling( CommandLineArgument::UNATTENDED ) );
            VectorUtil::addUnique( listArgument, string( unattended.view() ) );
        }
        return at( executablePath, std::move( listArgument ) );
    }
} // namespace sw

// ------------------------------------------------------------------------------
// Process — 환경 변수
// ------------------------------------------------------------------------------
namespace sw
{
    bool Process::hasEnvironment( string_view name )
    {
        string ignoredValue;
        return tryReadEnvironment( name, ignoredValue );
    }

    bool Process::tryReadEnvironmentNonEmpty( string_view name, string& outValue )
    {
        return tryReadEnvironment( name, outValue ) && outValue.empty() == false;
    }

    bool Process::isValidEnvironmentName( string_view name )
    {
        return name.empty() == false && name.find( '=' ) == string_view::npos;
    }
} // namespace sw

// ------------------------------------------------------------------------------
// Process — 세션 ID
// ------------------------------------------------------------------------------
namespace sw
{
    namespace
    {
        /** @brief 세션 ID 글자입니다(16 자리 16진수 + 널). */
        struct ProcessSessionText
        {
            utf8 _arrText[24]{};
        };

        /**
         * @brief 시각과 난수를 섞은 16진수 세션 ID 를 새로 만듭니다.
         * @details GUID API 를 쓰지 않는다 — 플랫폼마다 헤더가 다르고, 여기서 필요한 것은 "이 실행을 다른 실행과 구분하는 것" 뿐이다.
         */
        ProcessSessionText makeProcessSessionText()
        {
            const uint64 nowTicks    = static_cast<uint64>( MonotonicClock::now().count() );
            const uint64 wallSeconds = static_cast<uint64>( WallClock::nowUnixMilliseconds().count() );
            const uint64 mixed       = nowTicks ^ ( wallSeconds << 16 ) ^ SecureRandom::nextUint64();

            ProcessSessionText session{};
            CharUtil::writeHexDigits( session._arrText, mixed, CharUtil::kMaxHexDigitCount, HexCase::Lower );
            return session;
        }
    } // namespace

    const utf8* Process::getSessionID()
    {
        static const ProcessSessionText s_session = makeProcessSessionText();
        return s_session._arrText;
    }
} // namespace sw

// ------------------------------------------------------------------------------
// Process — 표준 출력
// ------------------------------------------------------------------------------
namespace sw
{
    bool Process::writeStandardOutput( string_view text )
    {
        const size_t written = std::fwrite( text.data(), 1, text.size(), stdout );
        return written == text.size() && std::fflush( stdout ) == 0;
    }
} // namespace sw
