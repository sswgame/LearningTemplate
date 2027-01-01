#include "pch.h"

#include "Core/Log/Output/FileLogOutput.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    FileLogOutput::FileLogOutput( AbsolutePath fixedFilePath )
        : FileLogOutput( std::move( fixedFilePath ), Folder{} )
    {
    }

    FileLogOutput::FileLogOutput( Folder rollingFolder )
        : FileLogOutput( AbsolutePath{}, std::move( rollingFolder ) )
    {
    }

    FileLogOutput::FileLogOutput( AbsolutePath fixedFilePath, Folder rollingFolder )
        : _mutex{}
        , _fixedFilePath{ std::move( fixedFilePath ) }
        , _rollingFolderPath{ std::move( rollingFolder._path ) }
        , _logFolderPath{}
        , _currentLogFileName{}
        , _pFile{ nullptr }
        , _nextOpenAttempt{}
        , _lastLogHour{ kNoLogHour }
        , _bOpened{ SW_FALSE }
        , _bFixedFileStarted{ SW_FALSE }
        , _bOpenFailureReported{ SW_FALSE }
    {
    }

    FileLogOutput::~FileLogOutput()
    {
        FileLogOutput::close();
    }

    bool FileLogOutput::open()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _bOpened == SW_TRUE )
                return true;
        }

        // 폴더를 알아내고 만드는 호출(`getCurrentPath` · `ensureFolderExists`)은 실패하면 로그를 남기고, 그 로그는 백엔드를 거쳐 이 장치의 `write` 로 들어온다.
        // `write` 가 `_mutex` 를 잡으므로 `_mutex` 를 쥔 채 부르면 같은 스레드가 영구 정지한다 — 락 밖에서 하고, 결과만 락 안에서 넣는다.
        AbsolutePath logFolderPath;
        AbsolutePath fixedAbsPath; // 열 때 절대 경로로 굳힌다 — 기동 중에 작업 폴더가 바뀌어도 같은 파일이다
        if ( _fixedFilePath.empty() )
        {
            logFolderPath = _rollingFolderPath.empty() ? ProcessRoots::get()._output.join( constant::path::kOutputFolders._pLogs ) : _rollingFolderPath;
        }
        else
        {
            fixedAbsPath  = _fixedFilePath; // `-log-file` 은 명령줄이 받을 때 절대화했다(CommandLineDiskPath)
            logFolderPath = fixedAbsPath.getParent();
        }
        // 로그는 `PlatformFileUtil::openFile` 로 스스로 연다(쓰기 입구 `validateWriteAllowed` 는 거절을 로그로 남겨 이 장치로 되돌아온다). 기본 자리는 산출물 폴더 아래라 버전 관리 트리 밖이고,
        // `-log-file` 로 받은 자리는 체크아웃하지 않은 파일(`findNotOpenForEdit`)이면 열지 않는다 — 락 밖이라 이유를 남겨도 된다.
        SW_ASSERT( fixedAbsPath.empty() == false || PathUtil::isPathUnderRoot( ProcessRoots::get()._content.str(), logFolderPath.str(), RootInclusion::IncludeRoot ) == false );
        if ( fixedAbsPath.empty() == false )
        {
            const optional<AbsolutePath> lockedPath = FileWritePolicy::findNotOpenForEdit( fixedAbsPath );
            if ( lockedPath.has_value() )
            {
                SW_LOG_ERROR_ID( "FileLogOutput.LogFileNotOpenForEdit", "The log file '%#' is a checked-in read-only file - not written", lockedPath->str() );
                return false;
            }
        }
        const bool bFolderReady = FileUtil::ensureFolderExists( logFolderPath ).has_value();

        scoped_lock<mutex> lock{ _mutex };
        if ( _bOpened == SW_TRUE )
            return true;

        _logFolderPath      = std::move( logFolderPath );
        _currentLogFileName = fixedAbsPath.str();
        if ( bFolderReady == false )
            return false; // 오류는 `ensureFolderExists` 가 남겼다. 열린 것이 아니므로 `write` 는 줄을 버린다
        _bOpened = SW_TRUE;
        return true;
    }

    void FileLogOutput::close()
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _pFile != nullptr )
        {
            (void)std::fflush( _pFile );
            (void)std::fclose( _pFile );
            _pFile = nullptr;
        }
        _lastLogHour          = kNoLogHour;
        _nextOpenAttempt      = MonotonicNanoseconds{};
        _bOpenFailureReported = SW_FALSE;
        _bOpened              = SW_FALSE;
    }

    void FileLogOutput::write( const LogRecord& record )
    {
        string failedPath;
        {
            scoped_lock<mutex> lock{ _mutex };
            failedPath = writeLocked( record );
        }
        reportOpenFailure( failedPath );
    }

    void FileLogOutput::writeWithoutWaiting( const LogRecord& record )
    {
        if ( _mutex.try_lock() == false )
            return;
        (void)writeLocked( record ); // 기다리지 않는 길(크래시 · 멈춤 보고)에서는 로그를 새로 남기지 않는다
        _mutex.unlock();
    }

    void FileLogOutput::reportOpenFailure( const string& failedPath )
    {
        // `_mutex` 밖에서 남긴다. 백엔드의 장치 쓰기 안에서 불리므로 이 줄은 장치로 되돌아오지 않고 stderr 로만 간다(`AsyncLogBackend::writeEvent` 의 재진입 깊이).
        if ( failedPath.empty() == false )
            SW_LOG_ERROR_ID( "FileLogOutput.OpenFailed", "Could not open the log file '%#' - retrying every few seconds, lines are dropped until then", failedPath );
    }

    string FileLogOutput::writeLocked( const LogRecord& record )
    {
        if ( _bOpened == SW_FALSE )
            return {};

        if ( _fixedFilePath.empty() && record._localTime._hour != _lastLogHour )
        {
            if ( _pFile != nullptr )
            {
                (void)std::fclose( _pFile );
                _pFile = nullptr;
            }

            _lastLogHour = record._localTime._hour;
            StringBuilder<constant::buffer::kMax128> expectedFileName;
            const CalendarDate&                      date = record._localTime._date;
            expectedFileName.appendFormat( "LOG_%#-%#-%#-%#_%#.txt", date._year, date._month, date._day, record._localTime._hour, Process::getSessionID() );
            _currentLogFileName = expectedFileName.toString();
            _nextOpenAttempt    = MonotonicNanoseconds{}; // 새 이름은 바로 열어 본다
        }
        if ( _pFile == nullptr && MonotonicClock::now() >= _nextOpenAttempt )
        {
            string failedPath = openFileLocked();
            if ( _pFile == nullptr )
                return failedPath;
        }
        if ( _pFile == nullptr )
            return {};

        (void)std::fputs( record._formatted.c_str(), _pFile );
        if ( record._level == LogLevel::Error )
            (void)std::fflush( _pFile );
        return {};
    }

    string FileLogOutput::openFileLocked()
    {
        // 고정 경로는 시간으로 나누지 않는다. 앞선 실행의 글은 처음 연 때 한 번만 지운다(닫고 다시 열면 이어 쓴다).
        const bool         bFixed   = _fixedFilePath.empty() == false;
        const AbsolutePath filePath = bFixed ? _fixedFilePath : _logFolderPath.join( _currentLogFileName );
        _pFile                      = PlatformFileUtil::openFile( filePath, bFixed && _bFixedFileStarted == SW_FALSE ? "w" : "a" );
        if ( _pFile != nullptr )
        {
            if ( bFixed )
                _bFixedFileStarted = SW_TRUE;
            _bOpenFailureReported = SW_FALSE;
            return {};
        }
        // 디스크 가득 · 권한 거절은 곧 풀리지 않는다. 줄마다 다시 열면 줄마다 시스템 호출이고, 실패 알림이 이 장치로 되돌아와 줄마다 쏟아진다.
        constexpr Duration kOpenRetryInterval = Duration::fromSeconds( 5 );
        _nextOpenAttempt                      = MonotonicClock::now() + kOpenRetryInterval;
        if ( _bOpenFailureReported == SW_TRUE )
            return {};
        _bOpenFailureReported = SW_TRUE;
        return string( filePath.str() );
    }

    string FileLogOutput::getCurrentLogFilePath() const
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _pFile == nullptr )
            return {};
        // 고정 경로는 이미 절대 경로다(open). 기본 이름은 폴더 안의 파일 이름만 들고 있다.
        return _fixedFilePath.empty() ? _logFolderPath.join( _currentLogFileName ).str() : _currentLogFileName;
    }

    void FileLogOutput::flushWithoutWaiting()
    {
        // Warning 이하는 stdio 버퍼에 머문다(줄마다 fflush 하면 느리다). 크래시로 끝나면 그 버퍼가 사라진다 — 여기서 내보낸다.
        if ( _mutex.try_lock() == false )
            return;
        if ( _pFile != nullptr )
            (void)std::fflush( _pFile );
        _mutex.unlock();
    }
} // namespace sw
