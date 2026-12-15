/**
 * @file PosixPlatformFileSystem.cpp
 * @brief `PlatformFileSystem` 의 파일 시스템 연산(질의 · 폴더 · 지우기 · 복사 · 시각 · 경로 해석 · 나열)의 POSIX 구현입니다.
 * @details POSIX 의 좁은 문자 경로는 인코딩 변환이 없다 - 구분자만 `/` 로 맞춘다. 시각은 Windows 와 같은 눈금(1601 기원 100 ns)으로 바꿔 주고받는다.
 *          Windows 짝은 `File/Windows/WindowsFileSystem.cpp` 다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/File/FileWriteTarget.h"

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    #include "Core/File/PlatformFileSystem.h"
    #include "Core/File/PlatformFileUtil.h"
    #include "Core/Process/Process.h"
    #include "Core/String/StringBuilder.h"
    #include "Core/String/StringUtil.h"

    #include <cerrno>
    #include <climits>
    #include <cstdlib>
    #include <cstring>
    #include <dirent.h>
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <sys/syscall.h>
    #include <time.h>
    #include <unistd.h>

namespace sw
{
    namespace
    {
        struct PosixFileSystemInternal
        {
            /** @brief 1601-01-01(Windows FILETIME 기원)에서 유닉스 기원까지의 100 ns 눈금 수입니다. */
            static constexpr int64 kUnixEpochTicks = 116'444'736'000'000'000;
            /** @brief 복사가 한 번에 읽는 바이트 수입니다. */
            static constexpr size_t kCopyChunkSize = 64 * constant::memory::kBytesPerKilobyte;
            /** @brief 새 폴더의 권한입니다(umask 가 깎는다). */
            static constexpr mode_t kFolderMode = 0777;
            /** @brief 권한 비트(rwx 셋)입니다. */
            static constexpr mode_t kFileModeMask = 0777;

            /** @brief 구분자를 `/` 로 맞춘 경로입니다(`\` 가 섞인 경로도 Windows 와 같은 폴더를 가리킨다). */
            static string toNative( string_view path )
            {
                // 파일 시스템 연산이 모두 지나는 길목이다 - 상대 경로는 빈 글로 돌려 그 연산을 실패시킨다(R2).
                if ( PlatformFileUtil::canAcceptPathInput( path ) == false )
                    return {};
                string separated{ path };
                StringUtil::replaceChar( separated, '\\', '/' );
                return separated;
            }

            /** @brief @p dirFd 기준의 @p pName 자체가 심볼릭 링크인지입니다(따라가지 않는다, `lstat`). 경로로 묻는 링크 판정은 이 함수 하나다. */
            static bool isLinkAt( const int dirFd, const utf8* pName )
            {
                struct stat info;
                return fstatat( dirFd, pName, &info, AT_SYMLINK_NOFOLLOW ) == 0 && S_ISLNK( info.st_mode );
            }

            static int64 toTicks( const timespec& time ) { return static_cast<int64>( time.tv_sec ) * 10'000'000 + time.tv_nsec / 100 + kUnixEpochTicks; }

            static timespec fromTicks( const int64 ticks )
            {
                const int64 sinceUnix = ticks - kUnixEpochTicks;
                int64       seconds   = sinceUnix / 10'000'000;
                int64       rest      = sinceUnix % 10'000'000;
                if ( rest < 0 ) // 1970 이전
                {
                    rest += 10'000'000;
                    --seconds;
                }
                timespec time;
                time.tv_sec  = static_cast<time_t>( seconds );
                time.tv_nsec = static_cast<long>( rest * 100 );
                return time;
            }

            /** @brief 시그널에 끊긴 열기 @p openFn() 을 다시 부릅니다. 열지 못하면 음수입니다. */
            template <typename OpenFn>
            static int retryOpen( OpenFn openFn )
            {
                int descriptor = openFn();
                while ( descriptor < 0 && errno == EINTR )
                {
                    descriptor = openFn();
                }
                return descriptor;
            }

            /** @brief 폴더 안 이름 하나(구분자 · `.` · `..` 없음)인지입니다. 연 폴더 밖을 가리키는 이름은 받지 않는다. */
            static bool isChildName( string_view name ) { return name.empty() == false && name != "." && name != ".." && name.find_first_of( "/\\" ) == string_view::npos; }

            /**
             * @brief 연 폴더 서술자를 그 실제 자리와 함께 @p outFolder 에 담습니다. 자리를 읽지 못하면 닫고 false 입니다.
             * @details 자리는 `/proc/self/fd/<n>` 이 가리키는 곳이다(리눅스 · 안드로이드 커널, Emscripten FS 가 같은 항목을 둔다). 경로 글을 다시 풀지 않고 연 서술자에서 읽는다.
             */
            static bool holdFolder( const int folderFd, HeldFolder& outFolder )
            {
                if ( folderFd < 0 )
                    return false;
                StringBuilder<constant::buffer::kMax64> linkPath;
                linkPath.appendFormat( "/proc/self/fd/%#", folderFd );
                string realPath( constant::file::kMaxPathSize, '\0' );
                for ( ;; )
                {
                    const ssize_t length = readlink( linkPath.c_str(), realPath.data(), realPath.size() );
                    if ( length < 0 || realPath.size() > constant::file::kMaxExtendedPathSize )
                    {
                        close( folderFd );
                        return false;
                    }
                    if ( static_cast<size_t>( length ) < realPath.size() )
                    {
                        realPath.resize( static_cast<size_t>( length ) );
                        break;
                    }
                    realPath.resize( realPath.size() + constant::file::kMaxPathSize ); // 잘렸다 — readlink 는 끝 0 을 쓰지 않고 담은 만큼만 알린다
                }
                outFolder._handle   = folderFd;
                outFolder._realPath = std::move( realPath );
                return true;
            }

            /** @brief 쓰기로 연 서술자를 `FILE*` 로 감쌉니다. 실패하면 서술자를 닫고 nullptr 입니다. */
            static FILE* toStream( const int fileFd, const utf8* pMode )
            {
                if ( fileFd < 0 )
                    return nullptr;
                FILE* const pFile = fdopen( fileFd, pMode );
                if ( pFile == nullptr )
                    close( fileFd );
                return pFile;
            }

            /** @brief 연 나열 @p pDir 의 항목마다 @p visit 를 부릅니다(`forEachChild` · `forEachHeldChild` 몸통). */
            static void visitEntries( DIR* const pDir, const PlatformFileSystem::ChildVisitFn visit, void* pContext )
            {
                using FileKind = PlatformFileSystem::FileKind;
                for ( const dirent* pEntry = readdir( pDir ); pEntry != nullptr; pEntry = readdir( pDir ) )
                {
                    const utf8* pName   = pEntry->d_name;
                    const bool  bDot    = pName[0] == '.' && pName[1] == '\0';
                    const bool  bDotDot = pName[0] == '.' && pName[1] == '.' && pName[2] == '\0';
                    if ( bDot || bDotDot )
                        continue;

                    PlatformFileSystem::FileStatus status{};
                    status._kind  = pEntry->d_type == DT_DIR ? FileKind::Folder : FileKind::Other;
                    status._bLink = pEntry->d_type == DT_LNK;
                    if ( pEntry->d_type != DT_DIR ) // 나열은 크기 · 시각을 주지 않는다 — 파일 · 링크 · 종류를 모르는 항목은 묻는다(링크는 가리키는 쪽의 것)
                    {
                        struct stat info;
                        if ( pEntry->d_type == DT_UNKNOWN )
                            status._bLink = isLinkAt( dirfd( pDir ), pName );
                        if ( fstatat( dirfd( pDir ), pName, &info, 0 ) == 0 )
                        {
                            status._kind       = S_ISDIR( info.st_mode ) ? FileKind::Folder : ( S_ISREG( info.st_mode ) ? FileKind::File : FileKind::Other );
                            status._size       = static_cast<uint64>( info.st_size );
                            status._writeTicks = toTicks( info.st_mtim );
                            status._bReadOnly  = status._kind == FileKind::File && ( info.st_mode & S_IWUSR ) == 0; // `queryStatus` 와 같은 규칙
                        }
                    }
                    if ( visit( pContext, string_view{ pName }, status ) == false )
                        break;
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool PlatformFileSystem::queryStatus( string_view path, FileStatus& outStatus )
    {
        if ( path.empty() )
            return false;
        const string native = PosixFileSystemInternal::toNative( path );
        struct stat  info;
        outStatus._bLink = PosixFileSystemInternal::isLinkAt( AT_FDCWD, native.c_str() );
        if ( stat( native.c_str(), &info ) != 0 ) // 링크는 따라간다
            return false;
        outStatus._kind       = S_ISDIR( info.st_mode ) ? FileKind::Folder : ( S_ISREG( info.st_mode ) ? FileKind::File : FileKind::Other );
        outStatus._size       = static_cast<uint64>( info.st_size );
        outStatus._writeTicks = PosixFileSystemInternal::toTicks( info.st_mtim );
        outStatus._bReadOnly  = ( info.st_mode & S_IWUSR ) == 0;
        return true;
    }

    bool PlatformFileSystem::openHeldFolder( string_view path, HeldFolder& outFolder )
    {
        if ( path.empty() )
            return false;
        const int folderFd = PosixFileSystemInternal::retryOpen( [&path]
        { return open( PosixFileSystemInternal::toNative( path ).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC ); } );
        return PosixFileSystemInternal::holdFolder( folderFd, outFolder );
    }

    bool PlatformFileSystem::openHeldChildFolder( const HeldFolder& parent, string_view name, HeldFolder& outFolder )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return false;
        const string childName{ name };
        const int    folderFd = PosixFileSystemInternal::retryOpen( [&]
        { return openat( static_cast<int>( parent._handle ), childName.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC ); } );
        return PosixFileSystemInternal::holdFolder( folderFd, outFolder );
    }

    void PlatformFileSystem::closeHeldFolder( HeldFolder& folder )
    {
        if ( folder._handle >= 0 )
            close( static_cast<int>( folder._handle ) );
        folder._handle = HeldFolder::kClosedHandle;
        folder._realPath.clear();
    }

    bool PlatformFileSystem::createChildFolder( const HeldFolder& parent, string_view name )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return false;
        return mkdirat( static_cast<int>( parent._handle ), string( name ).c_str(), PosixFileSystemInternal::kFolderMode ) == 0; // umask 가 깎는다
    }

    FILE* PlatformFileSystem::createChildFile( const HeldFolder& parent, string_view name, const uint32 posixMode )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return nullptr;
        const string childName{ name };
        const int    fileFd = PosixFileSystemInternal::retryOpen( [&]
        { return openat( static_cast<int>( parent._handle ), childName.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, static_cast<mode_t>( posixMode ) ); } );
        return PosixFileSystemInternal::toStream( fileFd, "wb" );
    }

    FILE* PlatformFileSystem::openChildForAppend( const HeldFolder& parent, string_view name )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return nullptr;
        const string childName{ name };
        const int    fileFd = PosixFileSystemInternal::retryOpen( [&]
        { return openat( static_cast<int>( parent._handle ), childName.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC, static_cast<mode_t>( kDefaultFileMode ) ); } );
        return PosixFileSystemInternal::toStream( fileFd, "ab" );
    }

    bool PlatformFileSystem::renameChild( const HeldFolder& fromParent, string_view fromName, const HeldFolder& toParent, string_view toName, const bool bReplace )
    {
        using Internal          = PosixFileSystemInternal;
        const bool bNamesValid  = Internal::isChildName( fromName ) && Internal::isChildName( toName );
        const bool bFoldersHeld = fromParent._handle >= 0 && toParent._handle >= 0;
        if ( bNamesValid == false || bFoldersHeld == false )
            return false;
        const string source{ fromName };
        const string target{ toName };
        const int    fromFd = static_cast<int>( fromParent._handle );
        const int    toFd   = static_cast<int>( toParent._handle );
        if ( bReplace )
            return renameat( fromFd, source.c_str(), toFd, target.c_str() ) == 0;
    #if defined( SW_PLATFORM_WEB )
        // 탭 하나의 메모리 파일 시스템이라 다른 프로세스가 이름을 만들 수 없다. Emscripten 에는 renameat2 · linkat 이 없다.
        if ( faccessat( toFd, target.c_str(), F_OK, 0 ) == 0 )
        {
            errno = EEXIST;
            return false;
        }
        return renameat( fromFd, source.c_str(), toFd, target.c_str() ) == 0;
    #else
        #if defined( SYS_renameat2 )
        constexpr uint32 kRenameNoReplace = 1; // linux/fs.h 의 RENAME_NOREPLACE(glibc 2.28 전에는 헤더에 없다)
        if ( ::syscall( SYS_renameat2, fromFd, source.c_str(), toFd, target.c_str(), kRenameNoReplace ) == 0 )
            return true;
        const bool bRenameAt2Unsupported = errno == ENOSYS || errno == EINVAL || errno == EPERM;
        if ( bRenameAt2Unsupported == false )
            return false; // EEXIST 포함 — 대상이 있다
        #endif
        // renameat2 를 모르는 커널(3.15 전) · 파일 시스템 · seccomp. linkat 은 대상이 있으면 EEXIST 로 진다(폴더는 링크할 수 없어 진다).
        if ( linkat( fromFd, source.c_str(), toFd, target.c_str(), 0 ) != 0 )
            return false;
        if ( unlinkat( fromFd, source.c_str(), 0 ) == 0 )
            return true;
        (void)unlinkat( toFd, target.c_str(), 0 ); // 원본을 못 지웠으면 옮기지 못한 것이다 — 새 이름을 거둔다
        return false;
    #endif
    }

    bool PlatformFileSystem::removeChild( const HeldFolder& parent, string_view name )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return false;
        const string childName{ name };
        const int    folderFd = static_cast<int>( parent._handle );
        // 파일 · 링크는 unlink, 폴더는 rmdir(`remove(3)` 와 같은 의미). 링크는 따라가지 않는다.
        if ( unlinkat( folderFd, childName.c_str(), 0 ) == 0 )
            return true;
        if ( errno != EISDIR && errno != EPERM )
            return false;
        return unlinkat( folderFd, childName.c_str(), AT_REMOVEDIR ) == 0;
    }

    bool PlatformFileSystem::queryChildStatus( const HeldFolder& parent, string_view name, FileStatus& outStatus )
    {
        if ( PosixFileSystemInternal::isChildName( name ) == false || parent._handle < 0 )
            return false;
        const string childName{ name };
        const int    folderFd = static_cast<int>( parent._handle );
        struct stat  info;
        if ( fstatat( folderFd, childName.c_str(), &info, AT_SYMLINK_NOFOLLOW ) != 0 )
            return false;
        outStatus        = FileStatus{};
        outStatus._bLink = S_ISLNK( info.st_mode );
        if ( outStatus._bLink && fstatat( folderFd, childName.c_str(), &info, 0 ) != 0 )
            return true; // 끊어진 링크도 항목이다
        outStatus._kind       = S_ISDIR( info.st_mode ) ? FileKind::Folder : ( S_ISREG( info.st_mode ) ? FileKind::File : FileKind::Other );
        outStatus._size       = static_cast<uint64>( info.st_size );
        outStatus._writeTicks = PosixFileSystemInternal::toTicks( info.st_mtim );
        outStatus._bReadOnly  = ( info.st_mode & S_IWUSR ) == 0;
        return true;
    }

    bool PlatformFileSystem::forEachHeldChild( const HeldFolder& folder, const ChildVisitFn visit, void* pContext )
    {
        if ( folder._handle < 0 || visit == nullptr )
            return false;
        // 나열이 쥔 서술자를 닫으므로 복제한다. 경로로 다시 열지 않는다.
        const int listFd = fcntl( static_cast<int>( folder._handle ), F_DUPFD_CLOEXEC, 0 );
        if ( listFd < 0 )
            return false;
        DIR* const pDir = fdopendir( listFd );
        if ( pDir == nullptr )
        {
            close( listFd );
            return false;
        }
        rewinddir( pDir ); // 복제한 서술자는 쥔 서술자와 나열 위치를 나눈다. 앞선 나열이 끝에 둔 위치에서 시작하면 빈 목록이 된다
        PosixFileSystemInternal::visitEntries( pDir, visit, pContext );
        closedir( pDir );
        return true;
    }

    bool PlatformFileSystem::flushHeldFolder( const HeldFolder& folder )
    {
        return folder._handle >= 0 && fsync( static_cast<int>( folder._handle ) ) == 0;
    }

    bool PlatformFileSystem::copyFileToChild( string_view source, const HeldFolder& parent, string_view name )
    {
        using Internal          = PosixFileSystemInternal;
        const bool bTargetValid = Internal::isChildName( name ) && parent._handle >= 0;
        if ( source.empty() || bTargetValid == false )
            return false;
        const string native   = Internal::toNative( source );
        const int    sourceFd = Internal::retryOpen( [&native]
        { return open( native.c_str(), O_RDONLY | O_CLOEXEC ); } );
        if ( sourceFd < 0 )
            return false;
        struct stat info;
        if ( fstat( sourceFd, &info ) != 0 || S_ISREG( info.st_mode ) == false )
        {
            close( sourceFd );
            return false;
        }
        // 없던 이름으로만 만든다(O_EXCL · O_NOFOLLOW) — 그 자리에 미리 둔 링크를 따라 밖에 쓰지 않는다. 원본의 권한 비트를 옮긴다.
        const string childName{ name };
        const int    destinationFd = Internal::retryOpen( [&]
        { return openat( static_cast<int>( parent._handle ), childName.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, info.st_mode & Internal::kFileModeMask ); } );
        if ( destinationFd < 0 )
        {
            const int openError = errno;
            close( sourceFd );
            errno = openError;
            return false;
        }

        bool         bOk = true;
        vector<utf8> chunk( Internal::kCopyChunkSize );
        while ( bOk )
        {
            const ssize_t readBytes = read( sourceFd, chunk.data(), chunk.size() );
            if ( readBytes == 0 )
                break;
            if ( readBytes < 0 )
            {
                bOk = errno == EINTR;
                continue;
            }
            ssize_t written = 0;
            while ( bOk && written < readBytes )
            {
                const ssize_t count = write( destinationFd, chunk.data() + written, static_cast<size_t>( readBytes - written ) );
                if ( count < 0 )
                    bOk = errno == EINTR;
                else
                    written += count;
            }
        }
        const int lastError = errno;
        close( sourceFd );
        if ( close( destinationFd ) != 0 )
            bOk = false;
        if ( bOk == false )
        {
            (void)unlinkat( static_cast<int>( parent._handle ), childName.c_str(), 0 ); // 반쯤 쓴 사본을 남기지 않는다
            errno = lastError;
        }
        return bOk;
    }

    bool PlatformFileSystem::setWritable( string_view path, const bool bWritable )
    {
        if ( path.empty() )
            return false;
        const string native = PosixFileSystemInternal::toNative( path );
        struct stat  info;
        if ( stat( native.c_str(), &info ) != 0 )
            return false;
        // 켤 때는 소유자만(파일이 가진 다른 쓰기 비트는 그대로), 끌 때는 셋 모두 끈다.
        const mode_t mode = bWritable ? ( info.st_mode | S_IWUSR ) : ( info.st_mode & ~static_cast<mode_t>( S_IWUSR | S_IWGRP | S_IWOTH ) );
        return chmod( native.c_str(), mode & 07777 ) == 0;
    }

    bool PlatformFileSystem::setWriteTicks( string_view path, const int64 ticks )
    {
        if ( path.empty() )
            return false;
        const timespec arrTime[2] = {
            { 0, UTIME_OMIT },
            PosixFileSystemInternal::fromTicks( ticks )
        }; // 접근 시각은 건드리지 않는다
        return utimensat( AT_FDCWD, PosixFileSystemInternal::toNative( path ).c_str(), arrTime, 0 ) == 0;
    }

    int64 PlatformFileSystem::getNowTicks()
    {
        timespec now;
        clock_gettime( CLOCK_REALTIME, &now ); // WallClock 은 밀리초 눈금이라 100 ns 파일 시각에 못 쓴다
        return PosixFileSystemInternal::toTicks( now );
    }

    bool PlatformFileSystem::makeAbsolute( string_view path, string& outResult )
    {
        if ( path.empty() )
            return false;
        string native = PosixFileSystemInternal::toNative( path );
        if ( native.empty() )
            return false; // 상대 경로는 거절됐다(R2) - 실행 중 작업 폴더로 풀지 않는다
        if ( native[0] != '/' )
        {
            string current;
            if ( getCurrentFolder( current ) == false )
                return false;
            current.push_back( '/' );
            current.append( native );
            native = current;
        }

        // `.` · `..` 를 글로 정리한다(`realpath` 와 달리 파일이 없어도 된다). 링크는 풀지 않는다.
        string result;
        PathRules::forEachComponent( native, [&result]( string_view part )
        {
            if ( part == ".." )
            {
                const size_t slash = result.rfind( '/' );
                if ( slash != string::npos )
                    result.erase( slash );
            }
            else if ( part.empty() == false && part != "." )
            {
                result.push_back( '/' );
                result.append( part.data(), part.size() );
            }
        } );
        outResult = result.empty() ? string( "/" ) : result;
        return true;
    }

    bool PlatformFileSystem::makeCanonical( string_view path, string& outResult )
    {
        if ( path.empty() )
            return false;
        // 버퍼를 넘기지 않으면 realpath 가 맞는 크기로 할당한다(POSIX.1-2008) - PATH_MAX 버퍼는 그보다 깊은 경로를 실패로 돌렸다.
        utf8* const pResolved = realpath( PosixFileSystemInternal::toNative( path ).c_str(), nullptr );
        if ( pResolved == nullptr )
            return false;
        outResult = pResolved;
        ::free( pResolved );
        return true;
    }

    bool PlatformFileSystem::getCurrentFolder( string& outResult )
    {
        // PATH_MAX 보다 깊은 작업 폴더도 있다 - ERANGE 면 버퍼를 키워 다시 묻는다.
        string buffer( PATH_MAX, '\0' );
        while ( getcwd( buffer.data(), buffer.size() ) == nullptr )
        {
            if ( errno != ERANGE )
                return false;
            buffer.resize( buffer.size() * 2 );
        }
        buffer.resize( StringUtil::strlen( buffer.c_str() ) );
        outResult = std::move( buffer );
        return true;
    }

    bool PlatformFileSystem::setCurrentFolder( string_view path )
    {
        return path.empty() == false && chdir( PosixFileSystemInternal::toNative( path ).c_str() ) == 0;
    }

    bool PlatformFileSystem::getExecutablePath( string& outResult )
    {
    #if defined( SW_PLATFORM_LINUX )
        // `/proc/self/exe` 는 실행 파일을 가리키는 링크다 - 풀어 둔 실제 경로가 답이다.
        return makeCanonical( "/proc/self/exe", outResult );
    #elif defined( SW_PLATFORM_ANDROID )
        // 실행 파일은 zygote(app_process)다 — 앱의 코드는 이 함수가 든 공유 라이브러리(lib<앱>.so)이므로 그 경로가 답이다.
        Dl_info info{};
        if ( dladdr( reinterpret_cast<const void*>( &PlatformFileSystem::getExecutablePath ), &info ) == 0 || info.dli_fname == nullptr )
            return false;
        outResult = info.dli_fname;
        return true;
    #elif defined( SW_PLATFORM_WEB )
        // 브라우저에는 실행 파일 경로가 없다 — 패키지 파일(--preload-file)이 붙는 가상 파일 시스템 뿌리의 앱이다.
        outResult = "/App";
        return true;
    #else
        #error "Unsupported platform"
    #endif
    }

    bool PlatformFileSystem::getTempFolder( string& outResult )
    {
        // 표준 라이브러리 `temp_directory_path` 와 같은 순서로 찾고, 모두 없으면 `/tmp` 다.
        for ( const utf8* pName : { "TMPDIR", "TMP", "TEMP", "TEMPDIR" } )
        {
            if ( Process::tryReadEnvironmentNonEmpty( pName, outResult ) )
                return true;
        }
        outResult = "/tmp";
        return true;
    }

    bool PlatformFileSystem::forEachChild( string_view folder, const ChildVisitFn visit, void* pContext )
    {
        if ( folder.empty() || visit == nullptr )
            return false;
        const string native = PosixFileSystemInternal::toNative( folder );
        DIR* const   pDir   = opendir( native.c_str() );
        if ( pDir == nullptr )
            return false;
        PosixFileSystemInternal::visitEntries( pDir, visit, pContext );
        closedir( pDir );
        return true;
    }

    bool PlatformFileSystem::isLastErrorTransientLock()
    {
        return false; // 이름 바꾸기는 연 파일 때문에 지지 않는다 — 남은 실패(EISDIR · EACCES · EXDEV …)는 다시 해도 같다
    }

    string PlatformFileSystem::describeLastError()
    {
        const int code = errno;
        utf8      arrCode[constant::buffer::kMax64];
        formatTruncated( arrCode, constant::buffer::kMax64, " (%#)", code );
        string message{ std::strerror( code ) };
        message.append( arrCode );
        return message;
    }
} // namespace sw
#endif
