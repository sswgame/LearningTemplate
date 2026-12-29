#include "pch.h"

#include "Core/Module/DynamicLibrary.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Module/HostEntry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#if defined( SW_PLATFORM_LINUX )
    #include <link.h>
#endif

namespace sw
{
    namespace
    {
        struct DynamicLibraryInternal
        {
#if SW_WITH_DYNAMIC_MODULES
            /** @brief 라이브러리 @p pHandle 이 import 하는 라이브러리 중 지금 로드된 것을 프로세스 끝까지 언로드되지 않게 고정합니다. 아직 로드되지 않은 것은 로드하지 않는다. */
            static void pinDependencies( [[maybe_unused]] void* pHandle )
            {
    #if defined( SW_PLATFORM_WINDOWS )
                // Windows 의 모듈 핸들은 라이브러리의 기준 주소다.
                const uint8*            pBase = static_cast<const uint8*>( pHandle );
                const IMAGE_NT_HEADERS* pNt   = static_cast<const IMAGE_NT_HEADERS*>( DynamicLibrary::findImageNtHeaders( pHandle ) );
                if ( pNt == nullptr )
                    return;

                const IMAGE_DATA_DIRECTORY& importDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
                if ( importDir.VirtualAddress != 0 )
                {
                    for ( const IMAGE_IMPORT_DESCRIPTOR* pDesc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>( pBase + importDir.VirtualAddress ); pDesc->Name != 0; ++pDesc )
                    {
                        (void)DynamicLibraryView::findLoadedAndPin( reinterpret_cast<const utf8*>( pBase + pDesc->Name ) );
                    }
                }
    #elif defined( SW_PLATFORM_LINUX )
                struct link_map* pLinkMap            = nullptr;
                const bool       bLinkMapUnavailable = dlinfo( pHandle, RTLD_DI_LINKMAP, &pLinkMap ) != 0 || pLinkMap == nullptr || pLinkMap->l_ld == nullptr;
                if ( bLinkMapUnavailable )
                    return;

                uintptr_t stringTable{ 0 };
                for ( const ElfW( Dyn )* pEntry = pLinkMap->l_ld; pEntry->d_tag != DT_NULL; ++pEntry )
                {
                    if ( pEntry->d_tag == DT_STRTAB )
                        stringTable = static_cast<uintptr_t>( pEntry->d_un.d_ptr );
                }
                if ( stringTable == 0 )
                    return;
                // glibc 는 동적 섹션의 주소 필드를 적재 주소로 고쳐 두지만, 동적 섹션이 읽기 전용이면 파일 기준 값 그대로다.
                if ( stringTable < static_cast<uintptr_t>( pLinkMap->l_addr ) )
                    stringTable += static_cast<uintptr_t>( pLinkMap->l_addr );

                for ( const ElfW( Dyn )* pEntry = pLinkMap->l_ld; pEntry->d_tag != DT_NULL; ++pEntry )
                {
                    if ( pEntry->d_tag != DT_NEEDED )
                        continue;
                    // SONAME 으로 맞춘다.
                    (void)DynamicLibraryView::findLoadedAndPin( reinterpret_cast<const utf8*>( stringTable + static_cast<uintptr_t>( pEntry->d_un.d_val ) ) );
                }
    #elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
                    // 배포 모듈은 정적으로 묶인다. 고정할 의존 라이브러리가 없다(bionic 에는 dlinfo 도 없다).
    #else
        #error "Unsupported platform"
    #endif
            }
#endif // SW_WITH_DYNAMIC_MODULES

            // ------------------------------------------------------------------------------
            // 이름 · 위치 규칙. 게임과 에디터 모듈(`GameHostLoop`), RHI 백엔드 모듈(`RHIBackendRegistrySubsystem`), 핫 리로드(`ModuleHotReloadManager`), DXC 로더가 모두 이 규칙으로 경로를 찾는다.
            // 라이브러리의 코드를 가리키는 등록은 여기서 주소로 훑어 떼지 않는다 — 등록은 구독(`Subscription`)이나 모듈 등록자(`ModuleObjectAutoRegister`)가 소유한다.
            // ------------------------------------------------------------------------------
            /** @brief 플랫폼의 공유 라이브러리 접두어(예: lib)를 반환합니다. */
            static string_view getSharedLibraryPrefix()
            {
#if defined( SW_PLATFORM_WINDOWS )
                return "";
#elif defined( SW_PLATFORM_POSIX )
                return "lib";
#else
    #error "Unsupported platform"
#endif
            }

            /** @brief 플랫폼의 공유 라이브러리 확장자(예: .dll)를 반환합니다. */
            static string_view getSharedLibraryExtension()
            {
#if defined( SW_PLATFORM_WINDOWS )
                return ".dll";
#elif defined( SW_PLATFORM_POSIX )
                return ".so";
#else
    #error "Unsupported platform"
#endif
            }
        };
    } // namespace

    void* DynamicLibraryView::findSymbol( string_view symbolName ) const
    {
        if ( _pOSHandle == nullptr || symbolName.empty() )
            return nullptr;
        const string symbolNameNt( symbolName );
#if defined( SW_PLATFORM_WINDOWS )
        return reinterpret_cast<void*>( GetProcAddress( static_cast<HMODULE>( _pOSHandle ), symbolNameNt.c_str() ) );
#elif defined( SW_PLATFORM_POSIX )
        return dlsym( _pOSHandle, symbolNameNt.c_str() );
#else
    #error "Unsupported platform"
#endif
    }

    DynamicLibraryView DynamicLibraryView::findLoadedAndPin( string_view libraryName )
    {
        if ( libraryName.empty() )
            return {};
        const string name{ libraryName };
#if defined( SW_PLATFORM_WINDOWS )
        HMODULE hModule = nullptr;
        if ( GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_PIN, StringUtil::utf8ToUTF16( name.c_str() ).c_str(), &hModule ) == FALSE )
            return {};
        return DynamicLibraryView{ hModule };
#elif defined( SW_PLATFORM_POSIX )
        return DynamicLibraryView{ dlopen( name.c_str(), RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE ) }; // 고정한 참조는 놓지 않는다
#else
    #error "Unsupported platform"
#endif
    }

    DynamicLibrary DynamicLibrary::loadAt( const AbsolutePath& libraryPath )
    {
#if defined( SW_PLATFORM_WINDOWS )
        // `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` 은 경로의 폴더를 `\` 로 자른다 - `/` 경로면 그 폴더를 못 찾아 의존 DLL 이 ERROR_MOD_NOT_FOUND(126) 가 된다.
        // 경로는 UTF-8 이라 W 판에 넘긴다(A 판은 ANSI 코드 페이지로 읽어 한글 경로가 깨진다).
        // 기본 폴더(`LOAD_LIBRARY_SEARCH_DEFAULT_DIRS`)의 사용자 폴더 `Bin/ThirdParty` · `Bin/Modules` 는 실행 파일(부트스트랩)이 엔진을 올리기 전에 등록했다(cmake/Templates/WindowsHostBootstrap.cpp.in).
        const wstring widePath = StringUtil::utf8ToUTF16( PathUtil::toNativeSeparators( libraryPath.str() ).c_str() );
        const HMODULE hModule  = LoadLibraryExW( widePath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS );
        if ( hModule == nullptr )
            SW_LOG_WARNING_ID( "DynamicLibrary.LoadLibraryFailedWin32Error", "LoadLibrary failed for %# (Win32 error %#)", libraryPath.c_str(), static_cast<uint32>( GetLastError() ) ); // 126 의존 DLL 없음, 1114 DllMain 실패 등
        return DynamicLibrary{ hModule };
#elif defined( SW_PLATFORM_POSIX )
        void* const pHandle = dlopen( libraryPath.c_str(), RTLD_NOW | RTLD_LOCAL );
        if ( pHandle == nullptr )
        {
            const utf8* pReason = dlerror(); // 실패 이유는 이것 하나뿐이다
            SW_LOG_WARNING_ID( "DynamicLibrary.DlopenFailed", "dlopen failed for %#: %#", libraryPath.c_str(), ( pReason != nullptr ) ? pReason : "(no reason)" );
        }
        return DynamicLibrary{ pHandle };
#else
    #error "Unsupported platform"
#endif
    }

    DynamicLibrary DynamicLibrary::loadSystem( string_view libraryName )
    {
        if ( libraryName.empty() )
            return {};
        const string name{ libraryName };
#if defined( SW_PLATFORM_WINDOWS )
        return DynamicLibrary{ LoadLibraryExW( StringUtil::utf8ToUTF16( name.c_str() ).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32 ) };
#elif defined( SW_PLATFORM_POSIX )
        return DynamicLibrary{ dlopen( name.c_str(), RTLD_NOW | RTLD_LOCAL ) };
#else
    #error "Unsupported platform"
#endif
    }

    void DynamicLibrary::reset() noexcept
    {
        if ( _pOSHandle == nullptr )
            return;
#if defined( SW_PLATFORM_WINDOWS )
        FreeLibrary( static_cast<HMODULE>( _pOSHandle ) );
#elif defined( SW_PLATFORM_POSIX )
        dlclose( _pOSHandle );
#else
    #error "Unsupported platform"
#endif
        _pOSHandle = nullptr;
    }

    string DynamicLibrary::formatSharedLibraryName( string_view baseName )
    {
        StringBuilder<constant::buffer::kMax128> sb;
        sb.append( DynamicLibraryInternal::getSharedLibraryPrefix() ).append( baseName ).append( DynamicLibraryInternal::getSharedLibraryExtension() );
        return sb.toString();
    }

    AbsolutePath DynamicLibrary::getModuleFolder()
    {
        return ProcessRoots::get()._binary.join( kModuleFolder );
    }

    AbsolutePath DynamicLibrary::findModuleLibraryPath( string_view baseName )
    {
        const string         fileName     = formatSharedLibraryName( baseName );
        const AbsolutePath   moduleFolder = getModuleFolder();
        vector<AbsolutePath> listGroupFolder;
        (void)FileUtil::collectFolders( moduleFolder, listGroupFolder, ScanDepth::TopOnly ); // 폴더가 없으면 빈 목록이고, 아래 경로로 "없다"를 알린다
        for ( const AbsolutePath& groupFolder : listGroupFolder )
        {
            AbsolutePath found = groupFolder.join( fileName );
            if ( FileUtil::exists( found ) )
                return found;
        }
        return moduleFolder.join( fileName );
    }

    AbsolutePath DynamicLibrary::getThirdPartyFolder()
    {
        return ProcessRoots::get()._binary.join( kThirdPartyFolder );
    }

    AbsolutePath DynamicLibrary::findThirdPartyLibraryPath( string_view baseName )
    {
        return getThirdPartyFolder().join( formatSharedLibraryName( baseName ) );
    }

    bool DynamicLibrary::pinLibraryContaining( const void* pAddress )
    {
        if ( pAddress == nullptr )
            return false;
#if defined( SW_PLATFORM_WINDOWS )
        HMODULE hModule = nullptr;
        return GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, static_cast<LPCWSTR>( pAddress ), &hModule ) != FALSE;
#elif defined( SW_PLATFORM_POSIX )
        Dl_info info{};
        if ( dladdr( pAddress, &info ) == 0 || info.dli_fname == nullptr )
            return false;
        return dlopen( info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE ) != nullptr; // 고정한 참조는 놓지 않는다
#else
    #error "Unsupported platform"
#endif
    }

    string DynamicLibrary::findImageNameContaining( const void* pAddress )
    {
        string path;
#if defined( SW_PLATFORM_WINDOWS )
        const HMODULE hModule = static_cast<HMODULE>( findLibraryBaseContaining( pAddress ) );
        if ( hModule == nullptr )
            return {};
        wstring modulePath;
        if ( PlatformFileUtil::tryGetModuleFilePath( hModule, modulePath ) == false )
            return {};
        path = StringUtil::utf16ToUTF8( modulePath.c_str() );
#elif defined( SW_PLATFORM_POSIX )
        Dl_info info{};
        if ( dladdr( pAddress, &info ) == 0 || info.dli_fname == nullptr )
            return {};
        path = info.dli_fname;
#else
    #error "Unsupported platform"
#endif
        string            stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( path ) ) };
        const string_view prefix = DynamicLibraryInternal::getSharedLibraryPrefix();
        if ( prefix.empty() == false && StringUtil::startsWith( stem, prefix ) )
            stem.erase( 0, prefix.size() );
        return stem;
    }

    void* DynamicLibrary::findLibraryBaseContaining( const void* pAddress )
    {
        if ( pAddress == nullptr )
            return nullptr;
#if defined( SW_PLATFORM_WINDOWS )
        // 참조 수를 늘리지 않는다(찾기만 한다, 고정은 pinLibraryContaining). Windows 의 모듈 핸들은 이미지의 기준 주소다.
        HMODULE hModule = nullptr;
        if ( GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>( pAddress ), &hModule ) == FALSE )
            return nullptr;
        return hModule;
#elif defined( SW_PLATFORM_POSIX )
        Dl_info info{};
        if ( dladdr( pAddress, &info ) == 0 )
            return nullptr;
        return info.dli_fbase;
#else
    #error "Unsupported platform"
#endif
    }

    // 배포 실행 파일도 제 빌드 ID 를 읽는다(`ModuleBuildID`) — 아래 둘은 동적 모듈 블록 밖에 둔다.
    void* DynamicLibrary::findHostCodeImageBase()
    {
#if defined( SW_PLATFORM_WINDOWS )
        const HMODULE hExecutable = GetModuleHandleW( nullptr );
        void* const   pExport     = DynamicLibraryView{ hExecutable }.findSymbol( HostEntry::kCodeImageSymbolName );
        if ( pExport == nullptr )
            return hExecutable;                   // 부트스트랩이 아닌 실행 파일은 자신이 코드다
        return *static_cast<HMODULE*>( pExport ); // 데이터 내보내기는 변수의 주소다. 부트스트랩이 이미지를 올리기 전이면 nullptr
#elif defined( SW_PLATFORM_POSIX )
        return nullptr;
#else
    #error "Unsupported platform"
#endif
    }

    const void* DynamicLibrary::findImageNtHeaders( [[maybe_unused]] const void* pBase )
    {
#if defined( SW_PLATFORM_WINDOWS )
        if ( pBase == nullptr )
            return nullptr;
        const uint8*            pBytes = static_cast<const uint8*>( pBase );
        const IMAGE_DOS_HEADER* pDos   = reinterpret_cast<const IMAGE_DOS_HEADER*>( pBytes );
        if ( pDos->e_magic != IMAGE_DOS_SIGNATURE )
            return nullptr;
        const IMAGE_NT_HEADERS* pNt = reinterpret_cast<const IMAGE_NT_HEADERS*>( pBytes + pDos->e_lfanew );
        return ( pNt->Signature == IMAGE_NT_SIGNATURE ) ? pNt : nullptr;
#elif defined( SW_PLATFORM_POSIX )
        return nullptr;
#else
    #error "Unsupported platform"
#endif
    }

#if SW_WITH_DYNAMIC_MODULES
    bool DynamicLibrary::unloadModule()
    {
        if ( _pOSHandle == nullptr )
            return false;
        // 이 라이브러리가 끌어온 의존 라이브러리가 함께 언로드되지 않게 한다. 그 라이브러리를 가리키는 등록은 여기서 뗄 수 없다.
        DynamicLibraryInternal::pinDependencies( _pOSHandle );
        reset();
        return true;
    }
#endif // SW_WITH_DYNAMIC_MODULES
} // namespace sw
