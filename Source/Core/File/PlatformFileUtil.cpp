#include "pch.h"

#include "Core/File/PlatformFileUtil.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"

    #include <io.h>
    #include <share.h>
    #include <shellapi.h>
    #include <winioctl.h>
#elif defined( SW_PLATFORM_POSIX )
    #include <cerrno>
    #include <ctime>
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <sys/syscall.h>
    #include <unistd.h>
    #if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        #include <sys/file.h> // flock — 웹은 잠그지 않는다(`lockFileDescriptor`)
    #endif
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct PlatformFileUtilInternal
        {
            /** @brief 읽으려고 연 파일 수입니다(`recordFileOpenedForRead`). */
            inline static atomic<uint64> s_fileOpenCount{ 0 };
#if !defined( SW_SHIPPING )
            /** @brief 걸린 읽기 관찰자입니다(`registerReadObserver`). */
            inline static ObserverSlot<const FileReadObserver> s_readObserverSlot{};
#endif
            /** @brief 걸린 쓰기 관찰자입니다(`registerWriteObserver`). */
            inline static ObserverSlot<const FileWriteObserver> s_writeObserverSlot{};

#if defined( SW_PLATFORM_POSIX )
            /** @brief 배타 파일(`createExclusiveFile`)을 만들 때의 권한입니다(umask 가 깎는다). */
            static constexpr mode_t kExclusiveFileMode = 0644;

            /** @brief 시그널에 끊긴 `open` 을 다시 부릅니다. 열지 못하면 음수입니다. */
            static int32 openFileDescriptor( const utf8* pPath, int32 flags )
            {
                for ( ;; )
                {
                    const int32 fileDescriptor = ::open( pPath, flags, kExclusiveFileMode );
                    if ( fileDescriptor >= 0 || errno != EINTR )
                        return fileDescriptor;
                }
            }

            /** @brief @p fileDescriptor 에 배타 잠금을 겁니다(@p bWait 이 거짓이면 쥔 쪽이 있을 때 바로 진다). 웹은 탭 하나가 프로세스 하나라 잠글 상대가 없다. 걸면 true 입니다. */
            [[nodiscard]] static bool lockFileDescriptor( int32 fileDescriptor, bool bWait )
            {
    #if defined( SW_PLATFORM_WEB )
                (void)fileDescriptor;
                (void)bWait;
                return true;
    #elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
                for ( ;; )
                {
                    if ( ::flock( fileDescriptor, bWait ? LOCK_EX : ( LOCK_EX | LOCK_NB ) ) == 0 )
                        return true;
                    if ( errno != EINTR )
                        return false;
                }
    #else
        #error "Unsupported platform"
    #endif
            }
#endif

#if defined( SW_PLATFORM_LINUX )
            /** @brief freedesktop 휴지통 폴더입니다(`$XDG_DATA_HOME/Trash`, 없으면 `~/.local/share/Trash`). 홈을 모르면 빈 글입니다. */
            static string findTrashFolder()
            {
                string folder;
                if ( Process::tryReadEnvironmentNonEmpty( "XDG_DATA_HOME", folder ) )
                    folder += "/Trash";
                else if ( Process::tryReadEnvironmentNonEmpty( "HOME", folder ) )
                    folder += "/.local/share/Trash";
                else
                    return {};
                return folder;
            }

            /** @brief 폴더를 가는 길까지 만듭니다. */
            [[nodiscard]] static bool ensureFolders( const string& folder )
            {
                for ( size_t slash = folder.find( '/', 1 ); slash != string::npos; slash = folder.find( '/', slash + 1 ) )
                {
                    (void)::mkdir( folder.substr( 0, slash ).c_str(), 0700 ); // 이미 있으면 실패한다. 마지막 칸의 결과로 판단한다
                }
                return ::mkdir( folder.c_str(), 0700 ) == 0 || errno == EEXIST;
            }

            /** @brief 휴지통 폴더의 `files` · `info` 를 만듭니다. */
            [[nodiscard]] static bool ensureTrashFolder( const string& trashFolder )
            {
                StringBuilder<constant::buffer::kMax1024> filesFolder;
                filesFolder.appendFormat( "%#/files", trashFolder );
                StringBuilder<constant::buffer::kMax1024> infoFolder;
                infoFolder.appendFormat( "%#/info", trashFolder );
                return ensureFolders( string( filesFolder.view() ) ) && ensureFolders( string( infoFolder.view() ) );
            }

            /** @brief 경로의 부모 폴더입니다(`/a/b` → `/a`, `/a` → `/`). */
            static string getParentFolder( const string& path )
            {
                const size_t slash = path.rfind( '/' );
                return slash == 0 || slash == string::npos ? string( "/" ) : path.substr( 0, slash );
            }

            /**
             * @brief @p path 를 rename 으로 옮길 수 있는 휴지통 폴더입니다(freedesktop 휴지통 규격). 홈 휴지통과 같은 파일 시스템이면 홈 휴지통이고,
             *        다르면 그 파일 시스템 꼭대기(`$topdir`)의 `.Trash/<uid>`(관리자가 만든 sticky 폴더이고 링크가 아닐 때) 또는 `.Trash-<uid>` 다.
             *        파일이 없거나 상대 경로면 빈 글입니다. 폴더는 만들어 둔다.
             * @details 다른 파일 시스템 사이 rename 은 실패하므로 홈 휴지통 하나로는 다른 볼륨 파일을 버리지 못했다 - 데스크톱 파일 관리자(GIO · KIO)도 같은 규칙이다.
             */
            static string findTrashFolderFor( const string& path, const string& homeTrash )
            {
                struct stat fileStat{};
                struct stat homeStat{};
                if ( path.empty() || path[0] != '/' || ::lstat( path.c_str(), &fileStat ) != 0 || ::stat( homeTrash.c_str(), &homeStat ) != 0 )
                    return {};
                if ( fileStat.st_dev == homeStat.st_dev )
                    return homeTrash;

                string topFolder = getParentFolder( path );
                while ( topFolder != "/" )
                {
                    struct stat parentStat{};
                    if ( ::stat( getParentFolder( topFolder ).c_str(), &parentStat ) != 0 || parentStat.st_dev != fileStat.st_dev )
                        break;
                    topFolder = getParentFolder( topFolder );
                }
                const string topPrefix = topFolder == "/" ? string() : topFolder;
                const uint64 uid       = static_cast<uint64>( ::getuid() );

                struct stat                               adminStat{};
                StringBuilder<constant::buffer::kMax1024> adminTrash;
                adminTrash.appendFormat( "%#/.Trash", topPrefix );
                if ( ::lstat( adminTrash.c_str(), &adminStat ) == 0 && S_ISDIR( adminStat.st_mode ) && ( adminStat.st_mode & S_ISVTX ) != 0 )
                {
                    StringBuilder<constant::buffer::kMax1024> userTrashBuilder;
                    userTrashBuilder.appendFormat( "%#/%#", adminTrash.view(), uid );
                    const string userTrash( userTrashBuilder.view() );
                    if ( ensureTrashFolder( userTrash ) )
                        return userTrash;
                }
                StringBuilder<constant::buffer::kMax1024> volumeTrashBuilder;
                volumeTrashBuilder.appendFormat( "%#/.Trash-%#", topPrefix, uid );
                const string volumeTrash( volumeTrashBuilder.view() );
                return ensureTrashFolder( volumeTrash ) ? volumeTrash : string();
            }

            /** @brief 파일 하나를 휴지통으로 옮깁니다. 정보 파일을 먼저 배타적으로 만들어 이름을 차지하고(같은 이름은 `.1` · `.2`), 옮기지 못하면 정보 파일을 지웁니다. */
            [[nodiscard]] static bool moveToTrash( const string& path, const string& trashFolder )
            {
                static constexpr int32 kMaxNameAttempt = 1000;
                const size_t           slash           = path.rfind( '/' );
                const string           baseName        = slash != string::npos ? path.substr( slash + 1 ) : path;
                utf8                   arrDate[32]{};
                const time_t           deletionTime = ::time( nullptr );
                tm                     localTime{};
                (void)::localtime_r( &deletionTime, &localTime );
                (void)::strftime( arrDate, sizeof( arrDate ), "%Y-%m-%dT%H:%M:%S", &localTime );

                for ( int32 attempt = 0; attempt < kMaxNameAttempt; ++attempt )
                {
                    StringBuilder<constant::buffer::kMax1024> name;
                    name.append( baseName );
                    if ( attempt > 0 )
                        name.appendFormat( ".%#", attempt );
                    StringBuilder<constant::buffer::kMax1024> infoPath;
                    infoPath.appendFormat( "%#/info/%#.trashinfo", trashFolder, name.view() );
                    StringBuilder<constant::buffer::kMax1024> destinationPath;
                    destinationPath.appendFormat( "%#/files/%#", trashFolder, name.view() );
                    const int32 file = ::open( infoPath.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600 );
                    if ( file < 0 )
                    {
                        if ( errno == EEXIST )
                            continue;
                        return false;
                    }
                    StringBuilder<constant::buffer::kMax4096> text;
                    text.appendFormat( "[Trash Info]\nPath=%#\nDeletionDate=%#\n", PercentUtil::encode( path, &PercentUtil::isUnreservedOrSlash ), arrDate ); // freedesktop `.trashinfo` 의 Path 는 URL 퍼센트 인코딩이다
                    const bool bWritten = ::write( file, text.c_str(), text.size() ) == static_cast<ssize_t>( text.size() );
                    ::close( file );
                    const bool bNameTaken = ::access( destinationPath.c_str(), F_OK ) == 0; // rename 은 있는 파일을 덮어쓴다
                    if ( bWritten && bNameTaken == false && ::rename( path.c_str(), destinationPath.c_str() ) == 0 )
                        return true;
                    ::unlink( infoPath.c_str() );
                    if ( bWritten == false || bNameTaken == false )
                        return false;
                }
                return false;
            }
#endif

#if defined( SW_PLATFORM_WINDOWS )
            /** @brief 스레드마다 하나인 수동 리셋 이벤트입니다 — 동기 위치 읽기가 완료를 기다린다. 스레드가 끝나면 닫는다. */
            struct ThreadReadEvent
            {
                HANDLE _hEvent{ nullptr };

                ~ThreadReadEvent()
                {
                    if ( _hEvent != nullptr )
                        CloseHandle( _hEvent );
                }

                HANDLE get()
                {
                    if ( _hEvent == nullptr )
                        _hEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
                    return _hEvent;
                }
            };

            /** @brief 이 스레드의 읽기 이벤트입니다(처음 부를 때 만든다). 만들지 못하면 nullptr 입니다. */
            static HANDLE getThreadReadEvent()
            {
                thread_local ThreadReadEvent t_readEvent{};
                return t_readEvent.get();
            }
#endif
        };
    } // namespace
} // namespace sw

namespace sw
{
#if !defined( SW_SHIPPING )
    void PlatformFileUtil::recordDeviceRead( size_t byteCount )
    {
        if ( const FileReadObserver* const pObserver = PlatformFileUtilInternal::s_readObserverSlot.get() )
            pObserver->_pRecordDeviceRead( pObserver->_pUser, byteCount );
    }

    void PlatformFileUtil::recordFileOpenedForRead( const DiskPath& filePath, size_t byteCount )
    {
        PlatformFileUtilInternal::s_fileOpenCount.fetch_add( 1, std::memory_order_relaxed );
        if ( const FileReadObserver* const pObserver = PlatformFileUtilInternal::s_readObserverSlot.get() )
            pObserver->_pRecordFileOpenedForRead( pObserver->_pUser, filePath, byteCount );
    }

    PlatformFileUtil::ReadObserverSubscription PlatformFileUtil::registerReadObserver( const FileReadObserver* pObserver )
    {
        return PlatformFileUtilInternal::s_readObserverSlot.bind( pObserver );
    }

    PlatformFileUtil::ReadObserverSuspension PlatformFileUtil::suspendReadObserver()
    {
        return ReadObserverSuspension{ PlatformFileUtilInternal::s_readObserverSlot };
    }
#else
    void PlatformFileUtil::recordDeviceRead( size_t /*byteCount*/ )
    {
    }

    void PlatformFileUtil::recordFileOpenedForRead( const DiskPath& /*filePath*/, size_t /*byteCount*/ )
    {
        PlatformFileUtilInternal::s_fileOpenCount.fetch_add( 1, std::memory_order_relaxed );
    }
#endif

    void PlatformFileUtil::recordFileWritten( const AbsolutePath& filePath )
    {
        if ( const FileWriteObserver* const pObserver = PlatformFileUtilInternal::s_writeObserverSlot.get() )
            pObserver->_pRecordFileWritten( pObserver->_pUser, filePath );
    }

    PlatformFileUtil::WriteObserverSubscription PlatformFileUtil::registerWriteObserver( const FileWriteObserver* pObserver )
    {
        return PlatformFileUtilInternal::s_writeObserverSlot.bind( pObserver );
    }

    PlatformFileUtil::WriteObserverSuspension PlatformFileUtil::suspendWriteObserver()
    {
        return WriteObserverSuspension{ PlatformFileUtilInternal::s_writeObserverSlot };
    }

    bool PlatformFileUtil::canAcceptPathInput( string_view path )
    {
        if ( path.empty() || AbsolutePath::isStrictAbsolute( path ) )
            return true;
        SW_LOG_ERROR_ID( "File.RelativePath", "A relative path reached the OS boundary: '%#' - resolve it where it enters (AbsolutePath::tryResolve, ProcessRoots)", path );
        return false;
    }

#if defined( SW_PLATFORM_WINDOWS )
    wstring PlatformFileUtil::toWindowsFilePath( string_view path )
    {
        string separated{ path };
        StringUtil::replaceChar( separated, '/', '\\' );
        wstring wide = StringUtil::utf8ToUTF16( separated.c_str() );
        if ( wide.size() < kLongPathThreshold || wide.compare( 0, 4, L"\\\\?\\" ) == 0 )
            return wide;
        // 확장 경로는 `.` · `..` 를 풀지 않으므로 먼저 편다.
        const DWORD needed = GetFullPathNameW( wide.c_str(), 0, nullptr, nullptr );
        if ( needed == 0 )
            return {};
        wstring     full( static_cast<size_t>( needed ), L'\0' );
        const DWORD written = GetFullPathNameW( wide.c_str(), needed, full.data(), nullptr );
        if ( written == 0 || written >= needed )
            return {};
        full.resize( static_cast<size_t>( written ) );
        const bool bNetworkShare = full.compare( 0, 2, L"\\\\" ) == 0;
        wstring    prefixed( bNetworkShare ? L"\\\\?\\UNC\\" : L"\\\\?\\" );
        prefixed.append( full, bNetworkShare ? 2 : 0 );
        return prefixed;
    }
#endif

    uint64 PlatformFileUtil::getFileOpenCount()
    {
        return PlatformFileUtilInternal::s_fileOpenCount.load( std::memory_order_relaxed );
    }

    FILE* PlatformFileUtil::openFile( const DiskPath& filePath, const utf8* pMode )
    {
        if ( filePath.empty() || pMode == nullptr )
            return nullptr; // 형식이 엄격한 절대 경로를 보장한다 — 빈 경로(거절된 글)만 남는다
        FILE* pFile{ nullptr };
#if defined( SW_PLATFORM_WINDOWS )
        // 모드는 ASCII 몇 글자다("rb" · "wb" · "a+" ...). 그대로 넓힌다.
        utf16  arrWideMode[constant::buffer::kMax16]{};
        size_t modeLength = 0;
        while ( pMode[modeLength] != '\0' && modeLength + 1 < constant::buffer::kMax16 )
        {
            arrWideMode[modeLength] = static_cast<utf16>( static_cast<uint8>( pMode[modeLength] ) );
            ++modeLength;
        }
        const wstring widePath = toWindowsFilePath( filePath.str() );
        // 공유를 막지 않는다(`_SH_DENYNO`) — POSIX `fopen` 과 같다. `_wfopen_s` 는 배타적으로 열어, 엔진이 쓰는 동안 그 로그 파일을
        // 다른 프로그램(편집기 · tail · 테스트)이 열지 못한다.
        pFile = _wfsopen( widePath.c_str(), arrWideMode, _SH_DENYNO );
#elif defined( SW_PLATFORM_POSIX )
        pFile = fopen( filePath.c_str(), pMode );
#else
    #error "Unsupported platform"
#endif
        return pFile;
    }

    FILE* PlatformFileUtil::createOwnerOnlyFile( const AbsolutePath& filePath )
    {
#if defined( SW_PLATFORM_WINDOWS )
        return openFile( filePath, "wb" );
#elif defined( SW_PLATFORM_POSIX )
        if ( filePath.empty() )
            return nullptr; // 형식이 엄격한 절대 경로를 보장한다 — 빈 경로(거절된 글)만 남는다
        const utf8* const pFilePath = filePath.c_str();
        constexpr int32   kFlags    = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
        int32             fileDescriptor{ -1 };
        for ( int32 attempt = 0; attempt < 2 && fileDescriptor < 0; ++attempt )
        {
            do
            {
                fileDescriptor = ::open( pFilePath, kFlags, S_IRUSR | S_IWUSR );
            } while ( fileDescriptor < 0 && errno == EINTR );
            if ( fileDescriptor < 0 && errno == EEXIST && attempt == 0 )
                (void)::unlink( pFilePath ); // 남은 임시 파일은 넓은 권한일 수 있어 그대로 열지 않는다
        }
        if ( fileDescriptor < 0 )
            return nullptr;
        FILE* const pFile = ::fdopen( fileDescriptor, "wb" );
        if ( pFile == nullptr )
            (void)::close( fileDescriptor );
        return pFile;
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::replaceFile( const AbsolutePath& sourcePath, const AbsolutePath& targetPath, ReplaceMode mode )
    {
        if ( sourcePath.empty() || targetPath.empty() )
            return false;
        const bool bReplace = mode == ReplaceMode::Replace;

#if defined( SW_PLATFORM_WINDOWS )
        const wstring wideSource = toWindowsFilePath( sourcePath.str() );
        const wstring wideTarget = toWindowsFilePath( targetPath.str() );

        // 1) POSIX 방식 이름 바꾸기(Windows 10 1709+, NTFS). 대상 파일을 누가 열고 있어도 바꿔 끼운다 — 연 쪽은 옛 파일을 끝까지 읽는다.
        //    `MoveFileExW` 는 대상을 연 핸들이 하나라도 있으면(삭제 공유로 열었어도) 실패해서, 에디터 · 파일 감시가 자주 읽는 파일은 저장이
        //    계속 실패한다(동시 읽기 테스트에서 재시도 열 번이 모두 실패). 이름 바꾸기 정보의 경로는 전체 경로여야 한다.
        const DWORD fullLength = GetFullPathNameW( wideTarget.c_str(), 0, nullptr, nullptr );
        if ( fullLength > 0 )
        {
            wstring     fullTarget( static_cast<size_t>( fullLength ), L'\0' );
            const DWORD writtenLength = GetFullPathNameW( wideTarget.c_str(), fullLength, fullTarget.data(), nullptr );
            fullTarget.resize( static_cast<size_t>( writtenLength ) );

            // 원본이 링크면 링크 자체의 이름을 바꾼다(`rename(2)` · `MoveFileExW` 와 같다). 따라간 핸들은 링크를 두고 대상 파일을 옮겼다.
            HANDLE hSource = CreateFileW( wideSource.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr );
            if ( writtenLength > 0 && hSource != INVALID_HANDLE_VALUE )
            {
                const size_t      nameBytes = fullTarget.size() * sizeof( utf16 );
                vector<uint8>     infoBytes( sizeof( FILE_RENAME_INFO ) + nameBytes, 0 );
                FILE_RENAME_INFO* pInfo = reinterpret_cast<FILE_RENAME_INFO*>( infoBytes.data() );
                pInfo->Flags            = ( bReplace ? FILE_RENAME_FLAG_REPLACE_IF_EXISTS : 0 ) | FILE_RENAME_FLAG_POSIX_SEMANTICS;
                pInfo->RootDirectory    = nullptr;
                pInfo->FileNameLength   = static_cast<DWORD>( nameBytes );
                std::memcpy( pInfo->FileName, fullTarget.c_str(), nameBytes );
                const BOOL bRenamed = SetFileInformationByHandle( hSource, FileRenameInfoEx, pInfo, static_cast<DWORD>( infoBytes.size() ) );
                CloseHandle( hSource );
                if ( bRenamed != FALSE )
                    return true;
            }
            else if ( hSource != INVALID_HANDLE_VALUE )
            {
                CloseHandle( hSource );
            }
        }

        // 2) POSIX 방식을 모르는 파일 시스템(FAT · exFAT · 일부 네트워크 드라이브) · 오래된 Windows.
        return MoveFileExW( wideSource.c_str(), wideTarget.c_str(), ( bReplace ? MOVEFILE_REPLACE_EXISTING : 0 ) | MOVEFILE_WRITE_THROUGH ) != FALSE;
#elif defined( SW_PLATFORM_WEB )
        // 탭 하나의 메모리 파일 시스템이라 다른 프로세스가 이름을 만들 수 없다. Emscripten 에는 renameat2 · link 가 없다.
        if ( bReplace == false && ::access( targetPath.c_str(), F_OK ) == 0 )
            return false;
        return std::rename( sourcePath.c_str(), targetPath.c_str() ) == 0;
#elif defined( SW_PLATFORM_POSIX )
        if ( bReplace )
            return std::rename( sourcePath.c_str(), targetPath.c_str() ) == 0;
    #if defined( SYS_renameat2 )
        constexpr uint32 kRenameNoReplace = 1; // linux/fs.h 의 RENAME_NOREPLACE(glibc 2.28 전에는 헤더에 없다)
        if ( ::syscall( SYS_renameat2, AT_FDCWD, sourcePath.c_str(), AT_FDCWD, targetPath.c_str(), kRenameNoReplace ) == 0 )
            return true;
        if ( errno != ENOSYS && errno != EINVAL && errno != EPERM )
            return false; // EEXIST 포함 — 대상이 있다
    #endif
        // renameat2 를 모르는 커널(3.15 전) · 파일 시스템 · seccomp. link 는 대상이 있으면 EEXIST 로 진다(폴더는 링크할 수 없어 진다).
        if ( ::link( sourcePath.c_str(), targetPath.c_str() ) != 0 )
            return false;
        if ( ::unlink( sourcePath.c_str() ) == 0 )
            return true;
        (void)::unlink( targetPath.c_str() ); // 원본을 못 지웠으면 옮기지 못한 것이다 — 새 이름을 거둔다
        return false;
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::flushToStorage( FILE* pFile )
    {
        if ( pFile == nullptr )
            return false;
#if defined( SW_PLATFORM_WINDOWS )
        return _commit( _fileno( pFile ) ) == 0;
#elif defined( SW_PLATFORM_POSIX )
        return ::fsync( ::fileno( pFile ) ) == 0;
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::flushFolderToStorage( const DiskPath& folderPath )
    {
        if ( folderPath.empty() )
            return false;
#if defined( SW_PLATFORM_WINDOWS )
        return true;
#elif defined( SW_PLATFORM_POSIX )
        const int32 folderFd = ::open( folderPath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC );
        if ( folderFd < 0 )
            return false;
        const bool bSynced = ::fsync( folderFd ) == 0;
        ::close( folderFd );
        return bSynced;
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::hasRecycleBin()
    {
#if defined( SW_PLATFORM_WINDOWS )
        return true;
#elif defined( SW_PLATFORM_LINUX )
        return PlatformFileUtilInternal::findTrashFolder().empty() == false;
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        return false; // 샌드박스에는 휴지통이 없다(에디터 기능이다)
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::moveToRecycleBin( const vector<AbsolutePath>& listPath )
    {
        if ( listPath.empty() )
            return true;
#if defined( SW_PLATFORM_WINDOWS )
        // 셸 파일 작업의 경로 목록은 경로마다 널 하나, 끝에 널 하나 더다. 셸은 `/` 를 구분자로 받지 않아 `\` 로 바꾼다.
        vector<utf16> listWideChar;
        for ( const AbsolutePath& path : listPath )
        {
            const wstring widePath = StringUtil::utf8ToUTF16( path.c_str() );
            for ( const utf16 ch : widePath )
            {
                listWideChar.push_back( ch == L'/' ? L'\\' : ch );
            }
            listWideChar.push_back( L'\0' );
        }
        listWideChar.push_back( L'\0' );

        SHFILEOPSTRUCTW operation{};
        operation.wFunc  = FO_DELETE;
        operation.pFrom  = listWideChar.data();
        operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
        return SHFileOperationW( &operation ) == 0 && operation.fAnyOperationsAborted == FALSE;
#elif defined( SW_PLATFORM_LINUX )
        const string homeTrash = PlatformFileUtilInternal::findTrashFolder();
        if ( homeTrash.empty() || PlatformFileUtilInternal::ensureTrashFolder( homeTrash ) == false )
            return false;
        for ( const AbsolutePath& path : listPath )
        {
            const string trashFolder = PlatformFileUtilInternal::findTrashFolderFor( path.str(), homeTrash );
            if ( trashFolder.empty() || PlatformFileUtilInternal::moveToTrash( path.str(), trashFolder ) == false )
                return false;
        }
        return true;
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        return false; // hasRecycleBin 이 false 다 — 부르는 쪽이 먼저 묻는다
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::seekTo( FILE* pFile, int64 offset, int32 origin )
    {
        if ( pFile == nullptr )
            return false;

#if defined( SW_PLATFORM_WINDOWS )
        return _fseeki64( pFile, offset, origin ) == 0;
#elif defined( SW_PLATFORM_POSIX )
        return fseeko( pFile, static_cast<off_t>( offset ), origin ) == 0;
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::markSparse( FILE* pFile )
    {
        if ( pFile == nullptr )
            return false;
#if defined( SW_PLATFORM_WINDOWS )
        // NTFS 는 성긴 파일로 표시해야 끝 너머로 건너뛴 구간을 디스크에 쓰지 않는다(표시하지 않으면 건너뛴 구간을 0 으로 채운다).
        const HANDLE handle = reinterpret_cast<HANDLE>( _get_osfhandle( _fileno( pFile ) ) );
        if ( handle == INVALID_HANDLE_VALUE )
            return false;
        DWORD returnedBytes = 0;
        return DeviceIoControl( handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returnedBytes, nullptr ) != FALSE;
#elif defined( SW_PLATFORM_POSIX )
        (void)pFile; // 끝 너머로 건너뛴 구간은 파일 시스템이 저절로 구멍으로 둔다
        return true;
#else
    #error "Unsupported platform"
#endif
    }

    int64 PlatformFileUtil::tellPosition( FILE* pFile )
    {
        if ( pFile == nullptr )
            return kInvalidOffset;

#if defined( SW_PLATFORM_WINDOWS )
        return _ftelli64( pFile );
#elif defined( SW_PLATFORM_POSIX )
        return static_cast<int64>( ftello( pFile ) );
#else
    #error "Unsupported platform"
#endif
    }

    int64 PlatformFileUtil::getOpenFileSizeAndRewind( FILE* pFile )
    {
        if ( seekTo( pFile, 0, SEEK_END ) == false )
            return kInvalidOffset;

        const int64 size = tellPosition( pFile );

        // 크기를 읽었어도 처음으로 되돌리지 못하면 호출하는 쪽이 엉뚱한 위치에서 읽는다. 그래서 실패로 본다.
        if ( seekTo( pFile, 0, SEEK_SET ) == false )
            return kInvalidOffset;

        return size;
    }

    NativeFileHandle PlatformFileUtil::openNativeFileForRead( const DiskPath& filePath )
    {
        if ( filePath.empty() )
            return kInvalidNativeFileHandle;
#if defined( SW_PLATFORM_WINDOWS )
        const wstring widePath = toWindowsFilePath( filePath.str() );
        const HANDLE  hFile    = CreateFileW( widePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr );
        if ( hFile == INVALID_HANDLE_VALUE )
            return kInvalidNativeFileHandle;
        return static_cast<NativeFileHandle>( reinterpret_cast<intptr_t>( hFile ) );
#elif defined( SW_PLATFORM_POSIX )
        int32 fileDescriptor{ -1 };
        do
        {
            fileDescriptor = ::open( filePath.c_str(), O_RDONLY | O_CLOEXEC );
        } while ( fileDescriptor < 0 && errno == EINTR );
        if ( fileDescriptor < 0 )
            return kInvalidNativeFileHandle;
        // 디렉터리는 열리지만 읽을 수 없다 — 파일로 다루지 않는다(Windows 는 CreateFileW 가 거절한다).
        struct stat fileStat{};
        if ( fstat( fileDescriptor, &fileStat ) != 0 || S_ISREG( fileStat.st_mode ) == 0 )
        {
            ::close( fileDescriptor );
            return kInvalidNativeFileHandle;
        }
        return static_cast<NativeFileHandle>( fileDescriptor );
#else
    #error "Unsupported platform"
#endif
    }

    NativeFileHandle PlatformFileUtil::createNativeFileForWrite( const utf8* pFilePath )
    {
        if ( pFilePath == nullptr || pFilePath[0] == '\0' )
            return kInvalidNativeFileHandle;
#if defined( SW_PLATFORM_WINDOWS )
        // 힙 없이 스택에서 UTF-16 으로 바꾼다(StringUtil::utf8ToUTF16 은 할당한다).
        utf16 arrWidePath[constant::buffer::kMax1024]{};
        if ( MultiByteToWideChar( CP_UTF8, 0, pFilePath, -1, arrWidePath, static_cast<int32>( constant::buffer::kMax1024 ) ) == 0 )
            return kInvalidNativeFileHandle;
        const HANDLE hFile = CreateFileW( arrWidePath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
        if ( hFile == INVALID_HANDLE_VALUE )
            return kInvalidNativeFileHandle;
        return static_cast<NativeFileHandle>( reinterpret_cast<intptr_t>( hFile ) );
#elif defined( SW_PLATFORM_POSIX )
        int32 fileDescriptor{ -1 };
        do
        {
            fileDescriptor = ::open( pFilePath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644 );
        } while ( fileDescriptor < 0 && errno == EINTR );
        if ( fileDescriptor < 0 )
            return kInvalidNativeFileHandle;
        return static_cast<NativeFileHandle>( fileDescriptor );
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::writeNativeFile( NativeFileHandle handle, const void* pData, size_t size )
    {
        if ( handle == kInvalidNativeFileHandle || ( pData == nullptr && size > 0 ) )
            return false;
        const uint8* pCursor = static_cast<const uint8*>( pData );
        while ( size > 0 )
        {
            const size_t chunkBytes = size < constant::file::kMaxFileReadChunkBytes ? size : constant::file::kMaxFileReadChunkBytes;
#if defined( SW_PLATFORM_WINDOWS )
            DWORD written{ 0 };
            if ( WriteFile( reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) ), pCursor, static_cast<DWORD>( chunkBytes ), &written, nullptr ) == FALSE || written == 0 )
                return false;
#elif defined( SW_PLATFORM_POSIX )
            const ssize_t written = ::write( static_cast<int32>( handle ), pCursor, chunkBytes );
            if ( written < 0 && errno == EINTR )
                continue;
            if ( written <= 0 )
                return false;
#else
    #error "Unsupported platform"
#endif
            pCursor += written;
            size -= static_cast<size_t>( written );
        }
        return true;
    }

    void PlatformFileUtil::closeNativeFile( NativeFileHandle handle )
    {
        if ( handle == kInvalidNativeFileHandle )
            return;
#if defined( SW_PLATFORM_WINDOWS )
        CloseHandle( reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) ) );
#elif defined( SW_PLATFORM_POSIX )
        ::close( static_cast<int32>( handle ) );
#else
    #error "Unsupported platform"
#endif
    }

    int64 PlatformFileUtil::getNativeFileSize( NativeFileHandle handle )
    {
        if ( handle == kInvalidNativeFileHandle )
            return kInvalidOffset;
#if defined( SW_PLATFORM_WINDOWS )
        LARGE_INTEGER size{};
        if ( GetFileSizeEx( reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) ), &size ) == FALSE )
            return kInvalidOffset;
        return static_cast<int64>( size.QuadPart );
#elif defined( SW_PLATFORM_POSIX )
        struct stat fileStat{};
        if ( fstat( static_cast<int32>( handle ), &fileStat ) != 0 )
            return kInvalidOffset;
        return static_cast<int64>( fileStat.st_size );
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::truncateNativeFile( NativeFileHandle handle )
    {
        if ( handle == kInvalidNativeFileHandle )
            return false;
#if defined( SW_PLATFORM_WINDOWS )
        const HANDLE hFile = reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) );
        return SetFilePointerEx( hFile, LARGE_INTEGER{}, nullptr, FILE_BEGIN ) != FALSE && SetEndOfFile( hFile ) != FALSE;
#elif defined( SW_PLATFORM_POSIX )
        return ::ftruncate( static_cast<int32>( handle ), 0 ) == 0 && ::lseek( static_cast<int32>( handle ), 0, SEEK_SET ) == 0;
#else
    #error "Unsupported platform"
#endif
    }

    // 잠금은 OS 가 쥔다. 공유 없이 연 핸들(Windows)과 flock(POSIX)은 프로세스가 크래시 · 강제 종료로 끝나도 커널이 핸들을 닫으며 풀린다.
    // 출처: https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew ("If this parameter is zero ... cannot be opened again until the handle ... is closed")
    //       https://learn.microsoft.com/en-us/windows/win32/procthread/terminating-a-process ("open handles to kernel objects are closed automatically when a process terminates")
    //       https://man7.org/linux/man-pages/man2/flock.2.html (LOCK_EX · LOCK_NB · EWOULDBLOCK, 서술자를 모두 닫으면 풀린다)
    // fcntl 잠금은 같은 프로세스가 그 파일의 아무 서술자를 닫아도 풀려 쓰지 않는다. 언리얼 `FPlatformProcess` 의 프로세스 간 잠금과 같은 자리다.
    NativeFileHandle PlatformFileUtil::createExclusiveFile( const AbsolutePath& filePath )
    {
        if ( filePath.empty() )
            return kInvalidNativeFileHandle;
#if defined( SW_PLATFORM_WINDOWS )
        // 보안 속성 nullptr — 자식 프로세스가 핸들을 물려받아 주인이 끝난 뒤에도 잠금을 쥐지 않는다
        const wstring widePath = toWindowsFilePath( filePath.str() );
        const HANDLE  hFile    = CreateFileW( widePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr );
        if ( hFile == INVALID_HANDLE_VALUE )
            return kInvalidNativeFileHandle;
        return static_cast<NativeFileHandle>( reinterpret_cast<intptr_t>( hFile ) );
#elif defined( SW_PLATFORM_POSIX )
        const int32 fileDescriptor = PlatformFileUtilInternal::openFileDescriptor( filePath.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC );
        if ( fileDescriptor < 0 )
            return kInvalidNativeFileHandle;
        // 만든 뒤 잠그기 전 틈에 회수 쪽이 먼저 잡을 수 있다 — 회수는 빈 잠금 파일을 만드는 중으로 보고 곧 놓으므로 기다린다
        if ( PlatformFileUtilInternal::lockFileDescriptor( fileDescriptor, true ) == false )
        {
            ::close( fileDescriptor );
            return kInvalidNativeFileHandle;
        }
        return static_cast<NativeFileHandle>( fileDescriptor );
#else
    #error "Unsupported platform"
#endif
    }

    NativeFileHandle PlatformFileUtil::tryOpenExclusiveFile( const AbsolutePath& filePath )
    {
        if ( filePath.empty() )
            return kInvalidNativeFileHandle;
#if defined( SW_PLATFORM_WINDOWS )
        // 읽기 · 쓰기를 공유하지 않아 주인이 쥔 동안에는 열리지 않는다. 지우기만 공유해 회수가 쥔 채로 잠금 파일을 지운다(다른 회수가 그 사이 잡지 못한다).
        const wstring widePath = toWindowsFilePath( filePath.str() );
        const HANDLE  hFile    = CreateFileW( widePath.c_str(), GENERIC_READ, FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
        if ( hFile == INVALID_HANDLE_VALUE )
            return kInvalidNativeFileHandle;
        return static_cast<NativeFileHandle>( reinterpret_cast<intptr_t>( hFile ) );
#elif defined( SW_PLATFORM_POSIX )
        // NFS 는 배타 flock 을 쓰기로 연 서술자에만 준다(flock(2))
        const int32 fileDescriptor = PlatformFileUtilInternal::openFileDescriptor( filePath.c_str(), O_RDWR | O_CLOEXEC );
        if ( fileDescriptor < 0 )
            return kInvalidNativeFileHandle;
        if ( PlatformFileUtilInternal::lockFileDescriptor( fileDescriptor, false ) == false )
        {
            ::close( fileDescriptor );
            return kInvalidNativeFileHandle;
        }
        return static_cast<NativeFileHandle>( fileDescriptor );
#else
    #error "Unsupported platform"
#endif
    }

    bool PlatformFileUtil::readNativeFileAt( NativeFileHandle handle, uint64 offset, void* pDestination, size_t size, size_t& outReadBytes )
    {
        outReadBytes = 0;
        if ( handle == kInvalidNativeFileHandle || ( pDestination == nullptr && size > 0 ) )
            return false;
        recordDeviceRead( size );

        uint8* pCursor = static_cast<uint8*>( pDestination );
        while ( outReadBytes < size )
        {
            const size_t remaining  = size - outReadBytes;
            const size_t chunkBytes = remaining < constant::file::kMaxFileReadChunkBytes ? remaining : constant::file::kMaxFileReadChunkBytes;
            const uint64 position   = offset + outReadBytes;
#if defined( SW_PLATFORM_WINDOWS )
            const HANDLE hEvent = PlatformFileUtilInternal::getThreadReadEvent();
            if ( hEvent == nullptr )
                return false;
            OVERLAPPED overlapped{};
            overlapped.Offset     = static_cast<DWORD>( position & 0xFFFFFFFFull );
            overlapped.OffsetHigh = static_cast<DWORD>( position >> 32 );
            // 낮은 비트를 세운 이벤트 — 핸들이 완료 포트에 묶여 있어도(AsyncFileIOSubsystem IOCP) 이 읽기의 완료는 포트로 가지 않는다.
            overlapped.hEvent = reinterpret_cast<HANDLE>( reinterpret_cast<uintptr_t>( hEvent ) | 1 );

            const HANDLE hFile = reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) );
            DWORD        readBytes{ 0 };
            if ( ReadFile( hFile, pCursor + outReadBytes, static_cast<DWORD>( chunkBytes ), nullptr, &overlapped ) == FALSE )
            {
                const DWORD errorCode = GetLastError();
                if ( errorCode == ERROR_HANDLE_EOF )
                    return true;
                if ( errorCode != ERROR_IO_PENDING )
                    return false;
            }
            if ( GetOverlappedResult( hFile, &overlapped, &readBytes, TRUE ) == FALSE )
                return GetLastError() == ERROR_HANDLE_EOF;
#elif defined( SW_PLATFORM_POSIX )
            ssize_t readBytes{ -1 };
            do
            {
                readBytes = ::pread( static_cast<int32>( handle ), pCursor + outReadBytes, chunkBytes, static_cast<off_t>( position ) );
            } while ( readBytes < 0 && errno == EINTR );
            if ( readBytes < 0 )
                return false;
#else
    #error "Unsupported platform"
#endif
            if ( readBytes == 0 )
                return true; // 파일 끝
            outReadBytes += static_cast<size_t>( readBytes );
        }
        return true;
    }
} // namespace sw
