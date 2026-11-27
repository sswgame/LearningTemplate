#include "pch.h"

#include "Core/Module/ModuleLibraryUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/PlatformOSHeaders.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    string_view ModuleLibraryUtil::getSharedLibraryPrefix()
    {
#if defined( SW_PLATFORM_WINDOWS )
        return "";
#elif defined( SW_PLATFORM_POSIX )
        return "lib";
#else
    #error "Unsupported platform"
#endif
    }

    string_view ModuleLibraryUtil::getSharedLibraryExtension()
    {
#if defined( SW_PLATFORM_WINDOWS )
        return ".dll";
#elif defined( SW_PLATFORM_POSIX )
        return ".so";
#else
    #error "Unsupported platform"
#endif
    }

    string ModuleLibraryUtil::formatSharedLibraryName( string_view baseName )
    {
        StringBuilder<constant::buffer::kMax128> sb;
        sb.append( getSharedLibraryPrefix() ).append( baseName ).append( getSharedLibraryExtension() );
        return string( sb.view() );
    }

    AbsolutePath ModuleLibraryUtil::getModuleDirectory()
    {
        return ProcessRoots::get()._binary.join( kModuleFolder );
    }

    AbsolutePath ModuleLibraryUtil::findModuleLibraryPath( string_view baseName )
    {
        const string fileName   = formatSharedLibraryName( baseName );
        AbsolutePath modulePath = getModuleDirectory().join( fileName );
        if ( FileUtil::exists( modulePath ) == false )
        {
            const AbsolutePath binaryPath = ProcessRoots::get()._binary.join( fileName );
            if ( FileUtil::exists( binaryPath ) )
                modulePath = binaryPath;
        }
        return modulePath;
    }

    bool ModuleLibraryUtil::pinLibraryContaining( const void* pAddress )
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

    string ModuleLibraryUtil::findImageNameContaining( const void* pAddress )
    {
        string path;
#if defined( SW_PLATFORM_WINDOWS )
        HMODULE hModule = nullptr;
        if ( GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>( pAddress ), &hModule ) == FALSE )
            return {};
        utf16       arrPath[constant::buffer::kMax1024]{};
        const DWORD length = GetModuleFileNameW( hModule, arrPath, static_cast<DWORD>( std::size( arrPath ) ) );
        if ( length == 0 || length >= std::size( arrPath ) )
            return {};
        path = StringUtil::utf16ToUTF8( arrPath );
#elif defined( SW_PLATFORM_POSIX )
        Dl_info info{};
        if ( dladdr( pAddress, &info ) == 0 || info.dli_fname == nullptr )
            return {};
        path = info.dli_fname;
#else
    #error "Unsupported platform"
#endif
        string            stem   = PathText::removeExtension( PathText::getFileNamePart( path ) );
        const string_view prefix = getSharedLibraryPrefix();
        if ( prefix.empty() == false && StringUtil::startsWith( stem, prefix ) )
            stem.erase( 0, prefix.size() );
        return stem;
    }

    // 배포 실행 파일도 제 빌드 ID 를 읽는다(`ModuleBuildID`) — 동적 모듈 블록 밖에 둔다.
    const void* ModuleLibraryUtil::findImageNtHeaders( const void* pBase )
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
        (void)pBase;
        return nullptr;
#else
    #error "Unsupported platform"
#endif
    }
} // namespace sw
