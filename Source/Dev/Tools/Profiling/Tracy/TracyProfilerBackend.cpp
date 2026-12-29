/**
 * @file TracyProfilerBackend.cpp
 * @brief Tracy C API 호출부입니다. 저장소에서 Tracy 헤더를 include 하는 유일한 파일입니다.
 * @details Tracy 를 링크하지 않은 빌드(`SW_PROFILER_TRACY` 없음 — Shipping · `SW_ENABLE_TRACY=OFF`)에서는 몸통이 모두 빈 함수입니다.
 *          C API 만 씁니다 — 함수 표(`TracyProfilerBackendInternal::TracyClientAPI`)로 부르므로 Windows 는 켤 때 TracyClient.dll 을 올립니다.
 */
#include "pch.h"

#include "Dev/Tools/Profiling/Tracy/TracyProfilerBackend.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

#if defined( SW_PROFILER_TRACY )
    #include "Core/Base/PlatformOSHeaders.h"

    #include <tracy/TracyC.h>

    // 엔진이 부르는 Tracy C API 함수 목록입니다(함수 표의 칸 · 심볼 찾기 · 주소 잇기 · 전부 찼는지 검사가 이 한 목록을 펼친다).
    #define SW_TRACY_CLIENT_FUNCTION_LIST( X )                    \
        X( _pfnConnected, ___tracy_connected )                    \
        X( _pfnZoneBegin, ___tracy_emit_zone_begin )              \
        X( _pfnZoneEnd, ___tracy_emit_zone_end )                  \
        X( _pfnFrameMark, ___tracy_emit_frame_mark )              \
        X( _pfnPlot, ___tracy_emit_plot )                         \
        X( _pfnMemoryAllocate, ___tracy_emit_memory_alloc_named ) \
        X( _pfnMemoryFree, ___tracy_emit_memory_free_named )      \
        X( _pfnGPUNewContext, ___tracy_emit_gpu_new_context )     \
        X( _pfnGPUContextName, ___tracy_emit_gpu_context_name )   \
        X( _pfnGPUTimeSync, ___tracy_emit_gpu_time_sync )         \
        X( _pfnGPUZoneBegin, ___tracy_emit_gpu_zone_begin )       \
        X( _pfnGPUTime, ___tracy_emit_gpu_time )                  \
        X( _pfnGPUZoneEnd, ___tracy_emit_gpu_zone_end )
#endif

namespace sw
{
    namespace
    {
        struct TracyProfilerBackendInternal
        {
            /** @brief Tracy 기본 데이터 포트입니다(클라이언트 · 뷰어 공통). */
            static constexpr uint16 kDefaultDataPort = 8086;
#if defined( SW_PROFILER_TRACY )
            // 지점 구조체를 Tracy 의 소스 위치 구조체로 그대로 넘긴다 — 배치가 같아야 한다.
            static_assert( sizeof( ProfileZoneSite ) == sizeof( ___tracy_source_location_data ), "ProfileZoneSite must mirror Tracy's source location" );
            static_assert( offsetof( ProfileZoneSite, _pName ) == offsetof( ___tracy_source_location_data, name ), "name offset" );
            static_assert( offsetof( ProfileZoneSite, _pFunction ) == offsetof( ___tracy_source_location_data, function ), "function offset" );
            static_assert( offsetof( ProfileZoneSite, _pFile ) == offsetof( ___tracy_source_location_data, file ), "file offset" );
            static_assert( offsetof( ProfileZoneSite, _line ) == offsetof( ___tracy_source_location_data, line ), "line offset" );
            static_assert( offsetof( ProfileZoneSite, _color ) == offsetof( ___tracy_source_location_data, color ), "color offset" );

            /** @brief Tracy 의 GPU 컨텍스트 종류 번호입니다(서버 `GpuContextType` — OpenGl 1 · Vulkan 2 · Direct3D12 4 · Direct3D11 5 · Custom 7, 기억). WebGPU 는 Tracy 에 종류가 없어 Custom 이다. */
            static uint8 toTracyGPUType( RHIBackend api )
            {
                switch ( api )
                {
                    case RHIBackend::OpenGL:
                        return 1;
                    case RHIBackend::Vulkan:
                        return 2;
                    case RHIBackend::DirectX12:
                        return 4;
                    case RHIBackend::DirectX11:
                        return 5;
                    case RHIBackend::WebGPU:
                        return 7;
                    case RHIBackend::Count:
                        break;
                }
                return 1;
            }

            /** @brief Tracy 의 구간 문맥(번호 · 활성)을 토큰 하나로 묶습니다. */
            static uint64 packZone( const TracyCZoneCtx& zone )
            {
                return ( static_cast<uint64>( static_cast<uint32>( zone.active ) ) << 32 ) | static_cast<uint64>( zone.id );
            }

            /** @brief `packZone` 의 반대입니다. */
            static TracyCZoneCtx unpackZone( uint64 token )
            {
                TracyCZoneCtx zone{};
                zone.id     = static_cast<uint32_t>( token & 0xFFFFFFFFull );
                zone.active = static_cast<int32_t>( token >> 32 );
                return zone;
            }
#endif

#if defined( SW_PROFILER_TRACY )
            /**
             * @brief Tracy C API 함수 표입니다. 리눅스는 링크한 함수의 주소를, Windows 는 `-gv_tracy` 로 켤 때 TracyClient.dll 을 올려 찾은 주소를 담습니다.
             * @details Windows 는 import 라이브러리를 링크하지 않는다 — 일반 import 면 DLL 이 올라오는 순간(프로세스 시작) Tracy 수집 스레드 · 리슨 소켓이
             *          서고, 지연 로드(/DELAYLOAD)는 lld 썽크가 첫 호출의 float 인자(`___tracy_emit_plot` 의 값)를 망가뜨려 쓰지 않는다.
             */
            struct TracyClientAPI
            {
                bool _bLoaded{ SW_FALSE }; ///< 모든 칸이 찼다
    #define SW_TRACY_API_FIELD( Field, Symbol ) decltype( &( Symbol ) ) Field{ nullptr };
                SW_TRACY_CLIENT_FUNCTION_LIST( SW_TRACY_API_FIELD )
    #undef SW_TRACY_API_FIELD

                /** @brief 모든 칸이 찼는지 봅니다. */
                bool hasEveryFunction() const
                {
                    bool bAll = true;
    #define SW_TRACY_API_CHECK( Field, Symbol ) bAll = bAll && ( Field ) != nullptr;
                    SW_TRACY_CLIENT_FUNCTION_LIST( SW_TRACY_API_CHECK )
    #undef SW_TRACY_API_CHECK
                    return bAll;
                }
            };

    #if defined( SW_PLATFORM_WINDOWS )
            /** @brief TracyClient.dll 에서 @p pSymbol 을 찾아 @p outFunction 에 넣습니다. */
            template <typename TFunction>
            static void findClientFunction( DynamicLibraryView client, const utf8* pSymbol, TFunction& outFunction )
            {
                outFunction = reinterpret_cast<TFunction>( client.findSymbol( pSymbol ) );
            }
    #endif

            /** @brief 함수 표를 채웁니다. Windows 는 `Bin/ThirdParty` 의 TracyClient.dll 을 올립니다(없으면 빈 표). */
            static TracyClientAPI loadClientAPI()
            {
                TracyClientAPI api{};
    #if defined( SW_PLATFORM_WINDOWS )
                // Tracy 는 DLL 이 올라올 때 모든 인터페이스에서 연결을 기다려 Windows 방화벽 허용 창이 뜬다. 같은 PC 의 뷰어만 받도록 loopback 에 묶는다.
                // 다른 PC 의 뷰어를 받으려면 실행 전에 환경 변수 TRACY_ONLY_LOCALHOST=0 을 정한다(빈 값도 사용자가 정한 값이다). Tracy 클라이언트가 CRT 환경 복사본을 읽으므로 `trySet` 이 복사본도 바꾼다.
                string tracyOnlyLocalhost;
                if ( Process::tryReadEnvironment( "TRACY_ONLY_LOCALHOST", tracyOnlyLocalhost ) == false )
                    (void)Process::trySetEnvironment( "TRACY_ONLY_LOCALHOST", "1" ); // 못 정해도 방화벽 허용 창이 뜰 뿐이다
                // 빌드가 서드파티 폴더(`Bin/ThirdParty`, `sw_copy_tracy_runtime`)에 둔다. 없으면(Tracy 를 끈 배포) 빈 표다 - 선택 구성 요소라 로드 실패 경고를 내지 않게 먼저 묻는다.
                const AbsolutePath clientText = DynamicLibrary::findThirdPartyLibraryPath( "TracyClient" );
                if ( FileUtil::isRegularFile( clientText ) == false )
                    return api;
                const DynamicLibraryView client = DynamicLibrary::loadAt( clientText ).leakForProcessLifetime(); // 함수 표가 프로세스 끝까지 쓴다
                if ( client.isValid() == false )
                    return api;
        #define SW_TRACY_API_FIND( Field, Symbol ) findClientFunction( client, #Symbol, api.Field );
                SW_TRACY_CLIENT_FUNCTION_LIST( SW_TRACY_API_FIND )
        #undef SW_TRACY_API_FIND
    #elif defined( SW_PLATFORM_POSIX )
        #define SW_TRACY_API_LINK( Field, Symbol ) api.Field = &Symbol;
                SW_TRACY_CLIENT_FUNCTION_LIST( SW_TRACY_API_LINK )
        #undef SW_TRACY_API_LINK
    #else
        #error "Unsupported platform"
    #endif
                // 한 칸이라도 비면(다른 판의 DLL) 쓰지 않는다 — 계측 지점마다 칸을 검사하지 않기 위해서다.
                api._bLoaded = api.hasEveryFunction();
                return api;
            }

            /** @brief 함수 표입니다. 처음 부를 때 채웁니다(정적 지역 초기화라 여러 스레드가 함께 불러도 한 번). */
            static const TracyClientAPI& getClientAPI()
            {
                static const TracyClientAPI s_api = loadClientAPI();
                return s_api;
            }

            /** @brief GPU 쿼리 @p queryID 의 시각을 Tracy 에 넘깁니다(구간 시작 · 끝이 같다). */
            static void emitGPUTime( uint32 gpuContext, uint16 queryID, int64 gpuNanos )
            {
                ___tracy_gpu_time_data timeData{};
                timeData.gpuTime = gpuNanos;
                timeData.queryId = queryID;
                timeData.context = static_cast<uint8_t>( gpuContext );
                getClientAPI()._pfnGPUTime( timeData );
            }
#endif

            /** @brief Tracy 출력입니다. 프로세스 수명이다 — 엔진이 내려간 뒤에 닫히는 구간도 이것을 부른다(`ProfilerBackend` 의 활성 칸이 가리킨다). */
            static TracyProfilerBackend s_tracy;

            /**
             * @brief Tracy 클라이언트 함수 표를 채우고(Windows 는 TracyClient.dll 을 올린다 — 수집 스레드 · 리슨 소켓이 선다), 다 찼으면 true 입니다.
             * @details 이 출력을 켜기 전에 부릅니다(`start`). 거짓이면 이 출력의 함수를 부르지 않습니다.
             */
            static bool loadClient()
            {
#if defined( SW_PROFILER_TRACY )
                return TracyProfilerBackendInternal::getClientAPI()._bLoaded;
#else
                return false;
#endif
            }
        };

        TracyProfilerBackend TracyProfilerBackendInternal::s_tracy{};
    } // namespace

    bool TracyProfilerBackend::start( bool bObserveAllocations )
    {
        if ( isCompiled() == false )
        {
            SW_LOG_WARNING_ID( "Profiler.TracyNotLinkedBuild", "Tracy is not linked into this build (SW_ENABLE_TRACY=OFF)" );
            return false;
        }
        if ( ProfilerBackend::getActiveBackend() == &TracyProfilerBackendInternal::s_tracy )
            return true;
        // 함수 표를 채우며 TracyClient.dll 을 올린다 — 수집 스레드 · 리슨 소켓이 이때 선다.
        if ( TracyProfilerBackendInternal::loadClient() == false )
        {
            SW_LOG_WARNING_ID( "Profiler.TracyClientLibraryTracyClient", "Tracy client library (TracyClient.dll) could not be loaded or lacks a function this engine calls - Tracy stays off" );
            return false;
        }
        if ( ProfilerBackend::startBackend( TracyProfilerBackendInternal::s_tracy, bObserveAllocations ) == false )
            return false;
        SW_LOG_INFO_ID( "Profiler.TracyProfilerStartedData", "Tracy profiler started (data port %#, memory %#) — connect with tracy-profiler -a 127.0.0.1", getDataPort(),
                        bObserveAllocations ? "on" : "off" );
        return true;
    }

    void TracyProfilerBackend::logSummary()
    {
        const TracyProfilerBackend& tracy = TracyProfilerBackendInternal::s_tracy;
        if ( ProfilerBackend::getActiveBackend() != &tracy )
            return;
        SW_LOG_INFO_ID( "Profiler.TracyProfilerCPUZones", "Tracy profiler: %# CPU zones, %# GPU zones emitted (viewer %#)", tracy.getZoneCount(), tracy.getGPUZoneCount(),
                        tracy.isViewerConnected() ? "connected" : "not connected" );
    }

    TracyProfilerBackend::TracyProfilerBackend()
        : _zoneCount{ 0 }
        , _gpuZoneCount{ 0 }
        , _gpuContextCount{ 0 }
        , _nextGPUQueryID{ 0 }
    {
    }

    bool TracyProfilerBackend::isCompiled()
    {
#if defined( SW_PROFILER_TRACY )
        return true;
#else
        return false;
#endif
    }

    uint16 TracyProfilerBackend::getDataPort()
    {
        // Tracy 클라이언트와 같은 규칙이다(TracyProfiler.cpp — TRACY_PORT 환경 변수가 있으면 그 값).
        string portText;
        if ( Process::tryReadEnvironmentNonEmpty( "TRACY_PORT", portText ) == false )
            return TracyProfilerBackendInternal::kDefaultDataPort;
        int32      port{ 0 };
        const bool bParsed  = StringUtil::parseInt( portText, port );
        const bool bInRange = 0 < port && port <= constant::network::kMaxPort;
        if ( bParsed && bInRange )
            return static_cast<uint16>( port );
        return TracyProfilerBackendInternal::kDefaultDataPort;
    }

    bool TracyProfilerBackend::isViewerConnected() const
    {
#if defined( SW_PROFILER_TRACY )
        const TracyProfilerBackendInternal::TracyClientAPI& api = TracyProfilerBackendInternal::getClientAPI();
        return api._bLoaded && api._pfnConnected() != 0;
#else
        return false;
#endif
    }

    uint64 TracyProfilerBackend::beginZone( [[maybe_unused]] const ProfileZoneSite& site )
    {
#if defined( SW_PROFILER_TRACY )
        _zoneCount.fetch_add( 1, std::memory_order_relaxed );
        const TracyCZoneCtx zone = TracyProfilerBackendInternal::getClientAPI()._pfnZoneBegin( reinterpret_cast<const ___tracy_source_location_data*>( &site ), 1 );
        return TracyProfilerBackendInternal::packZone( zone );
#else
        return 0;
#endif
    }

    void TracyProfilerBackend::endZone( [[maybe_unused]] uint64 zoneToken )
    {
#if defined( SW_PROFILER_TRACY )
        TracyProfilerBackendInternal::getClientAPI()._pfnZoneEnd( TracyProfilerBackendInternal::unpackZone( zoneToken ) );
#endif
    }

    void TracyProfilerBackend::markFrame( [[maybe_unused]] const utf8* pFrameName )
    {
#if defined( SW_PROFILER_TRACY )
        TracyProfilerBackendInternal::getClientAPI()._pfnFrameMark( pFrameName );
#endif
    }

    void TracyProfilerBackend::plotValue( [[maybe_unused]] const utf8* pPlotName, [[maybe_unused]] float64 value )
    {
#if defined( SW_PROFILER_TRACY )
        if ( pPlotName != nullptr )
            TracyProfilerBackendInternal::getClientAPI()._pfnPlot( pPlotName, value );
#endif
    }

    void TracyProfilerBackend::onAllocate( [[maybe_unused]] const void* pPointer, [[maybe_unused]] size_t size,
                                           [[maybe_unused]] const utf8* pPoolName )
    {
#if defined( SW_PROFILER_TRACY )
        TracyProfilerBackendInternal::getClientAPI()._pfnMemoryAllocate( pPointer, size, pPoolName );
#endif
    }

    void TracyProfilerBackend::onFree( [[maybe_unused]] const void* pPointer, [[maybe_unused]] const utf8* pPoolName )
    {
#if defined( SW_PROFILER_TRACY )
        TracyProfilerBackendInternal::getClientAPI()._pfnMemoryFree( pPointer, pPoolName );
#endif
    }

    uint32 TracyProfilerBackend::createGPUContext( [[maybe_unused]] RHIBackend api, [[maybe_unused]] const utf8* pName,
                                                   [[maybe_unused]] int64 gpuNanos )
    {
#if defined( SW_PROFILER_TRACY )
        if ( _gpuContextCount >= kMaxGPUContext )
            return kInvalidGPUContext;
        const uint32 context = _gpuContextCount++;

        // 시각은 나노초로 넘긴다(period 1). 이 순간의 GPU 시계와 Tracy 가 찍는 CPU 시계의 차가 이 큐의 기준이 된다.
        ___tracy_gpu_new_context_data newContext{};
        newContext.gpuTime = gpuNanos;
        newContext.period  = 1.0f;
        newContext.context = static_cast<uint8_t>( context );
        newContext.flags   = 0;
        newContext.type    = TracyProfilerBackendInternal::toTracyGPUType( api );
        TracyProfilerBackendInternal::getClientAPI()._pfnGPUNewContext( newContext );

        if ( pName != nullptr )
        {
            ___tracy_gpu_context_name_data nameData{};
            nameData.context = static_cast<uint8_t>( context );
            nameData.name    = pName;
            nameData.len     = static_cast<uint16_t>( StringUtil::strlen( pName ) );
            TracyProfilerBackendInternal::getClientAPI()._pfnGPUContextName( nameData );
        }
        return context;
#else
        return kInvalidGPUContext;
#endif
    }

    void TracyProfilerBackend::syncGPUClock( [[maybe_unused]] uint32 gpuContext, [[maybe_unused]] int64 gpuNanos )
    {
#if defined( SW_PROFILER_TRACY )
        if ( gpuContext >= _gpuContextCount )
            return;
        ___tracy_gpu_time_sync_data syncData{};
        syncData.gpuTime = gpuNanos;
        syncData.context = static_cast<uint8_t>( gpuContext );
        TracyProfilerBackendInternal::getClientAPI()._pfnGPUTimeSync( syncData );
#endif
    }

    void TracyProfilerBackend::beginGPUZone( [[maybe_unused]] uint32 gpuContext, [[maybe_unused]] const ProfileZoneSite& site,
                                             [[maybe_unused]] int64 gpuBeginNanos )
    {
#if defined( SW_PROFILER_TRACY )
        if ( gpuContext >= _gpuContextCount )
            return;
        // 시각을 이미 안다 — 구간을 열면서 그 쿼리의 시각을 바로 넘긴다. 서버는 쿼리 번호로 둘을 잇는다.
        const uint16                 queryID = allocateGPUQueryID();
        ___tracy_gpu_zone_begin_data beginData{};
        beginData.srcloc  = static_cast<uint64_t>( reinterpret_cast<uintptr_t>( &site ) );
        beginData.queryId = queryID;
        beginData.context = static_cast<uint8_t>( gpuContext );
        TracyProfilerBackendInternal::getClientAPI()._pfnGPUZoneBegin( beginData );
        TracyProfilerBackendInternal::emitGPUTime( gpuContext, queryID, gpuBeginNanos );
#endif
    }

    void TracyProfilerBackend::endGPUZone( [[maybe_unused]] uint32 gpuContext, [[maybe_unused]] int64 gpuEndNanos )
    {
#if defined( SW_PROFILER_TRACY )
        if ( gpuContext >= _gpuContextCount )
            return;
        const uint16               queryID = allocateGPUQueryID();
        ___tracy_gpu_zone_end_data endData{};
        endData.queryId = queryID;
        endData.context = static_cast<uint8_t>( gpuContext );
        TracyProfilerBackendInternal::getClientAPI()._pfnGPUZoneEnd( endData );
        TracyProfilerBackendInternal::emitGPUTime( gpuContext, queryID, gpuEndNanos );
        _gpuZoneCount.fetch_add( 1, std::memory_order_relaxed );
#endif
    }

    uint16 TracyProfilerBackend::allocateGPUQueryID()
    {
        const uint16 queryID = _nextGPUQueryID;
        _nextGPUQueryID      = static_cast<uint16>( _nextGPUQueryID + 1u );
        return queryID;
    }
} // namespace sw
