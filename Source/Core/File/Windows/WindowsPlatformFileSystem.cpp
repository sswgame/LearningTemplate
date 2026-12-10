/**
 * @file WindowsPlatformFileSystem.cpp
 * @brief `PlatformFileSystem` 의 파일 시스템 연산(질의 · 폴더 · 지우기 · 복사 · 시각 · 경로 해석 · 나열)의 Win32 구현입니다.
 * @details 경로는 UTF-8 → UTF-16 으로 직접 바꿔 넓은 문자 API 에 넘긴다(좁은 문자 API 는 ANSI 코드 페이지로 읽는다). 오류는 던지지 않고 `bool` 로 돌려준다.
 *          경로를 돌려주는 호출은 `queryPath` 가 OS 가 알린 필요 크기만큼 버퍼를 키워 받는다(윈도우 경로 상한 32767 자까지).
 *          POSIX 짝은 `File/Posix/PosixFileSystem.cpp` 다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/PlatformOSHeaders.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/File/PlatformFileSystem.h"
    #include "Core/File/PlatformFileUtil.h"
    #include "Core/Math/MathUtil.h"
    #include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct WindowsFileSystemInternal
        {
            static constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

            /** @brief UTF-8 경로를 넓은 문자 경로로 바꿉니다(구분자는 `\`). 빈 경로는 빈 글입니다. */
            static wstring toWide( string_view path )
            {
                // 파일 시스템 연산이 모두 지나는 길목이다 - 상대 경로는 빈 글로 돌려 그 연산을 실패시킨다(R2).
                if ( PlatformFileUtil::canAcceptPathInput( path ) == false )
                    return {};
                return PlatformFileUtil::toWindowsFilePath( path );
            }

            /** @brief `toWide` 와 같되 확장 경로 접두를 붙이지 않습니다 — 접두를 받지 않는 API(`SetCurrentDirectoryW`)용입니다. */
            static wstring toWidePlain( string_view path )
            {
                if ( PlatformFileUtil::canAcceptPathInput( path ) == false )
                    return {};
                string separated{ path };
                StringUtil::replaceChar( separated, '/', '\\' );
                return StringUtil::utf8ToUTF16( separated.c_str() );
            }

            /**
             * @brief 넓은 문자 경로를 `/` 구분 UTF-8 로 바꿉니다. 확장 경로 접두는 뗀다(`\\?\C:\x` → `C:/x`, `\\?\UNC\server\share` → `//server/share`).
             * @details 접두는 OS 경계에서 들어가는 쪽에만 붙이는 표기다(`toWindowsFilePath`). 나가는 경로에 남으면 같은 폴더의 248 자 미만 경로와 이상 경로가
             *          첫 성분부터 달라 `makeRelativePath` 가 긴 파일을 그 폴더 밖으로 판정했다.
             */
            static string toUTF8( const wchar_t* pWidePath )
            {
                const std::wstring_view wide{ pWidePath };
                wstring                 plain;
                if ( wide.substr( 0, 8 ) == L"\\\\?\\UNC\\" )
                {
                    plain = L"\\\\";
                    plain.append( wide.substr( 8 ) );
                }
                else if ( wide.substr( 0, 4 ) == L"\\\\?\\" )
                {
                    plain = wstring( wide.substr( 4 ) );
                }
                else
                {
                    plain = wstring( wide );
                }
                string result = StringUtil::utf16ToUTF8( plain.c_str() );
                StringUtil::replaceChar( result, '\\', '/' );
                return result;
            }

            static int64 toTicks( const FILETIME& fileTime ) { return static_cast<int64>( ( static_cast<uint64>( fileTime.dwHighDateTime ) << 32 ) | fileTime.dwLowDateTime ); }

            static FILETIME fromTicks( const int64 ticks )
            {
                FILETIME fileTime;
                fileTime.dwLowDateTime  = static_cast<DWORD>( static_cast<uint64>( ticks ) & 0xFFFFFFFFu );
                fileTime.dwHighDateTime = static_cast<DWORD>( static_cast<uint64>( ticks ) >> 32 );
                return fileTime;
            }

            /** @brief 심볼릭 링크 · 정션(폴더를 다른 곳으로 잇는 재해석 지점)인지입니다. OneDrive 자리 표시 같은 다른 재해석 지점은 링크가 아니다. */
            static bool isLinkTag( const DWORD reparseTag ) { return reparseTag == IO_REPARSE_TAG_SYMLINK || reparseTag == IO_REPARSE_TAG_MOUNT_POINT; }

            /** @brief 핸들이 링크를 따라가 대상을 열지, 링크 자체를 열지입니다. 이 파일의 모든 `CreateFileW` 가 `openExisting` 으로 이것을 고른다. */
            enum class LinkHandling : uint8
            {
                FollowLink,     ///< 대상을 연다(POSIX `stat` · `realpath` · `utimensat( …, 0 )`)
                OpenLinkItself, ///< 링크 자체를 연다(`FILE_FLAG_OPEN_REPARSE_POINT`, POSIX `lstat`)
            };

            /** @brief 있는 파일 · 폴더를 엽니다(폴더도 열리게 `FILE_FLAG_BACKUP_SEMANTICS`). 실패면 `INVALID_HANDLE_VALUE` 입니다. */
            static HANDLE openExisting( const wstring& wide, const DWORD access, const LinkHandling linkHandling )
            {
                const DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | ( linkHandling == LinkHandling::OpenLinkItself ? FILE_FLAG_OPEN_REPARSE_POINT : 0 );
                return CreateFileW( wide.c_str(), access, kShareAll, nullptr, OPEN_EXISTING, flags, nullptr );
            }

            /**
             * @brief 경로 자체가 링크(심볼릭 링크 · 정션)인지입니다. 경로로 묻는 링크 판정은 이 함수 하나다(나열은 `WIN32_FIND_DATAW::dwReserved0` 를 `isLinkTag` 로 본다).
             * @details 재분석 지점 태그는 링크 자체를 연 핸들에서 읽는다. 따라간 핸들은 대상의 태그(보통 0)를 주므로 정션이 링크가 아닌 폴더로 보였고,
             *          `removeFolder` 가 정션을 따라가 대상 폴더 안을 지웠다.
             */
            static bool isLink( const wstring& wide )
            {
                const HANDLE handle = openExisting( wide, FILE_READ_ATTRIBUTES, LinkHandling::OpenLinkItself );
                if ( handle == INVALID_HANDLE_VALUE )
                    return false;
                FILE_ATTRIBUTE_TAG_INFO tagInfo{};
                // 태그는 재분석 지점 속성이 있을 때만 뜻이 있다(FILE_ATTRIBUTE_TAG_INFO 문서)
                const bool bLink = GetFileInformationByHandleEx( handle, FileAttributeTagInfo, &tagInfo, sizeof( tagInfo ) ) != FALSE &&
                                   ( tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) != 0 && isLinkTag( tagInfo.ReparseTag );
                CloseHandle( handle );
                return bLink;
            }

            /**
             * @brief 경로를 돌려주는 Win32 호출 @p query( 버퍼, 용량 ) 를 다 담길 때까지 버퍼를 키워 부르고 `/` 구분 UTF-8 로 돌려줍니다.
             * @details 성공이면 끝 0 을 뺀 글자 수, 모자라면 끝 0 을 포함한 필요 크기, 실패면 0 이 온다(`GetFullPathNameW` · `GetFinalPathNameByHandleW` ·
             *          `GetCurrentDirectoryW` · `GetTempPathW` 의 공통 계약). 고정 버퍼는 긴 경로 접두(`\\?\`)로 다루는 4096 자 넘는 경로를 실패로 돌렸다.
             */
            template <typename QueryFn>
            static bool queryPath( QueryFn query, string& outResult )
            {
                wstring buffer( constant::file::kMaxPathSize, L'\0' );
                while ( buffer.size() <= constant::file::kMaxExtendedPathSize )
                {
                    const DWORD written = query( buffer.data(), static_cast<DWORD>( buffer.size() ) );
                    if ( written == 0 )
                        return false;
                    if ( written < buffer.size() )
                    {
                        buffer.resize( written );
                        outResult = toUTF8( buffer.c_str() );
                        return true;
                    }
                    // 두 호출 사이에 경로가 바뀌어도(현재 폴더) 버퍼는 늘 커진다 - 상한에서 멈춘다.
                    buffer.resize( MathUtil::max<size_t>( written, buffer.size() + 1 ) );
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool PlatformFileSystem::queryStatus( string_view path, FileStatus& outStatus )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;

        WIN32_FILE_ATTRIBUTE_DATA data{};
        if ( GetFileAttributesExW( wide.c_str(), GetFileExInfoStandard, &data ) == FALSE )
            return false;

        outStatus._bLink = false;
        // 링크의 속성은 링크 자체의 것이다 - 가리키는 대상의 종류 · 크기는 따라간 핸들로 묻는다(끊어진 링크는 없는 것).
        if ( ( data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) != 0 )
        {
            outStatus._bLink    = WindowsFileSystemInternal::isLink( wide );
            const HANDLE handle = WindowsFileSystemInternal::openExisting( wide, FILE_READ_ATTRIBUTES, WindowsFileSystemInternal::LinkHandling::FollowLink );
            if ( handle == INVALID_HANDLE_VALUE )
                return false;
            BY_HANDLE_FILE_INFORMATION info{};
            const BOOL                 bOk = GetFileInformationByHandle( handle, &info );
            CloseHandle( handle );
            if ( bOk == FALSE )
                return false;
            data.dwFileAttributes = info.dwFileAttributes;
            data.nFileSizeHigh    = info.nFileSizeHigh;
            data.nFileSizeLow     = info.nFileSizeLow;
            data.ftLastWriteTime  = info.ftLastWriteTime;
        }

        outStatus._kind       = ( data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) != 0 ? FileKind::Folder : FileKind::File;
        outStatus._size       = ( static_cast<uint64>( data.nFileSizeHigh ) << 32 ) | data.nFileSizeLow;
        outStatus._writeTicks = WindowsFileSystemInternal::toTicks( data.ftLastWriteTime );
        outStatus._bReadOnly  = ( data.dwFileAttributes & FILE_ATTRIBUTE_READONLY ) != 0;
        return true;
    }

    bool PlatformFileSystem::createFolder( string_view path )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        return wide.empty() == false && CreateDirectoryW( wide.c_str(), nullptr ) != FALSE;
    }

    bool PlatformFileSystem::removeEntry( string_view path )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;
        const DWORD attributes = GetFileAttributesW( wide.c_str() );
        if ( attributes == INVALID_FILE_ATTRIBUTES )
            return false;
        if ( ( attributes & FILE_ATTRIBUTE_READONLY ) != 0 && SetFileAttributesW( wide.c_str(), attributes & ~static_cast<DWORD>( FILE_ATTRIBUTE_READONLY ) ) == FALSE )
            return false;
        // 폴더 링크도 `RemoveDirectoryW` 가 링크만 지운다(가리키는 폴더는 건드리지 않는다).
        const BOOL bRemoved = ( attributes & FILE_ATTRIBUTE_DIRECTORY ) != 0 ? RemoveDirectoryW( wide.c_str() ) : DeleteFileW( wide.c_str() );
        return bRemoved != FALSE;
    }

    bool PlatformFileSystem::copyFile( string_view source, string_view destination, const CopyMode mode )
    {
        const wstring wideSource      = WindowsFileSystemInternal::toWide( source );
        const wstring wideDestination = WindowsFileSystemInternal::toWide( destination );
        const BOOL    bFailIfExists   = mode == CopyMode::FailIfExists ? TRUE : FALSE;
        return wideSource.empty() == false && wideDestination.empty() == false && CopyFileW( wideSource.c_str(), wideDestination.c_str(), bFailIfExists ) != FALSE;
    }

    bool PlatformFileSystem::setWritable( string_view path, const bool bWritable )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;
        const DWORD attributes = GetFileAttributesW( wide.c_str() );
        if ( attributes == INVALID_FILE_ATTRIBUTES )
            return false;
        DWORD updated = bWritable ? ( attributes & ~static_cast<DWORD>( FILE_ATTRIBUTE_READONLY ) ) : ( attributes | FILE_ATTRIBUTE_READONLY );
        if ( updated == 0 )
            updated = FILE_ATTRIBUTE_NORMAL; // 속성 0 은 "바꾸지 않음" 이라 NORMAL 로 쓴다
        return SetFileAttributesW( wide.c_str(), updated ) != FALSE;
    }

    bool PlatformFileSystem::setWriteTicks( string_view path, const int64 ticks )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;
        const HANDLE handle = WindowsFileSystemInternal::openExisting( wide, FILE_WRITE_ATTRIBUTES, WindowsFileSystemInternal::LinkHandling::FollowLink );
        if ( handle == INVALID_HANDLE_VALUE )
            return false;
        const FILETIME fileTime = WindowsFileSystemInternal::fromTicks( ticks );
        const BOOL     bOk      = SetFileTime( handle, nullptr, nullptr, &fileTime );
        CloseHandle( handle );
        return bOk != FALSE;
    }

    int64 PlatformFileSystem::getNowTicks()
    {
        FILETIME fileTime;
        GetSystemTimePreciseAsFileTime( &fileTime ); // WallClock 은 밀리초 눈금이라 100 ns 파일 시각에 못 쓴다
        return WindowsFileSystemInternal::toTicks( fileTime );
    }

    bool PlatformFileSystem::makeAbsolute( string_view path, string& outResult )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;
        return WindowsFileSystemInternal::queryPath( [&wide]( wchar_t* pBuffer, const DWORD capacity )
        { return GetFullPathNameW( wide.c_str(), capacity, pBuffer, nullptr ); },
                                                     outResult );
    }

    bool PlatformFileSystem::makeCanonical( string_view path, string& outResult )
    {
        const wstring wide = WindowsFileSystemInternal::toWide( path );
        if ( wide.empty() )
            return false;
        const HANDLE handle = WindowsFileSystemInternal::openExisting( wide, 0, WindowsFileSystemInternal::LinkHandling::FollowLink );
        if ( handle == INVALID_HANDLE_VALUE )
            return false;
        // 확장 경로 접두는 toUTF8 이 뗀다
        const bool bOk = WindowsFileSystemInternal::queryPath(
            [handle]( wchar_t* pBuffer, const DWORD capacity )
        { return GetFinalPathNameByHandleW( handle, pBuffer, capacity, VOLUME_NAME_DOS ); }, outResult );
        CloseHandle( handle );
        return bOk;
    }

    bool PlatformFileSystem::getCurrentFolder( string& outResult )
    {
        return WindowsFileSystemInternal::queryPath( []( wchar_t* pBuffer, const DWORD capacity )
        { return GetCurrentDirectoryW( capacity, pBuffer ); }, outResult );
    }

    bool PlatformFileSystem::setCurrentFolder( string_view path )
    {
        const wstring wide = WindowsFileSystemInternal::toWidePlain( path );
        return wide.empty() == false && SetCurrentDirectoryW( wide.c_str() ) != FALSE;
    }

    bool PlatformFileSystem::getExecutablePath( string& outResult )
    {
        // `GetModuleFileNameW` 는 버퍼가 모자라면 잘라서 돌려주고, 그 사실을 반환값(= 버퍼 크기)으로만 알린다. 잘린 경로를 쓰면 exe 위치를 기준으로 찾는
        // 모듈 DLL · RHI 백엔드 · 셰이더가 모두 "없다" 가 되고 원인은 남지 않는다. 그래서 다 담길 때까지 버퍼를 키운다(윈도우 경로 상한 32767 자까지).
        wstring buffer( constant::file::kMaxPathSize, L'\0' );
        while ( buffer.size() <= constant::file::kMaxExtendedPathSize )
        {
            const DWORD written = GetModuleFileNameW( nullptr, buffer.data(), static_cast<DWORD>( buffer.size() ) );
            if ( written == 0 )
                return false;
            if ( written < buffer.size() ) // 같으면 잘린 것이다
            {
                buffer.resize( written );
                outResult = WindowsFileSystemInternal::toUTF8( buffer.c_str() );
                return true;
            }
            buffer.resize( buffer.size() * 2 );
        }
        return false;
    }

    bool PlatformFileSystem::getTempFolder( string& outResult )
    {
        return WindowsFileSystemInternal::queryPath( []( wchar_t* pBuffer, const DWORD capacity )
        { return GetTempPathW( capacity, pBuffer ); }, outResult );
    }

    bool PlatformFileSystem::forEachChild( string_view folder, const ChildVisitFn visit, void* pContext )
    {
        wstring pattern = WindowsFileSystemInternal::toWide( folder );
        if ( pattern.empty() || visit == nullptr )
            return false;
        if ( pattern.back() != L'\\' )
            pattern.push_back( L'\\' );
        pattern.push_back( L'*' );

        WIN32_FIND_DATAW data{};
        const HANDLE     find = FindFirstFileExW( pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH );
        if ( find == INVALID_HANDLE_VALUE )
            return false;

        do
        {
            const wchar_t* pName = data.cFileName;
            if ( pName[0] == L'.' && ( pName[1] == L'\0' || ( pName[1] == L'.' && pName[2] == L'\0' ) ) )
                continue;
            const string name = StringUtil::utf16ToUTF8( pName );
            FileStatus   status{};
            status._kind       = ( data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) != 0 ? FileKind::Folder : FileKind::File;
            status._size       = ( static_cast<uint64>( data.nFileSizeHigh ) << 32 ) | data.nFileSizeLow;
            status._writeTicks = WindowsFileSystemInternal::toTicks( data.ftLastWriteTime );
            status._bLink      = ( data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) != 0 && WindowsFileSystemInternal::isLinkTag( data.dwReserved0 );
            if ( status._bLink && status._kind == FileKind::File )
            {
                string linkPath{ folder }; // 나열이 준 크기 · 시각은 링크 자체의 것이다 — 가리키는 파일에 묻는다
                linkPath.push_back( '/' );
                linkPath.append( name );
                FileStatus target{};
                if ( queryStatus( linkPath, target ) )
                {
                    status._size       = target._size;
                    status._writeTicks = target._writeTicks;
                }
            }
            if ( visit( pContext, name, status ) == false )
                break;
        } while ( FindNextFileW( find, &data ) != FALSE );

        FindClose( find );
        return true;
    }

    string PlatformFileSystem::describeLastError()
    {
        const DWORD code                                  = GetLastError();
        wchar_t     arrMessage[constant::buffer::kMax512] = {};
        const DWORD length                                = FormatMessageW( FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, arrMessage, constant::buffer::kMax512, nullptr );
        string      message                               = length > 0 ? StringUtil::utf16ToUTF8( arrMessage ) : string( "unknown error" );
        while ( message.empty() == false && ( message.back() == '\n' || message.back() == '\r' || message.back() == ' ' ) )
        {
            message.pop_back();
        }
        utf8 arrCode[constant::buffer::kMax64];
        formatTruncated( arrCode, constant::buffer::kMax64, " (%#)", static_cast<uint32>( code ) );
        message.append( arrCode );
        return message;
    }
} // namespace sw
#endif
