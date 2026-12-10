#include "pch.h"

#include "Engine/UserSettings/HardwareDetectionResult.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/thread.h"
#include "Core/Math/MathUtil.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/UserSettings/ControlGroupMemoryLimit.h"

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
    #include <cerrno>
    #include <fcntl.h>
    #include <unistd.h>
#endif

namespace sw
{
    namespace
    {
        struct HardwareDetectionInternal
        {
#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
            /** @brief 커널 의사 파일 하나의 상한입니다. 컨트롤 그룹 · sysfs 값 파일은 수십 바이트이고, 넘으면 읽지 않는다. */
            static constexpr size_t kMaxKernelFileBytes = constant::memory::kBytesPerMegabyte;

            /**
             * @brief 커널 의사 파일(procfs · sysfs) 하나를 끝까지 읽습니다. 없거나 권한이 없으면 false 이고 로그를 남기지 않는다.
             * @details `FileUtil` 을 쓰지 않는 까닭: 크기를 stat 으로 재는 읽기는 procfs(0 으로 알린다)에서 빈 글, sysfs(4096 으로 알린다)에서 짧은 읽기 오류가 되고,
             *          끝까지 읽는 `readStreamTextFile` 은 없는 그룹 폴더 · SELinux 거절(Android)처럼 흔한 결과를 오류 로그로 남긴다.
             */
            static bool readKernelFile( string_view path, string& outText )
            {
                const string pathText( path );
                int32        file = ::open( pathText.c_str(), O_RDONLY | O_CLOEXEC );
                while ( file < 0 && errno == EINTR )
                {
                    file = ::open( pathText.c_str(), O_RDONLY | O_CLOEXEC );
                }
                if ( file < 0 )
                    return false;
                outText.clear();
                utf8 arrChunk[constant::buffer::kMax4096];
                bool bFailed = false;
                for ( ;; )
                {
                    const ssize_t readSize = ::read( file, arrChunk, sizeof( arrChunk ) );
                    if ( readSize < 0 && errno == EINTR )
                        continue;
                    bFailed = readSize < 0 || ( readSize > 0 && outText.size() + static_cast<size_t>( readSize ) > kMaxKernelFileBytes );
                    if ( readSize <= 0 || bFailed )
                        break;
                    outText.append( arrChunk, static_cast<size_t>( readSize ) );
                }
                ::close( file );
                return bFailed == false;
            }

            /** @brief 컨트롤 그룹 메모리 한도(도커 `--memory`)가 있으면 그것이 이 프로세스의 메모리다 — Windows 의 Job Object 한도와 같은 자리. */
            static void applyControlGroupLimit( HardwareDetectionResult& result )
            {
                string procSelfText;
                if ( readKernelFile( "/proc/self/cgroup", procSelfText ) == false )
                    return;
                const optional<uint64> limitBytes = ControlGroupMemoryLimit::findSmallestLimit( procSelfText, &readKernelFile );
                if ( limitBytes.has_value() == false )
                    return;
                // v1 의 "한도 없음" 은 아주 큰 수라 물리 메모리와 작은 쪽을 고른다
                const uint32 limitMb   = static_cast<uint32>( MathUtil::min( *limitBytes / constant::memory::kBytesPerMegabyte, static_cast<uint64>( std::numeric_limits<uint32>::max() ) ) );
                result._systemMemoryMb = result._systemMemoryMb == 0 ? limitMb : MathUtil::min( result._systemMemoryMb, limitMb );
            }
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_WEB )
            static void applyControlGroupLimit( HardwareDetectionResult& /*result*/ ) {} // 컨트롤 그룹이 없다(Windows 는 probe 가 Job Object 한도를 읽는다)
#else
    #error "Unsupported platform"
#endif

#if defined( SW_PLATFORM_WINDOWS )
            using PfnCreateDXGIFactory1 = HRESULT( WINAPI* )( REFIID, void** );

            /**
             * @brief 기본 어댑터(RHI 가 고르는 0 번)의 이름과 전용 메모리를 읽습니다. dxgi.dll 을 링크하지 않고 올려 쓴다 — Engine 은 DXGI 를 링크하지 않는다.
             * @details 이미 올라와 있어도 `DynamicLibrary::loadSystem` 으로 참조를 하나 가진다(프로세스 끝까지 둔다). `GetModuleHandleW` 로 빌리면 다른 코드가 내릴 때 함수 포인터가 허공을 가리킨다.
             */
            static void probeAdapter( HardwareDetectionResult& result )
            {
                const DynamicLibraryView dxgi = DynamicLibrary::loadSystem( "dxgi.dll" ).leakForProcessLifetime(); // 팩토리 함수 포인터가 기대므로 프로세스 끝까지 둔다
                if ( dxgi.isValid() == false )
                    return;
                const PfnCreateDXGIFactory1 pfnCreateFactory = reinterpret_cast<PfnCreateDXGIFactory1>( dxgi.findSymbol( "CreateDXGIFactory1" ) );
                if ( pfnCreateFactory == nullptr )
                    return;
                Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
                if ( FAILED( pfnCreateFactory( IID_PPV_ARGS( factory.GetAddressOf() ) ) ) )
                    return;
                Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
                if ( FAILED( factory->EnumAdapters1( 0, adapter.GetAddressOf() ) ) || adapter == nullptr )
                    return;
                DXGI_ADAPTER_DESC1 desc{};
                if ( FAILED( adapter->GetDesc1( &desc ) ) )
                    return;
                result._gpuName = StringUtil::utf16ToUTF8( desc.Description );
                if ( ( desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE ) == 0 )
                    result._gpuMemoryMb = static_cast<uint32>( desc.DedicatedVideoMemory / constant::memory::kBytesPerMegabyte );
            }
#elif defined( SW_PLATFORM_LINUX )
            /** @brief amdgpu 드라이버가 sysfs 에 내는 전용 비디오 메모리(바이트)를 읽습니다. 다른 드라이버는 아직 읽지 않는다(0). */
            static void probeAdapter( HardwareDetectionResult& result )
            {
                for ( int32 cardIndex = 0; cardIndex < 8; ++cardIndex )
                {
                    string text;
                    utf8   arrPath[constant::buffer::kMax128]{};
                    // 잘린 경로는 다른 파일이다
                    if ( formatInto( arrPath, constant::buffer::kMax128, "/sys/class/drm/card%#/device/mem_info_vram_total", cardIndex ).isTruncated() )
                        continue;
                    if ( readKernelFile( arrPath, text ) == false ) // 없는 카드는 오류가 아니라 건너뜀
                        continue;
                    int64 bytes{ 0 };
                    if ( StringUtil::parseInt64( StringUtil::trim( text ), bytes ) && bytes > 0 )
                    {
                        result._gpuMemoryMb = static_cast<uint32>( bytes / static_cast<int64>( constant::memory::kBytesPerMegabyte ) );
                        return;
                    }
                }
            }
#elif defined( SW_PLATFORM_POSIX )
            static void probeAdapter( HardwareDetectionResult& /*result*/ )
            {
            }
#else
    #error "Unsupported platform"
#endif
        };
    } // namespace

    HardwareDetectionResult HardwareDetectionResult::probe()
    {
        HardwareDetectionResult result;
        result._logicalCoreCount = thread::getUsableProcessorCount();

#if defined( SW_PLATFORM_WINDOWS )
        MEMORYSTATUSEX memoryStatus{};
        memoryStatus.dwLength = sizeof( memoryStatus );
        if ( GlobalMemoryStatusEx( &memoryStatus ) != FALSE )
            result._systemMemoryMb = static_cast<uint32>( memoryStatus.ullTotalPhys / constant::memory::kBytesPerMegabyte );
        // 메모리 상한이 걸린 Job Object 안이면(부하 검증의 하드웨어 흉내) 그 상한이 이 프로세스의 메모리다.
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobLimit{};
        const bool                           bJobLimited = QueryInformationJobObject( nullptr, JobObjectExtendedLimitInformation, &jobLimit, sizeof( jobLimit ), nullptr ) != FALSE &&
                                 ( jobLimit.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY ) != 0;
        if ( bJobLimited )
            result._systemMemoryMb = MathUtil::min( result._systemMemoryMb, static_cast<uint32>( jobLimit.ProcessMemoryLimit / constant::memory::kBytesPerMegabyte ) );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        // Android 는 bionic 의 sysconf, 웹은 Emscripten 이 힙 상한을 물리 메모리로 답한다(기억).
        const int64 pageCount = static_cast<int64>( sysconf( _SC_PHYS_PAGES ) );
        const int64 pageSize  = static_cast<int64>( sysconf( _SC_PAGE_SIZE ) );
        if ( pageCount > 0 && pageSize > 0 )
            result._systemMemoryMb = static_cast<uint32>( ( pageCount / 1024 ) * pageSize / 1024 );
#else
    #error "Unsupported platform"
#endif
        HardwareDetectionInternal::applyControlGroupLimit( result );
        HardwareDetectionInternal::probeAdapter( result );
        result._platformName    = build::kPlatformName;
        result._rhiCapabilities = RHIAvailability::query( RHIAvailability::getPlatformDefaultBackend() );
        return result;
    }
} // namespace sw
