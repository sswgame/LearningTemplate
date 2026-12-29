#include "pch.h"

#include "Core/Process/Process.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include <cstdio>
#include <limits>

namespace sw
{
    namespace
    {
        struct ProcessInternal
        {
            static constexpr int32 kSessionTextCapacity = 24;

            /**
             * @brief 인자 하나를 CommandLineToArgvW(= MSVC C 런타임) 규칙으로 인용해 붙입니다.
             * @details 공백 · 따옴표가 없으면 그대로 붙인다. 있으면 큰따옴표로 감싸고, 따옴표 앞의 역슬래시 n 개는 2n+1 개(따옴표를 글자로),
             *          닫는 따옴표 앞의 역슬래시 n 개는 2n 개로 늘린다. 다른 글자 앞의 역슬래시는 그대로다(`C:\a b\` 같은 경로가 깨지지 않는다).
             *          `& | < > ^` 가 든 인자도 감싼다 — 표준 규칙으로는 필요 없지만 자식이 `cmd.exe /c` 이면 따옴표 밖의 그 글자가 명령을 나눈다(`code.cmd` 를 띄우는 IDE 열기).
             *          `%` 는 따옴표 안에서도 cmd 가 펼치므로 막지 못한다 — cmd 를 실행 파일로 고르는 쪽이 바깥 글의 `%` 를 거절한다(IDE 열기 `EditorSourceLocation::makeOpenCommand`).
             */
            static void appendQuotedArgument( string_view argument, string& inoutLine )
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

            /** @brief 세션 ID 글자입니다(16 자리 16진수 + 널). */
            struct SessionText
            {
                utf8 _arrText[kSessionTextCapacity]{};
            };

            /**
             * @brief 시각과 난수를 섞은 16진수 세션 ID 를 새로 만듭니다.
             * @details GUID API 를 쓰지 않는다 — 플랫폼마다 헤더가 다르고, 여기서 필요한 것은 "이 실행을 다른 실행과 구분하는 것" 뿐이다.
             */
            static SessionText makeSessionText()
            {
                const uint64 nowTicks    = static_cast<uint64>( MonotonicClock::now().count() );
                const uint64 wallSeconds = static_cast<uint64>( WallClock::nowUnixMilliseconds().count() );
                const uint64 mixed       = nowTicks ^ ( wallSeconds << 16 ) ^ SecureRandom::nextUint64();

                SessionText session{};
                CharUtil::writeHexDigits( session._arrText, mixed, CharUtil::kMaxHexDigitCount, HexCase::Lower );
                return session;
            }

            /** @brief 컨트롤 그룹에서 한 컨트롤러의 그룹 자리입니다. */
            struct ControlGroupLocation
            {
                string_view _mount;              ///< 마운트 뿌리 폴더
                string_view _group;              ///< `/proc/self/cgroup` 에 적힌 그룹 경로
                bool        _bVersion1{ false }; ///< v1 줄에서 찾았다
            };

            /** @brief @p procSelfText 에서 컨트롤러 @p controller 의 v1 줄을 먼저, 없으면 v2 `0::` 줄을 찾습니다. 둘 다 없으면 비어 있다. */
            static optional<ControlGroupLocation> findControlGroupLocation( string_view procSelfText, string_view controller, string_view versionOneMount )
            {
                bool        bVersion1 = false;
                bool        bVersion2 = false;
                string_view group;
                StringUtil::forEachLine( procSelfText, [&bVersion1, &bVersion2, &group, controller]( string_view line )
                {
                    string_view hierarchyID;
                    string_view rest;
                    string_view controllerList;
                    string_view path;
                    if ( StringUtil::trySplitOnce( line, ':', hierarchyID, rest ) == false || StringUtil::trySplitOnce( rest, ':', controllerList, path ) == false )
                        return true;
                    if ( controllerList.empty() )
                    {
                        bVersion2 = bVersion2 || hierarchyID == "0";
                        group     = hierarchyID == "0" ? path : group;
                        return true;
                    }
                    bool bFound = false;
                    StringUtil::forEachToken( controllerList, ",", [&bFound, controller]( string_view name )
                    { bFound = bFound || name == controller; } );
                    if ( bFound )
                    {
                        bVersion1 = true;
                        group     = path;
                    }
                    return bFound == false; // v1 줄을 찾으면 뒤의 v2 줄을 보지 않는다
                } );
                if ( bVersion1 == false && bVersion2 == false )
                    return nullopt;
                return ControlGroupLocation{ bVersion1 ? versionOneMount : string_view( "/sys/fs/cgroup" ), group, bVersion1 };
            }

            /** @brief 제 그룹부터 마운트 뿌리까지 폴더 경로마다 @p visit( const string& folderPath ) 를 부릅니다(부모 그룹의 한도도 이 프로세스에 걸린다). */
            template <typename TVisit>
            static void forEachFolderUpward( const ControlGroupLocation& location, const TVisit& visit )
            {
                const auto visitAt = [&location, &visit]( string_view folder )
                {
                    string folderPath( location._mount );
                    if ( folder.empty() == false )
                    {
                        folderPath += '/';
                        folderPath += folder;
                    }
                    visit( folderPath );
                };
                const string_view relative = StringUtil::trim( location._group, "/" );
                if ( relative.empty() == false )
                {
                    visitAt( relative );
                    PathRules::forEachAncestorFolder( relative, visitAt );
                }
                visitAt( {} );
            }

            /** @brief 폴더 @p folderPath 의 파일 @p fileName 을 @p readFile 로 읽은 글입니다(앞뒤 공백을 뗀다). 못 읽으면 비어 있다. */
            template <typename TReadFile>
            static optional<string> readControlGroupValue( const TReadFile& readFile, const string& folderPath, string_view fileName )
            {
                string filePath( folderPath );
                filePath += '/';
                filePath += fileName;
                string text;
                if ( readFile( filePath, text ) != ReadResult::Read )
                    return nullopt;
                return string( StringUtil::trim( text ) );
            }

            /** @brief 양의 정수 글이면 그 값입니다. `max` · `-1` · 0 · 수가 아닌 글은 비어 있다(제한 없음 · 깨진 값은 건너뛴다). */
            static optional<uint64> parsePositive( string_view text )
            {
                int64 value = 0;
                if ( StringUtil::parseInt64( StringUtil::trim( text ), value ) == false || value <= 0 )
                    return nullopt;
                return static_cast<uint64>( value );
            }

            /** @brief 그룹 하나의 CPU 몫을 올림한 프로세서 수입니다. 제한이 없거나 못 읽으면 비어 있다. */
            template <typename TReadFile>
            static optional<uint64> readProcessorCeiling( const TReadFile& readFile, const ControlGroupLocation& location, const string& folderPath )
            {
                optional<uint64> quota;
                optional<uint64> period;
                if ( location._bVersion1 )
                {
                    const optional<string> quotaText  = readControlGroupValue( readFile, folderPath, "cpu.cfs_quota_us" );
                    const optional<string> periodText = readControlGroupValue( readFile, folderPath, "cpu.cfs_period_us" );
                    quota                             = quotaText.and_then( parsePositive );
                    period                            = periodText.and_then( parsePositive );
                }
                else
                {
                    const optional<string> maxText = readControlGroupValue( readFile, folderPath, "cpu.max" );
                    string_view            quotaText;
                    string_view            periodText;
                    if ( maxText.has_value() && StringUtil::trySplitOnce( *maxText, ' ', quotaText, periodText ) )
                    {
                        quota  = parsePositive( quotaText );
                        period = parsePositive( periodText );
                    }
                }
                if ( quota.has_value() == false || period.has_value() == false )
                    return nullopt;
                return *quota / *period + ( *quota % *period != 0 ? 1 : 0 );
            }
        };
    } // namespace

    Process::Command::Command()
        : _executable{}
        , _listArgument{}
        , _bSearchPath{ SW_FALSE }
    {
    }

    Process::Command Process::Command::at( const AbsolutePath& executable, vector<string> listArgument )
    {
        Command command;
        command._executable   = executable.str();
        command._listArgument = std::move( listArgument );
        command._bSearchPath  = SW_FALSE;
        return command;
    }

    Process::Command Process::Command::fromSearchPath( string_view executableName, vector<string> listArgument )
    {
        Command command;
        command._executable   = string{ executableName };
        command._listArgument = std::move( listArgument );
        command._bSearchPath  = SW_TRUE;
        return command;
    }

    string Process::Command::findInSearchPath( string_view fileName, string_view searchPath, bool ( *isExecutableFile )( const string& path ) )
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
        StringUtil::forEachToken( searchPath, kSeparator, [&]( string_view token )
        {
            const string_view folder = kStripQuotes ? StringUtil::trimQuotes( token ) : token;
            if ( AbsolutePath::isStrictAbsolute( folder ) == false )
                return true; // 빈 칸 · `.` · 상대 칸은 작업 폴더 기준이다
            string candidate( folder );
            if ( CharUtil::isPathSeparator( candidate.back() ) == false )
                candidate += PathRules::kNativeSeparator;
            candidate += fileName;
            if ( isExecutableFile( candidate ) == false )
                return true;
            found = std::move( candidate );
            return false;
        } );
        return found;
    }

    string Process::Command::toCommandLine() const
    {
        // 첫 토큰(실행 파일)은 CommandLineToArgvW 가 역슬래시를 풀지 않고 따옴표만 본다 — Windows 경로에는 따옴표가 없으므로 같은 함수로 감싸도 같다.
        string line;
        ProcessInternal::appendQuotedArgument( _executable, line );
        for ( const string& argument : _listArgument )
        {
            line += ' ';
            ProcessInternal::appendQuotedArgument( argument, line );
        }
        return line;
    }

    // ------------------------------------------------------------------------------
    // 엔진 자식 명령
    // ------------------------------------------------------------------------------
    Process::Command Process::Command::forEngineChild( const CommandLine& parent, const AbsolutePath& executablePath, vector<string> listArgument )
    {
        if ( executablePath.empty() )
            return {};
        if ( parent.isAutomatedRun() )
        {
            StringBuilder<constant::buffer::kMax64> unattended;
            unattended.appendFormat( "-%#", CommandLine::getArgumentSpelling( CommandLineArgument::UNATTENDED ) );
            VectorUtil::addUnique( listArgument, unattended.toString() );
        }
        return at( executablePath, std::move( listArgument ) );
    }

    Process::Params::Params()
        : _workingFolder{}
        , _bCreateWindow{ SW_FALSE }
        , _bPipeStandardInput{ SW_FALSE }
        , _bNewProcessGroup{ SW_FALSE }
        , _bEndWithParent{ SW_FALSE }
        , _listEnvironment{}
        , _releaseMode{ ReleaseMode::WaitForExit }
    {
    }

    Process::Process()
        : _pNativeHandle{ nullptr }
        , _pStdOutRead{ nullptr }
        , _pNativeThread{ nullptr }
        , _pNativeJob{ nullptr }
        , _pStdInWrite{ nullptr }
        , _bufferedOutput{}
        , _processID{ 0 }
        , _releaseMode{ ReleaseMode::WaitForExit }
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

    bool Process::validateLaunchRequest( const Command& command, const Params& params )
    {
        if ( command._executable.empty() )
        {
            SW_LOG_ERROR_ID( "Process.NoExecutable", "Process launch needs an executable" );
            return false;
        }
        for ( const EnvironmentEntry& entry : params._listEnvironment )
        {
            if ( isValidEnvironmentName( entry._name ) == false )
            {
                SW_LOG_ERROR_ID( "Process.InvalidEnvironmentName", "Process launch got an environment entry with an empty name or '=' in the name" );
                return false;
            }
        }
        return true;
    }

    bool Process::validateDetachedLaunchRequest( const Command& command, const Params& params )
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

    expected<int32> Process::execute( const Command& command, const Params& params, const OutputDelegate& onOutput )
    {
        Process proc;
        if ( proc.launch( command, params ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "could not launch the command", command.toCommandLine() } );

        string line;
        while ( proc.readOutputLine( line ) )
        {
            if ( onOutput.isBound() )
                onOutput( line );
        }

        return proc.waitForExit();
    }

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
            outLine = std::exchange( inoutBuffer, {} );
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

    // ------------------------------------------------------------------------------
    // 자원 한도 판정 — 컨트롤 그룹 · Job Object
    // ------------------------------------------------------------------------------
    optional<uint64> Process::ControlGroup::findMemoryLimit( string_view procSelfText, const ReadFileDelegate& readFile )
    {
        const optional<ProcessInternal::ControlGroupLocation> location = ProcessInternal::findControlGroupLocation( procSelfText, "memory", "/sys/fs/cgroup/memory" );
        if ( location.has_value() == false )
            return nullopt;
        const string_view fileName = location->_bVersion1 ? "memory.limit_in_bytes" : "memory.max";
        optional<uint64>  smallest;
        ProcessInternal::forEachFolderUpward( *location, [&]( const string& folderPath )
        {
            const optional<string> text  = ProcessInternal::readControlGroupValue( readFile, folderPath, fileName );
            const optional<uint64> bytes = text.and_then( ProcessInternal::parsePositive );
            if ( bytes.has_value() == false )
                return;
            if ( smallest.has_value() == false || *bytes < *smallest )
                smallest = bytes;
        } );
        return smallest;
    }

    optional<uint32> Process::ControlGroup::findProcessorLimit( string_view procSelfText, const ReadFileDelegate& readFile )
    {
        // cgroup v1은 systemd · Docker의 기본 경로(`/sys/fs/cgroup/cpu`)만 찾는다. 다른 경로의 마운트도 지원하려면 `/proc/self/mountinfo`에서 실제 위치를 읽어야 한다.
        const optional<ProcessInternal::ControlGroupLocation> location = ProcessInternal::findControlGroupLocation( procSelfText, "cpu", "/sys/fs/cgroup/cpu" );
        if ( location.has_value() == false )
            return nullopt;
        optional<uint64> smallest;
        ProcessInternal::forEachFolderUpward( *location, [&]( const string& folderPath )
        {
            const optional<uint64> ceiling = ProcessInternal::readProcessorCeiling( readFile, *location, folderPath );
            if ( ceiling.has_value() == false )
                return;
            if ( smallest.has_value() == false || *ceiling < *smallest )
                smallest = ceiling;
        } );
        if ( smallest.has_value() == false )
            return nullopt;
        return static_cast<uint32>( MathUtil::min( *smallest, uint64{ std::numeric_limits<uint32>::max() } ) );
    }

    optional<uint32> Process::JobObjectLimit::findProcessorLimit( uint32 cpuRate, uint32 totalProcessorCount )
    {
        const bool bRateLimited = 0 < cpuRate && cpuRate < kFullCPURate;
        if ( bRateLimited == false || totalProcessorCount == 0 )
            return nullopt;
        const uint64 scaled = static_cast<uint64>( cpuRate ) * totalProcessorCount;
        return static_cast<uint32>( MathUtil::max( uint64{ 1 }, ( scaled + kFullCPURate - 1 ) / kFullCPURate ) );
    }

    // ------------------------------------------------------------------------------
    // Process — 환경 변수
    // ------------------------------------------------------------------------------
    bool Process::tryReadEnvironmentNonEmpty( string_view name, string& outValue )
    {
        return tryReadEnvironment( name, outValue ) && outValue.empty() == false;
    }

    bool Process::isValidEnvironmentName( string_view name )
    {
        return name.empty() == false && name.find( '=' ) == string_view::npos;
    }

    // ------------------------------------------------------------------------------
    // Process — 세션 ID
    // ------------------------------------------------------------------------------

    const utf8* Process::getSessionID()
    {
        static const ProcessInternal::SessionText s_session = ProcessInternal::makeSessionText();
        return s_session._arrText;
    }

    // ------------------------------------------------------------------------------
    // Process — 표준 출력
    // ------------------------------------------------------------------------------
    bool Process::writeStandardOutput( string_view text )
    {
        const size_t written = std::fwrite( text.data(), 1, text.size(), stdout );
        return written == text.size() && std::fflush( stdout ) == 0;
    }
} // namespace sw
