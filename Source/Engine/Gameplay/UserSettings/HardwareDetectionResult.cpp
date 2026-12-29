#include "pch.h"

#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Math/MathUtil.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"

namespace sw
{
    namespace
    {
        struct HardwareDetectionResultInternal
        {
#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
            static constexpr int32 kKilobyteDivisor = 1024; ///< 쪽 수 × 쪽 크기를 MB 로 바꾼다(곱이 넘치지 않게 두 번 나눈다)
#endif

            /** @brief OS 가 건 메모리 한도(컨트롤 그룹 · Job Object, 도커 `--memory` · 부하 검증의 하드웨어 흉내) @p limitBytes 가 있으면 그것이 이 프로세스의 메모리다. */
            static void applyMemoryLimit( HardwareDetectionResult& result, const optional<uint64>& limitBytes )
            {
                if ( limitBytes.has_value() == false )
                    return;
                // v1 의 "한도 없음" 은 아주 큰 수라 물리 메모리와 작은 쪽을 고른다
                const uint32 limitMb   = static_cast<uint32>( MathUtil::min( *limitBytes / constant::memory::kBytesPerMegabyte, static_cast<uint64>( std::numeric_limits<uint32>::max() ) ) );
                result._systemMemoryMb = result._systemMemoryMb == 0 ? limitMb : MathUtil::min( result._systemMemoryMb, limitMb );
            }

#if defined( SW_PLATFORM_WINDOWS )
            using PfnCreateDXGIFactory1 = HRESULT( WINAPI* )( REFIID, void** );

            /**
             * @brief 기본 어댑터(RHI 가 고르는 0 번)의 이름과 전용 메모리를 읽습니다. dxgi.dll 을 링크하지 않고 올려 쓴다 — Engine 은 DXGI 를 링크하지 않는다.
             * @details 이미 올라와 있어도 `DynamicLibrary::loadSystem` 으로 참조를 하나 가진다(프로세스 끝까지 둔다). `GetModuleHandleW` 로 빌리면 다른 코드가 내릴 때 함수 포인터가 허공을 가리킨다.
             */
            static void detectAdapter( HardwareDetectionResult& result )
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
            static void detectAdapter( HardwareDetectionResult& result )
            {
                for ( int32 cardIndex = 0; cardIndex < 8; ++cardIndex )
                {
                    string text;
                    utf8   arrPath[constant::buffer::kMax128]{};
                    // 잘린 경로는 다른 파일이다
                    if ( formatstring( arrPath, constant::buffer::kMax128, "/sys/class/drm/card%#/device/mem_info_vram_total", cardIndex ).isTruncated() )
                        continue;
                    if ( Process::readKernelFile( arrPath, text ) != ReadResult::Read ) // 없는 카드는 오류가 아니라 건너뜀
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
            static void detectAdapter( HardwareDetectionResult& /*result*/ )
            {
            }
#else
    #error "Unsupported platform"
#endif
        };
    } // namespace

    HardwareDetectionResult HardwareDetectionResult::detect()
    {
        HardwareDetectionResult result;
        result._logicalCoreCount = Process::getUsableProcessorCount();

#if defined( SW_PLATFORM_WINDOWS )
        MEMORYSTATUSEX memoryStatus{};
        memoryStatus.dwLength = sizeof( memoryStatus );
        if ( GlobalMemoryStatusEx( &memoryStatus ) != FALSE )
            result._systemMemoryMb = static_cast<uint32>( memoryStatus.ullTotalPhys / constant::memory::kBytesPerMegabyte );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        // Android 는 bionic 의 sysconf, 웹은 Emscripten 이 힙 상한을 물리 메모리로 답한다(기억).
        const int64 pageCount = static_cast<int64>( sysconf( _SC_PHYS_PAGES ) );
        const int64 pageSize  = static_cast<int64>( sysconf( _SC_PAGE_SIZE ) );
        if ( pageCount > 0 && pageSize > 0 )
            result._systemMemoryMb = static_cast<uint32>( ( pageCount / HardwareDetectionResultInternal::kKilobyteDivisor ) * pageSize / HardwareDetectionResultInternal::kKilobyteDivisor );
#else
    #error "Unsupported platform"
#endif
        HardwareDetectionResultInternal::applyMemoryLimit( result, Process::readMemoryLimit() );
        HardwareDetectionResultInternal::detectAdapter( result );
        result._platformName    = build::kPlatformName;
        result._rhiCapabilities = RHIAvailability::getStaticCapabilities( RHIAvailability::getPlatformDefaultBackend() );
        return result;
    }
} // namespace sw
