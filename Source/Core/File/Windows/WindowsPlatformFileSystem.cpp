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
#include "Core/File/FileWriteTarget.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/Windows/ScopedWindowsHandle.h"
    #include "Core/Container/vector.h"
    #include "Core/File/PathText.h"
    #include "Core/File/PlatformFileSystem.h"
    #include "Core/File/PlatformFileUtil.h"
    #include "Core/Math/MathUtil.h"
    #include "Core/String/StringUtil.h"

    #include <fcntl.h>
    #include <io.h>
    #include <winternl.h>

// winternl.h 는 NtSetInformationFile 을 선언하지 않는다(ntifs.h 는 드라이버 헤더). ntdll.lib 가 잇는다(Core 의 CMake 링크 목록).
// 정보 종류는 ULONG 으로 받는다 — winternl.h 의 FILE_INFORMATION_CLASS 는 값 1 하나만 두어 10 · 65 를 담으면 열거형 범위 밖이다(같은 4 바이트 인자다).
// 출처: https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-ntsetinformationfile
extern "C" NTSTATUS NTAPI NtSetInformationFile( HANDLE fileHandle, PIO_STATUS_BLOCK pIoStatus, PVOID pInformation, ULONG length, ULONG informationClass );

namespace sw
{
    namespace
    {
        struct WindowsFileSystemInternal
        {
            static constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            /** @brief 복사가 한 번에 읽는 바이트 수입니다. */
            static constexpr DWORD kCopyChunkSize = constant::buffer::kMax64 * constant::memory::kBytesPerKilobyte;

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

            /** @brief 있는 파일 · 폴더를 엽니다(폴더도 열리게 `FILE_FLAG_BACKUP_SEMANTICS`). 실패면 빈 핸들입니다. */
            [[nodiscard]] static ScopedWindowsHandle openExisting( const wstring& wide, const DWORD access, const LinkHandling linkHandling )
            {
                const DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | ( linkHandling == LinkHandling::OpenLinkItself ? FILE_FLAG_OPEN_REPARSE_POINT : 0 );
                return ScopedWindowsHandle{ CreateFileW( wide.c_str(), access, kShareAll, nullptr, OPEN_EXISTING, flags, nullptr ) };
            }

            /**
             * @brief 경로 자체가 링크(심볼릭 링크 · 정션)인지입니다. 경로로 묻는 링크 판정은 이 함수 하나다(나열은 `WIN32_FIND_DATAW::dwReserved0` 를 `isLinkTag` 로 본다).
             * @details 재분석 지점 태그는 링크 자체를 연 핸들에서 읽는다. 따라간 핸들은 대상의 태그(보통 0)를 주므로 정션이 링크가 아닌 폴더로 보였고,
             *          `removeFolder` 가 정션을 따라가 대상 폴더 안을 지웠다.
             */
            static bool isLink( const wstring& wide )
            {
                const ScopedWindowsHandle handle = openExisting( wide, FILE_READ_ATTRIBUTES, LinkHandling::OpenLinkItself );
                return handle.isValid() && isLinkHandle( handle.get() );
            }

            /** @brief 링크 자체를 연 핸들 @p handle 이 링크(심볼릭 링크 · 정션)인지입니다. */
            static bool isLinkHandle( const HANDLE handle )
            {
                FILE_ATTRIBUTE_TAG_INFO tagInfo{};
                // 태그는 재분석 지점 속성이 있을 때만 뜻이 있다(FILE_ATTRIBUTE_TAG_INFO 문서)
                return GetFileInformationByHandleEx( handle, FileAttributeTagInfo, &tagInfo, sizeof( tagInfo ) ) != FALSE &&
                       ( tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) != 0 && isLinkTag( tagInfo.ReparseTag );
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

            static HANDLE toHandle( const int64 handle ) { return reinterpret_cast<HANDLE>( static_cast<intptr_t>( handle ) ); }

            /** @brief 연 핸들 @p handle 의 실제 자리입니다(확장 경로 접두는 `toUTF8` 이 뗀다 — `makeCanonical` 과 같은 꼴이라 둘을 견줄 수 있다). */
            static bool queryHandlePath( const HANDLE handle, string& outResult )
            {
                return queryPath( [handle]( wchar_t* pBuffer, const DWORD capacity )
                { return GetFinalPathNameByHandleW( handle, pBuffer, capacity, VOLUME_NAME_DOS ); }, outResult );
            }

            /** @brief 연 폴더 핸들을 그 실제 자리와 함께 @p outFolder 에 담습니다(소유가 `HeldFolder` 로 넘어가고 `closeHeldFolder` 가 닫는다). 자리를 읽지 못하면 닫고 false 입니다. */
            static bool holdFolder( ScopedWindowsHandle handle, HeldFolder& outFolder )
            {
                if ( handle.isValid() == false )
                    return false;
                string realPath;
                if ( queryHandlePath( handle.get(), realPath ) == false )
                    return false;
                outFolder._handle   = static_cast<int64>( reinterpret_cast<intptr_t>( handle.release() ) );
                outFolder._realPath = std::move( realPath );
                return true;
            }

            /** @brief 폴더 안 이름 하나(구분자 · `.` · `..` 없음)인지입니다. 연 폴더 밖을 가리키는 이름은 받지 않는다. */
            static bool isChildName( string_view name ) { return name.empty() == false && name != "." && name != ".." && name.find_first_of( "/\\" ) == string_view::npos; }

            /**
             * @brief 쥔 폴더 @p parent 를 뿌리로 그 안의 이름 @p name 을 엽니다(`NtCreateFile` 의 `RootDirectory`, POSIX `openat` 자리). 기본은 이름이 링크면 링크 자체를 연다.
             * @details 경로 글을 다시 풀지 않으므로 판정 뒤 조상 폴더를 링크 · 다른 폴더로 바꿔치기해도 쥔 폴더 밖에 만들거나 열지 않는다. `CreateFileW` 에는 뿌리 핸들이 없어
             *          그 아래 층을 쓴다(만든 뒤 자리를 보는 방식은 밖에 한 번 만든 다음에야 알아챈다). 실패하면 빈 핸들이고 까닭은 `GetLastError` 에 남긴다.
             *          출처: https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile ("If this value is non-NULL, the ObjectName member specifies a file name relative to this directory")
             *          `NtCreateFile` · `RtlNtStatusToDosError` 는 winternl.h 가 선언하고 ntdll.lib 로 잇는다(Core 의 CMake 링크 목록).
             * @param createMode `FILE_OPEN` · `FILE_CREATE` · `FILE_OPEN_IF`
             * @param kindFlags `FILE_DIRECTORY_FILE` · `FILE_NON_DIRECTORY_FILE`, 종류를 가리지 않으면 0
             */
            [[nodiscard]] static ScopedWindowsHandle openChild( const HeldFolder& parent, string_view name, const ACCESS_MASK access, const ULONG createMode, const ULONG kindFlags,
                                                                const LinkHandling linkHandling = LinkHandling::OpenLinkItself )
            {
                wstring    wideName    = isChildName( name ) ? StringUtil::utf8ToUTF16( string( name ).c_str() ) : wstring{};
                const bool bNameUsable = wideName.empty() == false && wideName.size() < constant::file::kMaxPathSize;
                if ( bNameUsable == false || parent._handle == HeldFolder::kClosedHandle )
                {
                    SetLastError( ERROR_INVALID_NAME );
                    return ScopedWindowsHandle{};
                }
                UNICODE_STRING objectName{};
                objectName.Buffer        = wideName.data();
                objectName.Length        = static_cast<USHORT>( wideName.size() * sizeof( wchar_t ) );
                objectName.MaximumLength = objectName.Length;
                OBJECT_ATTRIBUTES attributes{};
                InitializeObjectAttributes( &attributes, &objectName, OBJ_CASE_INSENSITIVE, toHandle( parent._handle ), nullptr );
                IO_STATUS_BLOCK ioStatus{};
                HANDLE          handle = nullptr;
                // 동기 IO 로 연다. `CreateFileW` 가 겹침 IO 없이 연 핸들과 같아 `_open_osfhandle` 스트림이 그대로 쓴다(FILE_SYNCHRONOUS_IO_NONALERT 는 SYNCHRONIZE 가 함께 있어야 한다).
                const ULONG    linkOption = linkHandling == LinkHandling::OpenLinkItself ? FILE_OPEN_REPARSE_POINT : 0;
                const NTSTATUS status     = NtCreateFile( &handle, access | SYNCHRONIZE, &attributes, &ioStatus, nullptr, FILE_ATTRIBUTE_NORMAL, kShareAll, createMode,
                                                          kindFlags | linkOption | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0 );
                if ( status < 0 )
                {
                    SetLastError( RtlNtStatusToDosError( status ) );
                    return ScopedWindowsHandle{};
                }
                return ScopedWindowsHandle{ handle };
            }

            /** @brief 핸들로 지웁니다. 링크 자체를 연 핸들이면 링크만 사라진다. 읽기 전용도 지운다. */
            static bool deleteByHandle( const HANDLE handle )
            {
                // POSIX 방식 지우기(Windows 10 1809+)는 남이 연 핸들이 있어도 이름을 바로 뗀다.
                FILE_DISPOSITION_INFO_EX deleteInfoEx{ FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE };
                if ( SetFileInformationByHandle( handle, FileDispositionInfoEx, &deleteInfoEx, sizeof( deleteInfoEx ) ) != FALSE )
                    return true;
                const DWORD exError = GetLastError();
                if ( exError == ERROR_DIR_NOT_EMPTY )
                    return false;
                // 옛 Windows · 모르는 파일 시스템: 읽기 전용 속성을 풀고 지우기 표시를 한다(마지막 핸들이 닫힐 때 지워진다).
                FILE_BASIC_INFO basic{};
                if ( GetFileInformationByHandleEx( handle, FileBasicInfo, &basic, sizeof( basic ) ) != FALSE && ( basic.FileAttributes & FILE_ATTRIBUTE_READONLY ) != 0 )
                {
                    basic.FileAttributes &= ~static_cast<DWORD>( FILE_ATTRIBUTE_READONLY );
                    if ( basic.FileAttributes == 0 )
                        basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
                    (void)SetFileInformationByHandle( handle, FileBasicInfo, &basic, sizeof( basic ) );
                }
                FILE_DISPOSITION_INFO deleteInfo{ TRUE };
                return SetFileInformationByHandle( handle, FileDispositionInfo, &deleteInfo, sizeof( deleteInfo ) ) != FALSE;
            }

            /** @brief 쓰기로 연 핸들을 `FILE*` 로 감쌉니다(닫기는 `fclose` 가 핸들까지 닫는다). 실패하면 핸들을 닫고 nullptr 입니다. */
            static FILE* toStream( ScopedWindowsHandle handle, const int32 openFlags, const utf8* pMode )
            {
                if ( handle.isValid() == false )
                    return nullptr;
                const int32 descriptor = _open_osfhandle( reinterpret_cast<intptr_t>( handle.get() ), openFlags | _O_BINARY );
                if ( descriptor < 0 )
                    return nullptr;
                (void)handle.release(); // 여기부터 CRT 서술자가 핸들의 주인이다(`_close` · `fclose` 가 닫는다)
                FILE* const pFile = _fdopen( descriptor, pMode );
                if ( pFile == nullptr )
                    (void)_close( descriptor );
                return pFile;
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
            outStatus._bLink                 = WindowsFileSystemInternal::isLink( wide );
            const ScopedWindowsHandle handle = WindowsFileSystemInternal::openExisting( wide, FILE_READ_ATTRIBUTES, WindowsFileSystemInternal::LinkHandling::FollowLink );
            if ( handle.isValid() == false )
                return false;
            BY_HANDLE_FILE_INFORMATION info{};
            if ( GetFileInformationByHandle( handle.get(), &info ) == FALSE )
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

    bool PlatformFileSystem::openHeldFolder( string_view path, HeldFolder& outFolder )
    {
        using Internal     = WindowsFileSystemInternal;
        const wstring wide = Internal::toWide( path );
        if ( wide.empty() )
            return false;
        ScopedWindowsHandle handle = Internal::openExisting( wide, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, Internal::LinkHandling::FollowLink );
        if ( handle.isValid() == false )
            return false;
        // `FILE_FLAG_BACKUP_SEMANTICS` 는 파일도 연다. 파일을 폴더로 쥐면 그 안 만들기가 엉뚱한 오류로 지므로 POSIX `O_DIRECTORY` 처럼 거절한다.
        FILE_ATTRIBUTE_TAG_INFO tagInfo{};
        if ( GetFileInformationByHandleEx( handle.get(), FileAttributeTagInfo, &tagInfo, sizeof( tagInfo ) ) == FALSE || ( tagInfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY ) == 0 )
        {
            handle.reset(); // 오류 코드를 적기 전에 닫는다(닫기가 마지막 오류를 덮지 않게)
            SetLastError( ERROR_DIRECTORY );
            return false;
        }
        return Internal::holdFolder( std::move( handle ), outFolder );
    }

    bool PlatformFileSystem::openHeldChildFolder( const HeldFolder& parent, string_view name, HeldFolder& outFolder )
    {
        using Internal             = WindowsFileSystemInternal;
        ScopedWindowsHandle handle = Internal::openChild( parent, name, FILE_TRAVERSE | FILE_READ_ATTRIBUTES, FILE_OPEN, FILE_DIRECTORY_FILE );
        if ( handle.isValid() == false )
            return false;
        if ( Internal::isLinkHandle( handle.get() ) ) // 폴더 링크는 따라 들어가지 않는다(POSIX `O_NOFOLLOW` 와 같다)
        {
            handle.reset();
            SetLastError( ERROR_DIRECTORY );
            return false;
        }
        return Internal::holdFolder( std::move( handle ), outFolder );
    }

    void PlatformFileSystem::closeHeldFolder( HeldFolder& folder )
    {
        // `HeldFolder` 는 크로스 플랫폼 형식이라 핸들을 정수 칸으로 든다. 닫을 때만 소유 형식에 넘긴다.
        if ( folder._handle != HeldFolder::kClosedHandle )
            ScopedWindowsHandle{ WindowsFileSystemInternal::toHandle( folder._handle ) };
        folder._handle = HeldFolder::kClosedHandle;
        folder._realPath.clear();
    }

    bool PlatformFileSystem::createChildFolder( const HeldFolder& parent, string_view name )
    {
        return WindowsFileSystemInternal::openChild( parent, name, FILE_READ_ATTRIBUTES, FILE_CREATE, FILE_DIRECTORY_FILE ).isValid();
    }

    FILE* PlatformFileSystem::createChildFile( const HeldFolder& parent, string_view name, uint32 /*posixMode*/ )
    {
        using Internal = WindowsFileSystemInternal;
        return Internal::toStream( Internal::openChild( parent, name, FILE_GENERIC_WRITE, FILE_CREATE, FILE_NON_DIRECTORY_FILE ), 0, "wb" );
    }

    FILE* PlatformFileSystem::openChildForAppend( const HeldFolder& parent, string_view name )
    {
        using Internal             = WindowsFileSystemInternal;
        ScopedWindowsHandle handle = Internal::openChild( parent, name, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE );
        if ( handle.isValid() && Internal::isLinkHandle( handle.get() ) )
        {
            handle.reset(); // 링크를 따라 덧붙이지 않는다(POSIX `O_NOFOLLOW` 와 같다)
            SetLastError( ERROR_CANT_ACCESS_FILE );
            return nullptr;
        }
        return Internal::toStream( std::move( handle ), _O_APPEND, "ab" );
    }

    bool PlatformFileSystem::renameChild( const HeldFolder& fromParent, string_view fromName, const HeldFolder& toParent, string_view toName, const bool bReplace )
    {
        using Internal = WindowsFileSystemInternal;
        if ( Internal::isChildName( toName ) == false || toParent._handle == HeldFolder::kClosedHandle )
            return false;
        // 원본은 링크 자체를 연다(`rename(2)` 처럼 링크를 옮긴다). 새 이름은 늘 대상 폴더 핸들 + 이름이다(FILE_RENAME_INFORMATION 문서의 상대 이름 꼴) — 대상 자리를 경로 글로 다시 풀지 않는다.
        // Win32 `SetFileInformationByHandle` 은 쓰지 않는다. 그 층은 뿌리 없는 이름을 "프로세스의 현재 폴더 기준 경로" 로 풀어(FILE_RENAME_INFO 문서), 같은 폴더 안 이름 바꾸기가
        // 파일을 현재 폴더로 옮겼다(리플렉션 파서가 생성 파일을 빌드 폴더에 흘렸다). 커널 호출은 뿌리 핸들 기준으로만 푼다.
        // 출처: https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information ("A relative file name. In this case, the RootDirectory member contains a handle to the target directory")
        //       https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info ("A path relative to the process's current directory")
        ScopedWindowsHandle source = Internal::openChild( fromParent, fromName, DELETE, FILE_OPEN, 0 );
        if ( source.isValid() == false )
            return false;
        const wstring wideName  = StringUtil::utf8ToUTF16( string( toName ).c_str() );
        const size_t  nameBytes = wideName.size() * sizeof( wchar_t );
        // FILE_RENAME_INFO 는 FILE_RENAME_INFORMATION 과 같은 배치다(공용체 ReplaceIfExists · Flags, 뿌리 핸들, 이름 길이, 이름).
        vector<uint8>     infoBytes( sizeof( FILE_RENAME_INFO ) + nameBytes, 0 );
        FILE_RENAME_INFO* pInfo = reinterpret_cast<FILE_RENAME_INFO*>( infoBytes.data() );
        pInfo->RootDirectory    = Internal::toHandle( toParent._handle );
        pInfo->FileNameLength   = static_cast<DWORD>( nameBytes );
        std::memcpy( pInfo->FileName, wideName.c_str(), nameBytes );
        // 정보 종류 번호(FileRenameInformation 10 · FileRenameInformationEx 65): https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_file_information_class
        constexpr ULONG kRenameInformation   = 10;
        constexpr ULONG kRenameInformationEx = 65;
        const ULONG     infoSize             = static_cast<ULONG>( infoBytes.size() );
        // POSIX 방식(Windows 10 1709+, NTFS)은 대상을 누가 열고 있어도 바꿔 끼운다. 모르는 파일 시스템(FAT · exFAT · 일부 네트워크 드라이브)은 옛 정보 형식으로 다시 한다.
        pInfo->Flags = ( bReplace ? FILE_RENAME_FLAG_REPLACE_IF_EXISTS : 0 ) | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        IO_STATUS_BLOCK ioStatus{};
        NTSTATUS        status = NtSetInformationFile( source.get(), &ioStatus, pInfo, infoSize, kRenameInformationEx );
        if ( status < 0 && RtlNtStatusToDosError( status ) != ERROR_ALREADY_EXISTS )
        {
            pInfo->Flags           = 0;
            pInfo->ReplaceIfExists = bReplace ? TRUE : FALSE;
            status                 = NtSetInformationFile( source.get(), &ioStatus, pInfo, infoSize, kRenameInformation );
        }
        source.reset(); // 오류 코드를 적기 전에 닫는다
        if ( status < 0 )
        {
            SetLastError( RtlNtStatusToDosError( status ) );
            return false;
        }
        return true;
    }

    bool PlatformFileSystem::removeChild( const HeldFolder& parent, string_view name )
    {
        using Internal = WindowsFileSystemInternal;
        // 링크 자체를 열어 그 핸들로 지운다 — 폴더 링크도 링크만 사라진다(가리키는 폴더는 건드리지 않는다).
        ScopedWindowsHandle handle = Internal::openChild( parent, name, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0 );
        if ( handle.isValid() == false )
            return false;
        const bool  bRemoved  = Internal::deleteByHandle( handle.get() );
        const DWORD lastError = GetLastError();
        handle.reset(); // 지우기 표시는 마지막 핸들이 닫힐 때 듣는다. 닫은 뒤에 오류 코드를 되돌린다
        SetLastError( lastError );
        return bRemoved;
    }

    bool PlatformFileSystem::queryChildStatus( const HeldFolder& parent, string_view name, FileStatus& outStatus )
    {
        using Internal             = WindowsFileSystemInternal;
        ScopedWindowsHandle handle = Internal::openChild( parent, name, FILE_READ_ATTRIBUTES, FILE_OPEN, 0 );
        if ( handle.isValid() == false )
            return false;
        outStatus        = FileStatus{};
        outStatus._bLink = Internal::isLinkHandle( handle.get() );
        if ( outStatus._bLink ) // 링크의 종류 · 크기는 가리키는 쪽의 것이다(경로 판 `queryStatus` 와 같다)
        {
            handle.reset(); // 링크 자체를 연 핸들을 먼저 닫고 따라간 쪽을 연다
            handle = Internal::openChild( parent, name, FILE_READ_ATTRIBUTES, FILE_OPEN, 0, Internal::LinkHandling::FollowLink );
            if ( handle.isValid() == false )
                return true; // 끊어진 링크도 항목이다
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if ( GetFileInformationByHandle( handle.get(), &info ) != FALSE )
        {
            outStatus._kind       = ( info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) != 0 ? FileKind::Folder : FileKind::File;
            outStatus._size       = ( static_cast<uint64>( info.nFileSizeHigh ) << 32 ) | info.nFileSizeLow;
            outStatus._writeTicks = Internal::toTicks( info.ftLastWriteTime );
            outStatus._bReadOnly  = ( info.dwFileAttributes & FILE_ATTRIBUTE_READONLY ) != 0;
        }
        return true;
    }

    bool PlatformFileSystem::forEachHeldChild( const HeldFolder& folder, const ChildVisitFn visit, void* pContext )
    {
        return folder._handle != HeldFolder::kClosedHandle && forEachChild( folder._realPath, visit, pContext ); // 나열은 이름만 쓴다 — 이름마다 연산은 `*Child*` 가 다시 연 폴더 기준으로 본다
    }

    bool PlatformFileSystem::flushHeldFolder( const HeldFolder& folder )
    {
        return folder._handle != HeldFolder::kClosedHandle; // NTFS 는 폴더 항목을 따로 내리지 않는다(`flushFolderToStorage` 와 같다)
    }

    bool PlatformFileSystem::copyFileToChild( string_view source, const HeldFolder& parent, string_view name )
    {
        using Internal           = WindowsFileSystemInternal;
        const wstring wideSource = Internal::toWide( source );
        if ( wideSource.empty() )
            return false;
        ScopedWindowsHandle sourceHandle{ CreateFileW( wideSource.c_str(), GENERIC_READ, Internal::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr ) };
        if ( sourceHandle.isValid() == false )
            return false;
        // 없던 이름으로만 쥔 폴더 기준으로 만든다(`FILE_CREATE`). `CopyFileW` 는 경로를 다시 풀어 판정 뒤 바꿔치기한 조상을 따라 밖에 먼저 써 버린다.
        ScopedWindowsHandle targetHandle = Internal::openChild( parent, name, FILE_GENERIC_WRITE | DELETE, FILE_CREATE, FILE_NON_DIRECTORY_FILE );
        if ( targetHandle.isValid() == false )
        {
            const DWORD openError = GetLastError();
            sourceHandle.reset();
            SetLastError( openError );
            return false;
        }
        bool          bOk = true;
        vector<uint8> chunk( Internal::kCopyChunkSize );
        for ( ;; )
        {
            DWORD readBytes = 0;
            bOk             = ReadFile( sourceHandle.get(), chunk.data(), Internal::kCopyChunkSize, &readBytes, nullptr ) != FALSE;
            if ( bOk == false || readBytes == 0 )
                break;
            DWORD writtenBytes = 0;
            bOk                = WriteFile( targetHandle.get(), chunk.data(), readBytes, &writtenBytes, nullptr ) != FALSE && writtenBytes == readBytes;
            if ( bOk == false )
                break;
        }
        // `CopyFileW` 처럼 쓰기 시각과 속성(읽기 전용 · 숨김)을 옮긴다. 시각 0 은 "바꾸지 않음" 이다.
        FILE_BASIC_INFO basic{};
        if ( bOk && GetFileInformationByHandleEx( sourceHandle.get(), FileBasicInfo, &basic, sizeof( basic ) ) != FALSE )
        {
            basic.CreationTime.QuadPart   = 0;
            basic.LastAccessTime.QuadPart = 0;
            basic.ChangeTime.QuadPart     = 0;
            basic.FileAttributes &= FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE;
            if ( basic.FileAttributes == 0 )
                basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
            (void)SetFileInformationByHandle( targetHandle.get(), FileBasicInfo, &basic, sizeof( basic ) );
        }
        const DWORD lastError = GetLastError();
        if ( bOk == false )
            (void)Internal::deleteByHandle( targetHandle.get() ); // 반쯤 쓴 사본을 남기지 않는다
        // 사본 → 원본 차례로 닫은 뒤 오류 코드를 되돌린다
        targetHandle.reset();
        sourceHandle.reset();
        SetLastError( lastError );
        return bOk;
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
        const ScopedWindowsHandle handle = WindowsFileSystemInternal::openExisting( wide, FILE_WRITE_ATTRIBUTES, WindowsFileSystemInternal::LinkHandling::FollowLink );
        if ( handle.isValid() == false )
            return false;
        const FILETIME fileTime = WindowsFileSystemInternal::fromTicks( ticks );
        return SetFileTime( handle.get(), nullptr, nullptr, &fileTime ) != FALSE;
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
        const ScopedWindowsHandle handle = WindowsFileSystemInternal::openExisting( wide, 0, WindowsFileSystemInternal::LinkHandling::FollowLink );
        // 확장 경로 접두는 toUTF8 이 뗀다
        return handle.isValid() && WindowsFileSystemInternal::queryHandlePath( handle.get(), outResult );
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
            const wchar_t* pName   = data.cFileName;
            const bool     bDot    = pName[0] == L'.' && pName[1] == L'\0';
            const bool     bDotDot = pName[0] == L'.' && pName[1] == L'.' && pName[2] == L'\0';
            if ( bDot || bDotDot )
                continue;
            const string name = StringUtil::utf16ToUTF8( pName );
            FileStatus   status{};
            status._kind       = ( data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) != 0 ? FileKind::Folder : FileKind::File;
            status._size       = ( static_cast<uint64>( data.nFileSizeHigh ) << 32 ) | data.nFileSizeLow;
            status._writeTicks = WindowsFileSystemInternal::toTicks( data.ftLastWriteTime );
            status._bReadOnly  = status._kind == FileKind::File && ( data.dwFileAttributes & FILE_ATTRIBUTE_READONLY ) != 0;
            status._bLink      = ( data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) != 0 && WindowsFileSystemInternal::isLinkTag( data.dwReserved0 );
            if ( status._bLink && status._kind == FileKind::File )
            {
                string linkPath{ folder }; // 나열이 준 크기 · 시각 · 속성은 링크 자체의 것이다 — 가리키는 파일에 묻는다
                linkPath.push_back( '/' );
                linkPath.append( name );
                FileStatus target{};
                if ( queryStatus( linkPath, target ) )
                {
                    status._size       = target._size;
                    status._writeTicks = target._writeTicks;
                    status._bReadOnly  = target._bReadOnly;
                }
            }
            if ( visit( pContext, name, status ) == false )
                break;
        } while ( FindNextFileW( find, &data ) != FALSE );

        FindClose( find );
        return true;
    }

    bool PlatformFileSystem::isLastErrorTransientLock()
    {
        const DWORD code = GetLastError();
        return code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED || code == ERROR_LOCK_VIOLATION;
    }

    string PlatformFileSystem::describeLastError()
    {
        const DWORD code                                  = GetLastError();
        wchar_t     arrMessage[constant::buffer::kMax512] = {};
        const DWORD length                                = FormatMessageW( FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, arrMessage, constant::buffer::kMax512, nullptr );
        string      message                               = length > 0 ? StringUtil::utf16ToUTF8( arrMessage ) : string( "unknown error" );
        while ( message.empty() == false )
        {
            const utf8 last           = message.back();
            const bool bTrailingSpace = last == '\n' || last == '\r' || last == ' ';
            if ( bTrailingSpace == false )
                break;
            message.pop_back();
        }
        utf8 arrCode[constant::buffer::kMax64];
        formatTruncated( arrCode, constant::buffer::kMax64, " (%#)", static_cast<uint32>( code ) );
        message.append( arrCode );
        return message;
    }
} // namespace sw
#endif
