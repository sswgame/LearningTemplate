#include "pch.h"

#include "Engine/Graphics/RHI/WebGPU/WebGPURHIDevice.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/thread.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"
#include "Engine/Graphics/RHI/RHIStaticSamplerDesc.h"
#include "Engine/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Graphics/RHI/WebGPU/WebGPUConstantRingPolicy.h"
#include "Engine/Graphics/RHI/WebGPU/WebGPURHICommandContext.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct WebGPURHIDeviceInternal
        {
            static constexpr uint64 kDefaultBufferBytes = 64ull * 1024ull; ///< 빈 슬롯에 거는 버퍼(셰이더가 읽는 최소 크기를 넘게 넉넉히)
            static constexpr uint64 kTimestampBytes     = static_cast<uint64>( constant::render::kMaxGPUTimestampSlot ) * sizeof( uint64 );

            /**
             * @brief 깊이 → R32 실수 사본의 WGSL 입니다. 큰 삼각형 하나로 덮고 같은 텍셀의 깊이를 `textureLoad` 로 옮긴다(필터 없음 — 크기가 같다).
             * @details 출력은 vec4f 다 — 단일 채널 첨부에도 넉넉한 성분은 버려진다(명세: 출력 성분 수가 형식보다 적으면 안 된다).
             *          https://www.w3.org/TR/WGSL/#textureload — `textureLoad(t: texture_depth_2d, coords, level) -> f32`.
             */
            static constexpr const utf8* kDepthCopyWGSL = R"(
@group(0) @binding(0) var sourceDepth : texture_depth_2d;
@vertex fn vsMain(@builtin(vertex_index) vertexIndex : u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32((vertexIndex << 1u) & 2u), f32(vertexIndex & 2u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}
@fragment fn fsMain(@builtin(position) position : vec4f) -> @location(0) vec4f {
    return vec4f(textureLoad(sourceDepth, vec2i(position.xy), 0), 0.0, 0.0, 1.0);
}
)";

            /** @brief 어댑터 요청 결과를 받습니다(WaitAnyOnly — `waitForFuture` 가 기다린다). */
            static void onAdapter( WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
            {
                (void)pUserdata2;
                if ( status != WGPURequestAdapterStatus_Success )
                    SW_LOG_ERROR_ID( "WebGPU.NoAdapter", "WebGPU: requestAdapter failed: %#", WebGPURHIUtil::fromStringView( message ) );
                *static_cast<WGPUAdapter*>( pUserdata1 ) = status == WGPURequestAdapterStatus_Success ? adapter : nullptr;
            }

            /** @brief 장치 요청 결과를 받습니다. */
            static void onDevice( WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
            {
                (void)pUserdata2;
                if ( status != WGPURequestDeviceStatus_Success )
                    SW_LOG_ERROR_ID( "WebGPU.NoDevice", "WebGPU: requestDevice failed: %#", WebGPURHIUtil::fromStringView( message ) );
                *static_cast<WGPUDevice*>( pUserdata1 ) = status == WGPURequestDeviceStatus_Success ? device : nullptr;
            }

            /** @brief 표면 형식의 RHIFormat 입니다. 엔진이 쓰는 백버퍼 형식(RGBA8 · BGRA8)이 아니면 Unknown 입니다. */
            static RHIFormat toBackBufferFormat( WGPUTextureFormat format )
            {
                if ( format == WGPUTextureFormat_RGBA8Unorm )
                    return RHIFormat::R8G8B8A8_UNORM;
                if ( format == WGPUTextureFormat_BGRA8Unorm )
                    return RHIFormat::B8G8R8A8_UNORM;
                return RHIFormat::Unknown;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // 레코드 · bindless 표
    // ------------------------------------------------------------------------------
    WebGPUBufferRecord::WebGPUBufferRecord()
        : _buffer{ nullptr }
        , _sizeBytes{ 0 }
        , _elementSize{ 0 }
        , _kind{ RHIBufferKind::Constant }
        , _overrideSerial{ 0 }
        , _overrideBuffer{ nullptr }
        , _overrideOffset{ 0 }
        , _bReadbackReady{ SW_FALSE }
        , _bReadbackQueued{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    WGPUBufferUsage WebGPUBufferRecord::findUsage( RHIBufferKind kind )
    {
        // 컬링 컴퓨트가 간접 인자를 구조 버퍼로 쓰고 간접 그리기로 읽는다(Storage | Indirect). 정점 버퍼는 프록시 → 정점 풀 복사의 원본이다(CopySrc, R-15).
        // GPU 정점 버퍼는 복사의 도착 · 원본이고, 동적 메시는 구조 버퍼 갱신(큐 쓰기)으로 채운다(GPUMeshVertexPool).
        switch ( kind )
        {
            case RHIBufferKind::Constant:
            case RHIBufferKind::ConstantPage:
                return WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
            case RHIBufferKind::Structured:
                return WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc | WGPUBufferUsage_Indirect;
            case RHIBufferKind::Vertex:
            case RHIBufferKind::GPUVertex:
                return WGPUBufferUsage_Vertex | WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc;
            case RHIBufferKind::Index:
                return WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst;
            case RHIBufferKind::Readback:
                return WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
        }
        return WGPUBufferUsage_None;
    }

    // ------------------------------------------------------------------------------
    // 바인드 그룹 캐시
    // ------------------------------------------------------------------------------
    // 캐시 · 상수 링 · 읽기 대기열 · 버퍼 레코드의 이름 바꾼 칸은 잠그지 않는다. 장치를 만든 스레드 하나만 기록해서다(브라우저의 JS 객체는 워커를 넘지 못한다).
    // 리스트 컨텍스트도 같은 스레드에서 기록한다 — `allocateConstantSlice` 가 Debug 에서 렌더 스레드 역할로 확인한다. 병렬 기록을 켜려면 이것들을 기록 칸마다 먼저 나눠야 한다.
    static_assert( RHIStaticCapabilities::makeWebGPUCapabilities()._bParallelCommandRecording == SW_FALSE, "WebGPU device state has no lock - parallel recording would race on it" );

    WebGPUBindGroupCache::WebGPUBindGroupCache()
        : _mapGroup{}
        , _createdCount{ 0 }
        , _hitCount{ 0 }
        , _generation{ 1 }
    {
    }

    uint64 WebGPUBindGroupCache::makeKeyHash( WGPUBindGroupLayout layout, const vector<WGPUBindGroupEntry>& listEntry )
    {
        // 프로세스 안 컨테이너 키라 핸들 주소를 그대로 섞는다(`combine`). 칸마다 섞어 구조체의 패딩 바이트가 키에 들지 않게 한다.
        const auto appendHandle = []( uint64 hash, const void* pHandle )
        { return Hash::compute<HashAlgorithm::Local>( hash, static_cast<uint64>( reinterpret_cast<uintptr_t>( pHandle ) ) ); };
        uint64 hash = appendHandle( 0, layout );
        for ( const WGPUBindGroupEntry& entry : listEntry )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, entry.binding );
            hash = appendHandle( hash, entry.buffer );
            hash = Hash::compute<HashAlgorithm::Local>( hash, entry.offset );
            hash = Hash::compute<HashAlgorithm::Local>( hash, entry.size );
            hash = appendHandle( hash, entry.sampler );
            hash = appendHandle( hash, entry.textureView );
        }
        return hash;
    }

    bool WebGPUBindGroupCache::isSameEntryList( const vector<WGPUBindGroupEntry>& listA, const vector<WGPUBindGroupEntry>& listB )
    {
        if ( listA.size() != listB.size() )
            return false;
        for ( size_t index = 0; index < listA.size(); ++index )
        {
            const WGPUBindGroupEntry& entryA = listA[index];
            const WGPUBindGroupEntry& entryB = listB[index];
            const bool                bSame  = entryA.binding == entryB.binding && entryA.buffer == entryB.buffer && entryA.offset == entryB.offset && entryA.size == entryB.size &&
                               entryA.sampler == entryB.sampler && entryA.textureView == entryB.textureView;
            if ( bSame == false )
                return false;
        }
        return true;
    }

    WGPUBindGroup WebGPUBindGroupCache::getOrCreate( WGPUDevice device, WGPUBindGroupLayout layout, const vector<WGPUBindGroupEntry>& listEntry )
    {
        vector<CachedGroup>& listBucket = _mapGroup[makeKeyHash( layout, listEntry )];
        for ( CachedGroup& cached : listBucket )
        {
            if ( cached._layout == layout && isSameEntryList( cached._listEntry, listEntry ) )
            {
                ++_hitCount;
                cached._unusedFrameCount = 0;
                return cached._group;
            }
        }
        WGPUBindGroupDescriptor desc{};
        desc.layout               = layout;
        desc.entryCount           = listEntry.size();
        desc.entries              = listEntry.data();
        const WGPUBindGroup group = wgpuDeviceCreateBindGroup( device, &desc );
        if ( group == nullptr )
            return nullptr;
        // 키가 된 핸들의 참조를 쥔다 — 캐시에 있는 동안 그 값이 다른 객체로 다시 나가지 않는다.
        wgpuBindGroupLayoutAddRef( layout );
        for ( const WGPUBindGroupEntry& entry : listEntry )
        {
            if ( entry.buffer != nullptr )
                wgpuBufferAddRef( entry.buffer );
            if ( entry.sampler != nullptr )
                wgpuSamplerAddRef( entry.sampler );
            if ( entry.textureView != nullptr )
                wgpuTextureViewAddRef( entry.textureView );
        }
        listBucket.push_back( CachedGroup{ layout, listEntry, group } );
        ++_createdCount;
        return group;
    }

    void WebGPUBindGroupCache::releaseGroup( const CachedGroup& cached )
    {
        wgpuBindGroupRelease( cached._group );
        for ( const WGPUBindGroupEntry& entry : cached._listEntry )
        {
            if ( entry.buffer != nullptr )
                wgpuBufferRelease( entry.buffer );
            if ( entry.sampler != nullptr )
                wgpuSamplerRelease( entry.sampler );
            if ( entry.textureView != nullptr )
                wgpuTextureViewRelease( entry.textureView );
        }
        wgpuBindGroupLayoutRelease( cached._layout );
    }

    void WebGPUBindGroupCache::beginFrame()
    {
        SW_PROFILE_COUNT( "RT.Bind.bindGroupCreates", _createdCount );
        SW_PROFILE_COUNT( "RT.Bind.bindGroupHits", _hitCount );
        _createdCount = 0;
        _hitCount     = 0;
        ++_generation; // 아래에서 놓는 그룹을 컨텍스트 메모가 다시 걸지 않는다
        for ( auto it = _mapGroup.begin(); it != _mapGroup.end(); )
        {
            vector<CachedGroup>& listBucket = it->second;
            for ( size_t index = 0; index < listBucket.size(); )
            {
                if ( ++listBucket[index]._unusedFrameCount <= kRetireFrameCount )
                {
                    ++index;
                    continue;
                }
                releaseGroup( listBucket[index] );
                listBucket.erase( listBucket.begin() + index );
            }
            if ( listBucket.empty() )
                it = _mapGroup.erase( it );
            else
                ++it;
        }
    }

    void WebGPUBindGroupCache::clear()
    {
        for ( auto& [hash, listBucket] : _mapGroup )
        {
            (void)hash;
            for ( const CachedGroup& cached : listBucket )
            {
                releaseGroup( cached );
            }
        }
        _mapGroup.clear();
        _createdCount = 0;
        _hitCount     = 0;
        ++_generation;
    }

    // ------------------------------------------------------------------------------
    // 스왑체인(표면)
    // ------------------------------------------------------------------------------
    WebGPURHISwapChain::WebGPURHISwapChain()
        : _surface{ nullptr }
        , _adapter{ nullptr }
        , _currentTexture{ nullptr }
        , _currentView{ nullptr }
        , _format{ WGPUTextureFormat_Undefined }
        , _rhiFormat{ RHIFormat::R8G8B8A8_UNORM }
        , _rotation{}
        , _bConfigured{ SW_FALSE }
        , _bVSync{ SW_TRUE }
        , _bAcquireTried{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    WebGPURHISwapChain::~WebGPURHISwapChain()
    {
        destroy();
    }

    // 길이 유지(긴 함수 정리 기준): 플랫폼마다 표면 출처 구조체 하나라 사슬을 나누면 같은 생성을 다섯 번 쓴다.
    bool WebGPURHISwapChain::createSurface( WGPUInstance instance, WGPUAdapter adapter, const RHISwapChainDesc& desc )
    {
        _adapter = adapter;
        WGPUSurfaceDescriptor surfaceDesc{};
        surfaceDesc.label = WebGPURHIUtil::toStringView( "SW Surface" );
#if defined( SW_PLATFORM_WEB )
        if ( desc._surfaceKind != NativeSurfaceKind::WebCanvas || desc._pWindowHandle == nullptr )
        {
            SW_LOG_ERROR_ID( "WebGPU.WebNeedsCanvas", "WebGPU on the web needs a canvas selector surface (NativeSurfaceKind::WebCanvas)" );
            return false;
        }
        WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source{};
        source.chain.sType      = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector;
        source.selector         = WebGPURHIUtil::toStringView( static_cast<const utf8*>( desc._pWindowHandle ) );
        surfaceDesc.nextInChain = &source.chain;
        _surface                = wgpuInstanceCreateSurface( instance, &surfaceDesc );
#elif defined( SW_PLATFORM_WINDOWS )
        WGPUSurfaceSourceWindowsHWND source{};
        source.chain.sType      = WGPUSType_SurfaceSourceWindowsHWND;
        source.hinstance        = GetModuleHandleW( nullptr );
        source.hwnd             = desc._pWindowHandle;
        surfaceDesc.nextInChain = &source.chain;
        _surface                = wgpuInstanceCreateSurface( instance, &surfaceDesc );
#elif defined( SW_PLATFORM_LINUX )
        if ( desc._surfaceKind == NativeSurfaceKind::Wayland )
        {
            WGPUSurfaceSourceWaylandSurface source{};
            source.chain.sType      = WGPUSType_SurfaceSourceWaylandSurface;
            source.display          = desc._pWindowDisplay;
            source.surface          = desc._pWindowHandle;
            surfaceDesc.nextInChain = &source.chain;
            _surface                = wgpuInstanceCreateSurface( instance, &surfaceDesc );
        }
        else
        {
            WGPUSurfaceSourceXlibWindow source{};
            source.chain.sType      = WGPUSType_SurfaceSourceXlibWindow;
            source.display          = desc._pWindowDisplay;
            source.window           = static_cast<uint64>( reinterpret_cast<uintptr_t>( desc._pWindowHandle ) );
            surfaceDesc.nextInChain = &source.chain;
            _surface                = wgpuInstanceCreateSurface( instance, &surfaceDesc );
        }
#elif defined( SW_PLATFORM_ANDROID )
        WGPUSurfaceSourceAndroidNativeWindow source{};
        source.chain.sType      = WGPUSType_SurfaceSourceAndroidNativeWindow;
        source.window           = desc._pWindowHandle;
        surfaceDesc.nextInChain = &source.chain;
        _surface                = wgpuInstanceCreateSurface( instance, &surfaceDesc );
#else
    #error "Unsupported platform"
#endif
        if ( _surface == nullptr )
            SW_LOG_ERROR_ID( "WebGPU.SurfaceFailed", "WebGPU: wgpuInstanceCreateSurface failed" );
        return _surface != nullptr;
    }

    bool WebGPURHISwapChain::configure( WGPUDevice device, RHILogicalExtent extent, bool bVSync )
    {
        _rotation = RHISurfaceRotation{ RHISurfaceTransform::Identity, extent };
        _bVSync   = bVSync ? SW_TRUE : SW_FALSE;
        if ( _surface == nullptr || extent.isEmpty() )
            return extent.isEmpty(); // 최소화는 실패가 아니다 — 다음 크기 변경이 구성한다
        WGPUSurfaceCapabilities capabilities{};
        if ( wgpuSurfaceGetCapabilities( _surface, _adapter, &capabilities ) != WGPUStatus_Success || capabilities.formatCount == 0 )
        {
            SW_LOG_ERROR_ID( "WebGPU.SurfaceCapabilities", "WebGPU: surface capabilities are unavailable" );
            return false;
        }
        // 첫 형식이 표면이 권하는 형식이다(브라우저의 getPreferredCanvasFormat — 대개 BGRA8). 엔진이 쓰는 두 형식 중 처음 나오는 것을 쓴다.
        _format = WGPUTextureFormat_Undefined;
        for ( size_t index = 0; index < capabilities.formatCount && _format == WGPUTextureFormat_Undefined; ++index )
        {
            if ( WebGPURHIDeviceInternal::toBackBufferFormat( capabilities.formats[index] ) != RHIFormat::Unknown )
                _format = capabilities.formats[index];
        }
        WGPUPresentMode presentMode = WGPUPresentMode_Fifo; // 늘 있다(명세)
        for ( size_t index = 0; bVSync == false && index < capabilities.presentModeCount; ++index )
        {
            if ( capabilities.presentModes[index] == WGPUPresentMode_Mailbox || capabilities.presentModes[index] == WGPUPresentMode_Immediate )
                presentMode = capabilities.presentModes[index];
        }
        const WGPUTextureUsage wantedUsage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst; // 블릿 · 캡처가 백버퍼를 복사한다
        const WGPUTextureUsage usage       = wantedUsage & capabilities.usages;
        wgpuSurfaceCapabilitiesFreeMembers( capabilities );
        if ( _format == WGPUTextureFormat_Undefined )
        {
            SW_LOG_ERROR_ID( "WebGPU.SurfaceFormat", "WebGPU: the surface offers neither RGBA8Unorm nor BGRA8Unorm" );
            return false;
        }
        _rhiFormat = WebGPURHIDeviceInternal::toBackBufferFormat( _format );
        WGPUSurfaceConfiguration config{};
        config.device      = device;
        config.format      = _format;
        config.usage       = usage;
        config.width       = getImageExtent()._width;
        config.height      = getImageExtent()._height;
        config.alphaMode   = WGPUCompositeAlphaMode_Opaque;
        config.presentMode = presentMode;
        wgpuSurfaceConfigure( _surface, &config );
        _bConfigured = SW_TRUE;
        return true;
    }

    bool WebGPURHISwapChain::acquire( WGPUDevice device )
    {
        // 프레임에 한 번만 받는다. 받은 텍스처를 표시하기 전에 다시 받으면 오류다(webgpu.h Surfaces.md: `surface.currentFrame` 이 None 이어야 한다).
        // 실패한 프레임도 다시 묻지 않는다. 다시 물으면 낡은 표면을 프레임 중간에 다시 구성하고 뒤 패스만 그린 반쪽 프레임을 표시한다.
        if ( _bAcquireTried != SW_FALSE )
            return _currentView != nullptr;
        _bAcquireTried        = SW_TRUE;
        const bool bNoSurface = _surface == nullptr || _bConfigured == SW_FALSE;
        if ( bNoSurface || getImageExtent().isEmpty() )
            return false;
        WGPUSurfaceTexture surfaceTexture{};
        wgpuSurfaceGetCurrentTexture( _surface, &surfaceTexture );
        const bool bUsable = surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal || surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
        if ( bUsable == false )
        {
            if ( surfaceTexture.texture != nullptr )
                wgpuTextureRelease( surfaceTexture.texture );
            // 낡았거나 잃었다 — 다시 구성하고 이번 프레임은 그리지 않는다(Vulkan 의 OUT_OF_DATE 와 같다).
            if ( surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Lost )
                (void)configure( device, _rotation._logicalExtent, _bVSync != SW_FALSE );
            return false;
        }
        _currentTexture = surfaceTexture.texture;
        _currentView    = wgpuTextureCreateView( _currentTexture, nullptr );
        return _currentView != nullptr;
    }

    void WebGPURHISwapChain::finishFrame( WGPUDevice device, bool bPresent )
    {
        if ( _currentTexture != nullptr )
        {
#if defined( SW_PLATFORM_WEB )
            // 브라우저는 프레임 콜백이 돌아가면 받은 캔버스 텍스처를 스스로 표시하고 만료시킨다. 부를 것이 없다(emdawnwebgpu 는 wgpuSurfacePresent 를 받지 않는다, 기억).
            (void)device;
            (void)bPresent;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
            // 표시하지 않는 프레임도 표면의 지금 텍스처를 비워야 다음 받기가 Error 가 아니다. webgpu.h 에는 표시 없이 버리는 함수가 없고,
            // 다시 구성이 그 일을 한다(Surfaces.md wgpuSurfaceConfigure: 먼저 Unconfigure 하고 currentFrame 을 부순다).
            if ( bPresent )
                (void)wgpuSurfacePresent( _surface );
            else
                (void)configure( device, _rotation._logicalExtent, _bVSync != SW_FALSE );
#else
    #error "Unsupported platform"
#endif
        }
        releaseCurrent();
    }

    void WebGPURHISwapChain::releaseCurrent()
    {
        if ( _currentView != nullptr )
            wgpuTextureViewRelease( _currentView );
        if ( _currentTexture != nullptr )
            wgpuTextureRelease( _currentTexture );
        _currentView    = nullptr;
        _currentTexture = nullptr;
        _bAcquireTried  = SW_FALSE;
    }

    void WebGPURHISwapChain::destroy()
    {
        releaseCurrent();
        if ( _surface == nullptr )
            return;
        if ( _bConfigured != SW_FALSE )
            wgpuSurfaceUnconfigure( _surface );
        wgpuSurfaceRelease( _surface );
        _surface     = nullptr;
        _bConfigured = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 디바이스 — 수명
    // ------------------------------------------------------------------------------
    WebGPURHIDevice::WebGPURHIDevice( uint32 deviceGeneration )
        : IRHIDevice{ deviceGeneration }
        , _instance{ nullptr }
        , _adapter{ nullptr }
        , _device{ nullptr }
        , _queue{ nullptr }
        , _limits{}
        , _swapChain{}
        , _windowSwapChains{}
        , _frameEncoder{ nullptr }
        , _listPendingCommandBuffer{}
        , _frameStreamContext{}
        , _buffers{ _frameFenceRing }
        , _textures{ _frameFenceRing }
        , _pipelines{ _frameFenceRing }
        , _bindlessMutex{}
        , _textureTable{}
        , _bufferTable{}
        , _uavTable{}
        , _arrStaticSampler{}
        , _defaultTexture{ nullptr }
        , _defaultTextureView{ nullptr }
        , _defaultBuffer{ nullptr }
        , _depthCopyPipeline{ nullptr }
        , _depthCopyGroupLayout{ nullptr }
        , _bindGroupCache{}
        , _timestampQuerySet{ nullptr }
        , _timestampResolveBuffer{ nullptr }
        , _arrTimestampReadback{}
        , _listConstantRing{}
        , _activeRingIndex{ 0 }
        , _transferQueue{ _transferSerials }
        , _readbackTable{}
        , _listQueuedReadbackBuffer{}
        , _liveCommandLists{}
        , _arrFrameFence{}
        , _bInitialized{ SW_FALSE }
        , _bTextureFormatsTier1{ SW_FALSE }
        , _bDepth32Stencil8{ SW_FALSE }
        , _bTextureBC{ SW_FALSE }
        , _bTextureASTC{ SW_FALSE }
        , _bTextureETC2{ SW_FALSE }
        , _bDepthClipControl{ SW_FALSE }
        , _bTimestampQuery{ SW_FALSE }
        , _reservedFeature{ 0 }
    {
    }

    WebGPURHIDevice::~WebGPURHIDevice()
    {
        // 초기화가 중간에 실패한 장치도 만든 핸들까지는 놓는다(`shutdownInternal` 은 있는 핸들만 놓는다). 다른 백엔드 소멸자와 같은 입구다.
        shutdown();
    }

    bool WebGPURHIDevice::waitForFuture( WGPUFuture future, const utf8* pWhat )
    {
        // 시한 대기는 인스턴스 기능 TimedWaitAny 가 켠다(`initializeInternal`). https://webgpu-native.github.io/webgpu-headers/Asynchronous-Operations.html
        return waitForGPU( pWhat, [this, future, pWhat]( Duration slice )
        {
            WGPUFutureWaitInfo waitInfo{};
            waitInfo.future             = future;
            const WGPUWaitStatus status = wgpuInstanceWaitAny( _instance, 1, &waitInfo, static_cast<uint64>( slice.toNanoseconds() ) );
            if ( status == WGPUWaitStatus_Success )
                return waitInfo.completed ? RHIFenceWaitStep::Reached : RHIFenceWaitStep::Pending;
            if ( status == WGPUWaitStatus_TimedOut )
                return isDeviceLost() ? RHIFenceWaitStep::DeviceLost : RHIFenceWaitStep::Pending;
            SW_LOG_ERROR_ID( "WebGPU.WaitFailed", "WebGPU: waiting for %# failed (the web build needs ASYNCIFY or JSPI - cmake/Toolchain/Platform/Web.cmake)", pWhat );
            return RHIFenceWaitStep::DeviceLost;
        } );
    }

    // 길이 유지(긴 함수 정리 기준): 어댑터 → 기능 대조 → 한도 → 장치 요청의 순서가 곧 의미라 나누지 않는다.
    bool WebGPURHIDevice::createDeviceInternal( const RHIDeviceDesc& desc )
    {
        WGPURequestAdapterOptions adapterParams{};
        adapterParams.featureLevel         = WGPUFeatureLevel_Core;
        adapterParams.powerPreference      = desc._bPreferMinimumPower ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
        adapterParams.forceFallbackAdapter = desc._bSoftwareAdapter ? 1u : 0u;
        adapterParams.compatibleSurface    = nullptr; // 표면은 장치 뒤에 구성한다 — 브라우저 캔버스는 어느 어댑터든 받는다
        WGPURequestAdapterCallbackInfo adapterCallback{};
        adapterCallback.mode      = WGPUCallbackMode_WaitAnyOnly;
        adapterCallback.callback  = &WebGPURHIDeviceInternal::onAdapter;
        adapterCallback.userdata1 = static_cast<void*>( &_adapter );
        if ( waitForFuture( wgpuInstanceRequestAdapter( _instance, &adapterParams, adapterCallback ), "requestAdapter" ) == false || _adapter == nullptr )
        {
            _initResult = RHIInitResult::DriverUnsupported; // 브라우저 · 드라이버가 WebGPU 를 주지 않는다 — 환경 탓이다
            return false;
        }

        // 엔진이 요구하는 기능은 공용 표(`RHIDeviceFeatureTable`)로 묻고 켠다 — 필수가 없으면 대체 없이 멈춘다. 독립 블렌드는 WebGPU 코어라 짝이 없다(있는 것으로 답한다).
        // https://www.w3.org/TR/webgpu/#feature-index (float32-filterable · indirect-first-instance)
        vector<WGPUFeatureName> listFeature;
        const auto              findWebGPUFeature = []( RHIDeviceFeature feature, WGPUFeatureName& outName )
        {
            switch ( feature )
            {
                case RHIDeviceFeature::IndirectFirstInstance:
                {
                    outName = WGPUFeatureName_IndirectFirstInstance;
                    return true;
                }
                case RHIDeviceFeature::Float32Filterable:
                {
                    outName = WGPUFeatureName_Float32Filterable;
                    return true;
                }
                case RHIDeviceFeature::IndependentBlend:
                {
                    return false;
                }
                // 셰이더 기능은 SPIR-V capability 의 짝이다. WebGPU 셰이더 꾸러미는 그 대조를 받지 않는다(`RHICapabilities::_deviceFeatures` 는 모두 켠 것으로 둔다).
                case RHIDeviceFeature::ShaderGeometry:
                case RHIDeviceFeature::ShaderTessellation:
                case RHIDeviceFeature::ShaderPointSize:
                case RHIDeviceFeature::ShaderFloat64:
                case RHIDeviceFeature::ShaderInt64:
                case RHIDeviceFeature::ShaderInt16:
                case RHIDeviceFeature::ShaderClipDistance:
                case RHIDeviceFeature::ShaderCullDistance:
                case RHIDeviceFeature::ShaderSampleRate:
                case RHIDeviceFeature::ShaderImageCubeArray:
                case RHIDeviceFeature::ShaderImageGatherExtended:
                case RHIDeviceFeature::ShaderResourceMinLOD:
                case RHIDeviceFeature::ShaderStorageImageMultisample:
                case RHIDeviceFeature::ShaderStorageImageReadNoFormat:
                case RHIDeviceFeature::ShaderStorageImageWriteNoFormat:
                case RHIDeviceFeature::ShaderMultiViewport:
                case RHIDeviceFeature::VertexPipelineStores:
                case RHIDeviceFeature::FragmentStores:
                case RHIDeviceFeature::ShaderDrawParameters:
                case RHIDeviceFeature::StorageBuffer16BitAccess:
                case RHIDeviceFeature::UniformAndStorageBuffer16BitAccess:
                case RHIDeviceFeature::StoragePushConstant16:
                case RHIDeviceFeature::StorageInputOutput16:
                case RHIDeviceFeature::ShaderMultiview:
                case RHIDeviceFeature::VariablePointersStorageBuffer:
                case RHIDeviceFeature::VariablePointers:
                case RHIDeviceFeature::ShaderFloat16:
                case RHIDeviceFeature::ShaderInt8:
                case RHIDeviceFeature::StorageBuffer8BitAccess:
                case RHIDeviceFeature::UniformAndStorageBuffer8BitAccess:
                case RHIDeviceFeature::StoragePushConstant8:
                case RHIDeviceFeature::ShaderInt64Atomics:
                case RHIDeviceFeature::ShaderOutputLayer:
                case RHIDeviceFeature::ShaderOutputViewportIndex:
                case RHIDeviceFeature::RuntimeDescriptorArray:
                case RHIDeviceFeature::UniformBufferArrayNonUniformIndexing:
                case RHIDeviceFeature::SampledImageArrayNonUniformIndexing:
                case RHIDeviceFeature::StorageBufferArrayNonUniformIndexing:
                case RHIDeviceFeature::StorageImageArrayNonUniformIndexing:
                case RHIDeviceFeature::UniformTexelBufferArrayNonUniformIndexing:
                case RHIDeviceFeature::StorageTexelBufferArrayNonUniformIndexing:
                case RHIDeviceFeature::VulkanMemoryModel:
                case RHIDeviceFeature::BufferDeviceAddress:
                {
                    return false;
                }
            }
            return false;
        };
        RHIDeviceFeatureMask enabledFeatures{ 0 };
        const bool           bRequiredFeatures = RHIDeviceFeatureTable::apply(
            "WebGPU", [&]( RHIDeviceFeature feature )
        {
            WGPUFeatureName name{};
            return findWebGPUFeature( feature, name ) == false || wgpuAdapterHasFeature( _adapter, name );
        }, [&]( RHIDeviceFeature feature )
        {
            WGPUFeatureName name{};
            if ( findWebGPUFeature( feature, name ) )
                listFeature.push_back( name );
        }, enabledFeatures );
        if ( bRequiredFeatures == false )
        {
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        // 선택 기능: 있으면 켜고 깃발에 적는다 — 형식 표(`toTextureFormat` · `supportsTextureFormat`)와 깊이 클립이 읽는다.
        const auto enableOptional = [this, &listFeature]( WGPUFeatureName feature ) -> uint8
        {
            if ( wgpuAdapterHasFeature( _adapter, feature ) == false )
                return SW_FALSE;
            listFeature.push_back( feature );
            return SW_TRUE;
        };
        _bTextureBC           = enableOptional( WGPUFeatureName_TextureCompressionBC );
        _bTextureASTC         = enableOptional( WGPUFeatureName_TextureCompressionASTC );
        _bTextureETC2         = enableOptional( WGPUFeatureName_TextureCompressionETC2 );
        _bDepth32Stencil8     = enableOptional( WGPUFeatureName_Depth32FloatStencil8 );
        _bTextureFormatsTier1 = enableOptional( WGPUFeatureName_TextureFormatsTier1 );
        _bDepthClipControl    = enableOptional( WGPUFeatureName_DepthClipControl );
        _bTimestampQuery      = enableOptional( WGPUFeatureName_TimestampQuery ); // GPU 패스 시간(브라우저는 기본 100 µs 단위로 거칠게 준다 — 명세의 정밀도 제한)

        // 한도는 어댑터가 주는 최대를 그대로 요구한다. 쿠킹한 셰이더는 단계 한도(텍스처 16 · 저장 버퍼 8, https://www.w3.org/TR/webgpu/#limits 의 기본값)를 쿠킹 검사가 지킨다.
        // 기본 한도를 넘는 것은 쿠킹하지 않는 개발 전용 메시지 변형(-gv_gpuMessages)뿐이다. 메시지 링 u4 가 더해져 컬링이 저장 버퍼 9 개가 된다.
        if ( wgpuAdapterGetLimits( _adapter, &_limits ) != WGPUStatus_Success )
        {
            SW_LOG_ERROR_ID( "WebGPU.LimitsUnavailable", "WebGPU: adapter limits are unavailable" );
            return false;
        }
        SW_LOG_INFO_ID( "WebGPU.AdapterLimits", "WebGPU limits: sampled textures %#, samplers %#, storage buffers %#, uniform buffers %# per stage, bind group bindings %#",
                        _limits.maxSampledTexturesPerShaderStage, _limits.maxSamplersPerShaderStage, _limits.maxStorageBuffersPerShaderStage, _limits.maxUniformBuffersPerShaderStage,
                        _limits.maxBindingsPerBindGroup );
        // 쿠킹한 셰이더는 단계마다 샘플 텍스처를 계약 예산까지 쓴다(쿠킹의 계약 검사가 넘는 바이너리를 멈춘다) — 어댑터가 그만큼 못 주면 그릴 수 없다.
        // 명세의 기본 한도가 16 이라(https://www.w3.org/TR/webgpu/#limits) 명세를 지키는 어댑터는 늘 지난다 — 계약 값을 올리면 여기서 드러난다.
        if ( _limits.maxSampledTexturesPerShaderStage < shaderslot::wgpu::kStageTextureBudget )
        {
            SW_LOG_ERROR_ID( "WebGPU.StageTextureLimit", "WebGPU: the adapter gives %# sampled textures per shader stage, the cooked shaders need %# (Config/Engine/CookContract.json stage_texture_unit_limit)",
                             _limits.maxSampledTexturesPerShaderStage, shaderslot::wgpu::kStageTextureBudget );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        // 저장 버퍼: 셰이더가 칸을 빼는 기준 값(명세 기본 한도 maxStorageBuffersPerShaderStage 8, read-only storage 도 센다)보다 작은 어댑터는 그 패스도 못 만든다.
        if ( _limits.maxStorageBuffersPerShaderStage < shaderslot::wgpu::kStageStorageBufferBudget )
        {
            SW_LOG_ERROR_ID( "WebGPU.StageStorageBufferLimit", "WebGPU: the adapter gives %# storage buffers per shader stage, the cooked shaders need %# (Config/Engine/CookContract.json stage_storage_buffer_limit)",
                             _limits.maxStorageBuffersPerShaderStage, shaderslot::wgpu::kStageStorageBufferBudget );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }

        WGPUDeviceDescriptor deviceDesc{};
        deviceDesc.label                                 = WebGPURHIUtil::toStringView( "SW Device" );
        deviceDesc.requiredFeatureCount                  = listFeature.size();
        deviceDesc.requiredFeatures                      = listFeature.data();
        deviceDesc.requiredLimits                        = &_limits;
        deviceDesc.uncapturedErrorCallbackInfo.callback  = &WebGPURHIDevice::onUncapturedError;
        deviceDesc.uncapturedErrorCallbackInfo.userdata1 = this;
        deviceDesc.deviceLostCallbackInfo.mode           = WGPUCallbackMode_AllowSpontaneous;
        deviceDesc.deviceLostCallbackInfo.callback       = &WebGPURHIDevice::onDeviceLost;
        deviceDesc.deviceLostCallbackInfo.userdata1      = this;
        WGPURequestDeviceCallbackInfo deviceCallback{};
        deviceCallback.mode      = WGPUCallbackMode_WaitAnyOnly;
        deviceCallback.callback  = &WebGPURHIDeviceInternal::onDevice;
        deviceCallback.userdata1 = static_cast<void*>( &_device );
        if ( waitForFuture( wgpuAdapterRequestDevice( _adapter, &deviceDesc, deviceCallback ), "requestDevice" ) == false || _device == nullptr )
            return false;
        _queue = wgpuDeviceGetQueue( _device );
        return _queue != nullptr;
    }

    bool WebGPURHIDevice::createDefaultResources()
    {
        // 정적 샘플러 세트 s9..s15(서술은 RHIStaticSamplerDesc.h 의 표). WebGPU 에 테두리 주소가 없어 Border 는 끝 고정이다(테두리 색 0 대신 끝 텍셀).
        constexpr auto kArrAddress = makeKeyedEnumTable<RHISamplerAddress, WGPUAddressMode>( {
            {  RHISamplerAddress::Wrap,       WGPUAddressMode_Repeat},
            { RHISamplerAddress::Clamp,  WGPUAddressMode_ClampToEdge},
            {RHISamplerAddress::Mirror, WGPUAddressMode_MirrorRepeat},
            {RHISamplerAddress::Border,  WGPUAddressMode_ClampToEdge},
        } );
        for ( uint32 samplerIndex = 0; samplerIndex < shaderslot::kStaticSamplerArrayCount; ++samplerIndex )
        {
            const RHIStaticSamplerDesc& staticSampler = RHIStaticSamplerDesc::get( samplerIndex );
            const bool                  bPoint        = staticSampler._filter == RHISamplerFilter::Point;
            WGPUSamplerDescriptor       samplerDesc{};
            samplerDesc.addressModeU        = kArrAddress[staticSampler._address];
            samplerDesc.addressModeV        = kArrAddress[staticSampler._address];
            samplerDesc.addressModeW        = kArrAddress[staticSampler._address];
            samplerDesc.magFilter           = bPoint ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
            samplerDesc.minFilter           = samplerDesc.magFilter;
            samplerDesc.mipmapFilter        = bPoint ? WGPUMipmapFilterMode_Nearest : WGPUMipmapFilterMode_Linear;
            samplerDesc.lodMinClamp         = 0.0f;
            samplerDesc.lodMaxClamp         = 32.0f;
            samplerDesc.maxAnisotropy       = staticSampler._maxAnisotropy;
            _arrStaticSampler[samplerIndex] = wgpuDeviceCreateSampler( _device, &samplerDesc );
            if ( _arrStaticSampler[samplerIndex] == nullptr )
                return false;
        }
        // 빈 슬롯 — 바인드 그룹은 셰이더가 쓰는 모든 번호에 자원이 있어야 한다. 엔진이 걸지 않은 칸은 1x1 검정 · 0 버퍼다(DX11 · GL 의 빈 슬롯이 읽는 값).
        WGPUTextureDescriptor textureDesc{};
        textureDesc.usage         = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        textureDesc.dimension     = WGPUTextureDimension_2D;
        textureDesc.size          = WGPUExtent3D{ 1, 1, 1 };
        textureDesc.format        = WGPUTextureFormat_RGBA8Unorm;
        textureDesc.mipLevelCount = 1;
        textureDesc.sampleCount   = 1;
        _defaultTexture           = wgpuDeviceCreateTexture( _device, &textureDesc );
        _defaultTextureView       = _defaultTexture != nullptr ? wgpuTextureCreateView( _defaultTexture, nullptr ) : nullptr;
        WGPUBufferDescriptor bufferDesc{};
        bufferDesc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        bufferDesc.size  = WebGPURHIDeviceInternal::kDefaultBufferBytes;
        _defaultBuffer   = wgpuDeviceCreateBuffer( _device, &bufferDesc );
        return _defaultTextureView != nullptr && _defaultBuffer != nullptr && createDepthCopyPipeline(); // 새 버퍼 · 텍스처는 0 으로 시작한다(명세)
    }

    bool WebGPURHIDevice::createDepthCopyPipeline()
    {
        WGPUShaderSourceWGSL source{};
        source.chain.sType = WGPUSType_ShaderSourceWGSL;
        source.code        = WebGPURHIUtil::toStringView( WebGPURHIDeviceInternal::kDepthCopyWGSL );
        WGPUShaderModuleDescriptor moduleDesc{};
        moduleDesc.nextInChain        = &source.chain;
        moduleDesc.label              = WebGPURHIUtil::toStringView( "SW Depth Sample Copy" );
        const WGPUShaderModule module = wgpuDeviceCreateShaderModule( _device, &moduleDesc );
        if ( module == nullptr )
            return false;
        WGPUColorTargetState target{};
        target.format    = WGPUTextureFormat_R32Float;
        target.writeMask = WGPUColorWriteMask_All;
        WGPUFragmentState fragment{};
        fragment.module      = module;
        fragment.entryPoint  = WebGPURHIUtil::toStringView( "fsMain" );
        fragment.targetCount = 1;
        fragment.targets     = &target;
        WGPURenderPipelineDescriptor pipelineDesc{};
        pipelineDesc.label              = WebGPURHIUtil::toStringView( "SW Depth Sample Copy" );
        pipelineDesc.layout             = nullptr; // 자동 레이아웃 — 그룹 0 은 깊이 텍스처 하나(sampleType depth)
        pipelineDesc.vertex.module      = module;
        pipelineDesc.vertex.entryPoint  = WebGPURHIUtil::toStringView( "vsMain" );
        pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        pipelineDesc.primitive.cullMode = WGPUCullMode_None;
        pipelineDesc.multisample.count  = 1;
        pipelineDesc.multisample.mask   = MathUtil::kMaxUInt32;
        pipelineDesc.fragment           = &fragment;
        _depthCopyPipeline              = wgpuDeviceCreateRenderPipeline( _device, &pipelineDesc );
        wgpuShaderModuleRelease( module );
        if ( _depthCopyPipeline == nullptr )
            return false;
        _depthCopyGroupLayout = wgpuRenderPipelineGetBindGroupLayout( _depthCopyPipeline, 0 );
        return _depthCopyGroupLayout != nullptr;
    }

    // 길이 유지(긴 함수 정리 기준): 사본 텍스처 · 샘플 뷰 · 면마다의 (첨부 뷰, 깊이 뷰, 그룹) 셋을 한 자리에서 짓는다 — 나누면 같은 면 설명을 세 번 넘긴다.
    bool WebGPURHIDevice::createDepthSampleCopy( WebGPUTextureRecord& record )
    {
        const uint32          layers = MathUtil::max( record._desc._arraySize, 1u );
        WGPUTextureDescriptor copyDesc{};
        copyDesc.label             = WebGPURHIUtil::toStringView( "SW Depth Sample Copy" );
        copyDesc.usage             = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
        copyDesc.dimension         = WGPUTextureDimension_2D;
        copyDesc.size              = WGPUExtent3D{ record._desc._width, record._desc._height, layers };
        copyDesc.format            = WGPUTextureFormat_R32Float;
        copyDesc.mipLevelCount     = 1; // 깊이 밉은 사본에 옮기지 않는다 — 엔진의 깊이 텍스처는 밉 하나다(HZB 는 따로 만든 실수 텍스처다)
        copyDesc.sampleCount       = 1;
        record._depthSampleTexture = wgpuDeviceCreateTexture( _device, &copyDesc );
        if ( record._depthSampleTexture == nullptr )
            return false;
        WGPUTextureViewDescriptor sampleDesc{};
        sampleDesc.format          = WGPUTextureFormat_R32Float;
        sampleDesc.dimension       = record._desc._dimension == RHITextureDimension::TextureCube ? WGPUTextureViewDimension_Cube
                                                                                                 : ( record._desc._dimension == RHITextureDimension::Texture2DArray ? WGPUTextureViewDimension_2DArray
                                                                                                                                                                    : WGPUTextureViewDimension_2D );
        sampleDesc.baseMipLevel    = 0;
        sampleDesc.mipLevelCount   = 1;
        sampleDesc.baseArrayLayer  = 0;
        sampleDesc.arrayLayerCount = layers;
        sampleDesc.aspect          = WGPUTextureAspect_All;
        if ( record._sampleView != nullptr )
            wgpuTextureViewRelease( record._sampleView ); // 깊이 측면 샘플 뷰는 셰이더가 실수로 읽을 수 없다 — 사본의 뷰로 바꾼다
        record._sampleView = wgpuTextureCreateView( record._depthSampleTexture, &sampleDesc );
        for ( uint32 layer = 0; layer < layers; ++layer )
        {
            WGPUTextureViewDescriptor targetDesc{};
            targetDesc.format          = WGPUTextureFormat_R32Float;
            targetDesc.dimension       = WGPUTextureViewDimension_2D;
            targetDesc.mipLevelCount   = 1;
            targetDesc.baseArrayLayer  = layer;
            targetDesc.arrayLayerCount = 1;
            targetDesc.aspect          = WGPUTextureAspect_All;
            record._listDepthCopyTarget.push_back( wgpuTextureCreateView( record._depthSampleTexture, &targetDesc ) );
            WGPUTextureViewDescriptor readDesc{};
            readDesc.format                = record._wgpuFormat;
            readDesc.dimension             = WGPUTextureViewDimension_2D;
            readDesc.mipLevelCount         = 1;
            readDesc.baseArrayLayer        = layer;
            readDesc.arrayLayerCount       = 1;
            readDesc.aspect                = WGPUTextureAspect_DepthOnly;
            const WGPUTextureView readView = wgpuTextureCreateView( record._texture, &readDesc );
            record._listDepthReadView.push_back( readView );
            WGPUBindGroupEntry entry{};
            entry.binding     = 0;
            entry.textureView = readView;
            WGPUBindGroupDescriptor groupDesc{};
            groupDesc.layout     = _depthCopyGroupLayout;
            groupDesc.entryCount = 1;
            groupDesc.entries    = &entry;
            record._listDepthCopyGroup.push_back( readView != nullptr ? wgpuDeviceCreateBindGroup( _device, &groupDesc ) : nullptr );
            if ( record._listDepthCopyTarget.back() == nullptr || record._listDepthCopyGroup.back() == nullptr )
                return false;
        }
        return record._sampleView != nullptr;
    }

    void WebGPURHIDevice::encodeDepthSampleCopy( WGPUCommandEncoder encoder, WebGPUTextureRecord& record )
    {
        // 깊이를 다시 쓰지 않았으면 사본이 최신이다 — 옮기지 않는다(그림자 맵을 여러 패스가 읽거나 깊이를 쓰지 않은 프레임).
        if ( record._depthCopySourceWriteCount == record._depthWriteCount )
            return;
        for ( size_t layer = 0; layer < record._listDepthCopyGroup.size(); ++layer )
        {
            WGPURenderPassColorAttachment color{};
            color.view       = record._listDepthCopyTarget[layer];
            color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
            color.loadOp     = WGPULoadOp_Clear; // 화면 전체를 덮는다 — 앞 내용을 읽지 않는다(타일 GPU 는 불러오기를 건너뛴다)
            color.storeOp    = WGPUStoreOp_Store;
            color.clearValue = WGPUColor{ 0.0, 0.0, 0.0, 0.0 };
            WGPURenderPassDescriptor passDesc{};
            passDesc.label                   = WebGPURHIUtil::toStringView( "SW Depth Sample Copy" );
            passDesc.colorAttachmentCount    = 1;
            passDesc.colorAttachments        = &color;
            const WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass( encoder, &passDesc );
            if ( pass == nullptr )
                return;
            wgpuRenderPassEncoderSetPipeline( pass, _depthCopyPipeline );
            wgpuRenderPassEncoderSetBindGroup( pass, 0, record._listDepthCopyGroup[layer], 0, nullptr );
            wgpuRenderPassEncoderDraw( pass, 3, 1, 0, 0 );
            wgpuRenderPassEncoderEnd( pass );
            wgpuRenderPassEncoderRelease( pass );
        }
        record._depthCopySourceWriteCount = record._depthWriteCount;
    }

    void WebGPURHIDevice::releaseDepthSampleCopy( WebGPUTextureRecord& record )
    {
        if ( record._depthSampleTexture == nullptr )
            return;
        const WGPUTexture       copy      = record._depthSampleTexture;
        vector<WGPUTextureView> listView  = std::move( record._listDepthCopyTarget );
        vector<WGPUTextureView> listRead  = std::move( record._listDepthReadView );
        vector<WGPUBindGroup>   listGroup = std::move( record._listDepthCopyGroup );
        record._depthSampleTexture        = nullptr;
        enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [copy, listView, listRead, listGroup]()
        {
            for ( const WGPUBindGroup group : listGroup )
            {
                if ( group != nullptr )
                    wgpuBindGroupRelease( group );
            }
            for ( const WGPUTextureView view : listRead )
            {
                if ( view != nullptr )
                    wgpuTextureViewRelease( view );
            }
            for ( const WGPUTextureView view : listView )
            {
                if ( view != nullptr )
                    wgpuTextureViewRelease( view );
            }
            wgpuTextureDestroy( copy );
            wgpuTextureRelease( copy );
        } ) );
    }

    // ------------------------------------------------------------------------------
    // 타임스탬프
    // ------------------------------------------------------------------------------
    uint32 WebGPURHIDevice::getTimestampSlotCount() const
    {
        const bool bReady = _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampQuerySet != nullptr;
        return bReady ? constant::render::kMaxGPUTimestampSlot : 0u;
    }

    void WebGPURHIDevice::ensureTimestampQuerySet()
    {
        const bool bNotNeeded = _bTimestampQuery == SW_FALSE || _timestampQuerySet != nullptr || _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE;
        if ( bNotNeeded )
            return;
        WGPUQuerySetDescriptor queryDesc{};
        queryDesc.label    = WebGPURHIUtil::toStringView( "SW GPU Timestamps" );
        queryDesc.type     = WGPUQueryType_Timestamp;
        queryDesc.count    = constant::render::kMaxGPUTimestampSlot;
        _timestampQuerySet = wgpuDeviceCreateQuerySet( _device, &queryDesc );
        WGPUBufferDescriptor resolveDesc{};
        resolveDesc.label       = WebGPURHIUtil::toStringView( "SW Timestamp Resolve" );
        resolveDesc.usage       = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc;
        resolveDesc.size        = WebGPURHIDeviceInternal::kTimestampBytes;
        _timestampResolveBuffer = wgpuDeviceCreateBuffer( _device, &resolveDesc );
        for ( WebGPUTimestampReadback& readback : _arrTimestampReadback )
        {
            WGPUBufferDescriptor readDesc{};
            readDesc.label   = WebGPURHIUtil::toStringView( "SW Timestamp Readback" );
            readDesc.usage   = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
            readDesc.size    = WebGPURHIDeviceInternal::kTimestampBytes;
            readback._buffer = wgpuDeviceCreateBuffer( _device, &readDesc );
        }
        if ( _timestampQuerySet == nullptr || _timestampResolveBuffer == nullptr )
            SW_LOG_ERROR_ID( "WebGPU.TimestampQuerySetFailed", "WebGPU: the timestamp query set or its resolve buffer could not be created - GPU pass times stay empty" );
    }

    void WebGPURHIDevice::writeTimestampSlot( WGPUCommandEncoder encoder, uint32 slotIndex )
    {
        const bool bCannotWrite = encoder == nullptr || _timestampQuerySet == nullptr || slotIndex >= constant::render::kMaxGPUTimestampSlot ||
                                  _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE;
        if ( bCannotWrite )
            return;
        // WebGPU 는 패스 경계에서만 시각을 적는다(인코더의 writeTimestamp 는 명세에서 빠졌다) — 빈 계산 패스의 시작 시각을 이 칸에 적는다.
        // https://www.w3.org/TR/webgpu/#dom-gpucomputepassdescriptor-timestampwrites
        WGPUPassTimestampWrites writes{};
        writes.querySet                  = _timestampQuerySet;
        writes.beginningOfPassWriteIndex = slotIndex;
        writes.endOfPassWriteIndex       = WGPU_QUERY_SET_INDEX_UNDEFINED;
        WGPUComputePassDescriptor passDesc{};
        passDesc.timestampWrites          = &writes;
        const WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass( encoder, &passDesc );
        if ( pass == nullptr )
            return;
        wgpuComputePassEncoderEnd( pass );
        wgpuComputePassEncoderRelease( pass );
        _timestampRing.markWritten( slotIndex );
    }

    void WebGPURHIDevice::resolveTimestamps()
    {
        const uint32               ringSlot = _frameFenceRing.getRecordingSlot();
        const GPUTimestampSlotMask mask     = _timestampRing.closeFrame( ringSlot );
        WebGPUTimestampReadback&   readback = _arrTimestampReadback[ringSlot];
        readback._bQueued                   = SW_FALSE;
        const bool bNoResolve               = mask.any() == false || _timestampQuerySet == nullptr || _timestampResolveBuffer == nullptr || readback._buffer == nullptr ||
                                _frameEncoder == nullptr;
        if ( bNoResolve )
            return;
        // 이 칸의 앞 프레임은 끝났고 그 결과는 beginFrame 이 읽었다(`collectTimestampReadback`) — 버퍼가 비어 있다.
        wgpuCommandEncoderResolveQuerySet( _frameEncoder, _timestampQuerySet, 0, constant::render::kMaxGPUTimestampSlot, _timestampResolveBuffer, 0 );
        wgpuCommandEncoderCopyBufferToBuffer( _frameEncoder, _timestampResolveBuffer, 0, readback._buffer, 0, WebGPURHIDeviceInternal::kTimestampBytes );
        readback._bQueued = SW_TRUE;
    }

    void WebGPURHIDevice::mapTimestampReadback( WebGPUFrameFence* pFence )
    {
        WebGPUTimestampReadback& readback = _arrTimestampReadback[_frameFenceRing.getRecordingSlot()];
        if ( readback._bQueued == SW_FALSE )
            return;
        readback._bMapped.store( SW_FALSE, std::memory_order_release );
        // 매핑을 그 프레임 완료에 넣는다 — 칸을 다시 쓸 때(beginFrame) 매핑이 끝나 있다.
        pFence->_pendingMapCount.fetch_add( 1, std::memory_order_acq_rel );
        WGPUBufferMapCallbackInfo mapInfo{};
        mapInfo.mode      = WGPUCallbackMode_AllowSpontaneous;
        mapInfo.callback  = &WebGPURHIDevice::onTimestampMapped;
        mapInfo.userdata1 = pFence;
        mapInfo.userdata2 = &readback;
        pFence->_listMapFuture.push_back( wgpuBufferMapAsync( readback._buffer, WGPUMapMode_Read, 0, WebGPURHIDeviceInternal::kTimestampBytes, mapInfo ) );
    }

    void WebGPURHIDevice::onTimestampMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        WebGPUFrameFence* const        pFence    = static_cast<WebGPUFrameFence*>( pUserdata1 );
        WebGPUTimestampReadback* const pReadback = static_cast<WebGPUTimestampReadback*>( pUserdata2 );
        if ( status != WGPUMapAsyncStatus_Success )
            SW_LOG_ERROR_ONCE_ID( "WebGPU.TimestampMapFailed", "WebGPU: timestamp readback mapping failed: %#", WebGPURHIUtil::fromStringView( message ) );
        pReadback->_bMapped.store( status == WGPUMapAsyncStatus_Success ? SW_TRUE : SW_FALSE, std::memory_order_release );
        pFence->_pendingMapCount.fetch_sub( 1, std::memory_order_acq_rel );
    }

    void WebGPURHIDevice::collectTimestampReadback( uint32 ringSlot )
    {
        WebGPUTimestampReadback& readback = _arrTimestampReadback[ringSlot];
        _timestampFrame._listMicro.clear(); // 읽을 것이 없는 프레임은 비운다(다른 네 백엔드와 같다) — 남기면 지난 값이 새 표본으로 다시 나간다
        if ( readback._bQueued != SW_FALSE && readback._bMapped.load( std::memory_order_acquire ) != SW_FALSE )
        {
            // 값은 나노초다(명세) — 틱 하나 = 1 ns. 적지 않은 칸은 `RHITimestampFrame::resolve` 가 음수로 둔다(마스크).
            const uint64* const pTick = static_cast<const uint64*>( wgpuBufferGetConstMappedRange( readback._buffer, 0, WebGPURHIDeviceInternal::kTimestampBytes ) );
            if ( pTick != nullptr )
                (void)RHITimestampFrame::resolve( pTick, _timestampRing.getSlotMask( ringSlot ), _timestampRing.getComputeQueueMask( ringSlot ), 1.0, _timestampFrame );
            wgpuBufferUnmap( readback._buffer );
        }
        readback._bQueued = SW_FALSE;
        readback._bMapped.store( SW_FALSE, std::memory_order_release );
        _timestampRing.beginFrame( ringSlot );
    }

    bool WebGPURHIDevice::initializeInternal( const RHIDeviceDesc& deviceDesc )
    {
        const RHISwapChainDesc&       desc                 = deviceDesc._swapChain;
        const WGPUInstanceFeatureName arrInstanceFeature[] = { WGPUInstanceFeatureName_TimedWaitAny }; // 어댑터 · 장치 요청을 기다린다(`waitForFuture`)
        WGPUInstanceDescriptor        instanceDesc{};
        instanceDesc.requiredFeatureCount = SW_COUNT_OF( arrInstanceFeature );
        instanceDesc.requiredFeatures     = arrInstanceFeature;
        _instance                         = wgpuCreateInstance( &instanceDesc );
        if ( _instance == nullptr )
        {
            SW_LOG_ERROR_ID( "WebGPU.NoInstance", "WebGPU: wgpuCreateInstance failed (navigator.gpu missing?)" );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        markInitPhase( "instance" );
        if ( createDeviceInternal( deviceDesc ) == false )
            return false;
        markInitPhase( "device" );
        if ( _swapChain.createSurface( _instance, _adapter, desc ) == false || _swapChain.configure( _device, desc._extent, desc._bVSync ) == false )
            return false;
        markInitPhase( "swapchain" );
        if ( createDefaultResources() == false )
        {
            SW_LOG_ERROR_ID( "WebGPU.DefaultResourcesFailed", "WebGPU: static samplers or default slot resources could not be created" );
            return false;
        }
        getMemoryTracker().setSizeBasis( RHIMemorySizeBasis::Logical ); // 할당 크기를 물을 API 가 없다
        _frameStreamContext = make_unique<WebGPURHICommandContext>( this, false );
        _bInitialized       = SW_TRUE;
        markInitPhase( "resources" );
        SW_LOG_INFO_ID( "WebGPU.Initialized", "WebGPU RHI initialized (%#x%#, BC %#, ASTC %#, ETC2 %#, rg16snorm %#, depth32-stencil8 %#)", desc._extent._width, desc._extent._height,
                        static_cast<uint32>( _bTextureBC ), static_cast<uint32>( _bTextureASTC ), static_cast<uint32>( _bTextureETC2 ), static_cast<uint32>( _bTextureFormatsTier1 ),
                        static_cast<uint32>( _bDepth32Stencil8 ) );
        return true;
    }

    void WebGPURHIDevice::shutdownInternal()
    {
        // GPU 는 종료 2단계(waitIdle)에서 쉬었다 — 남은 해제는 모두 비었다. 장치 객체를 놓는다.
        abandonReleases();
        for ( WebGPUFrameFence& fence : _arrFrameFence )
        {
            fence.clear();
        }
        _frameFenceRing.reset();
        _bindGroupCache.clear();
        for ( WebGPUTimestampReadback& readback : _arrTimestampReadback )
        {
            if ( readback._buffer != nullptr )
                wgpuBufferRelease( readback._buffer );
            readback._buffer  = nullptr;
            readback._bQueued = SW_FALSE;
            readback._bMapped.store( SW_FALSE, std::memory_order_release );
        }
        _timestampRing.reset();
        if ( _timestampResolveBuffer != nullptr )
            wgpuBufferRelease( _timestampResolveBuffer );
        if ( _timestampQuerySet != nullptr )
            wgpuQuerySetRelease( _timestampQuerySet );
        _timestampResolveBuffer = nullptr;
        _timestampQuerySet      = nullptr;
        if ( _depthCopyGroupLayout != nullptr )
            wgpuBindGroupLayoutRelease( _depthCopyGroupLayout );
        if ( _depthCopyPipeline != nullptr )
            wgpuRenderPipelineRelease( _depthCopyPipeline );
        _depthCopyGroupLayout = nullptr;
        _depthCopyPipeline    = nullptr;
        for ( ConstantRing& ring : _listConstantRing )
        {
            if ( ring._buffer != nullptr )
                wgpuBufferRelease( ring._buffer );
        }
        _listConstantRing.clear();
        for ( WGPUSampler& sampler : _arrStaticSampler )
        {
            if ( sampler != nullptr )
                wgpuSamplerRelease( sampler );
            sampler = nullptr;
        }
        if ( _defaultTextureView != nullptr )
            wgpuTextureViewRelease( _defaultTextureView );
        if ( _defaultTexture != nullptr )
            wgpuTextureRelease( _defaultTexture );
        if ( _defaultBuffer != nullptr )
            wgpuBufferRelease( _defaultBuffer );
        _defaultTextureView = nullptr;
        _defaultTexture     = nullptr;
        _defaultBuffer      = nullptr;
        _windowSwapChains.clear();
        _swapChain.destroy();
        if ( _queue != nullptr )
            wgpuQueueRelease( _queue );
        if ( _device != nullptr )
            wgpuDeviceRelease( _device );
        if ( _adapter != nullptr )
            wgpuAdapterRelease( _adapter );
        if ( _instance != nullptr )
            wgpuInstanceRelease( _instance );
        _queue        = nullptr;
        _device       = nullptr;
        _adapter      = nullptr;
        _instance     = nullptr;
        _bInitialized = SW_FALSE;
        // 전송 표지 · 읽기 결과 표는 인스턴스를 놓은 뒤에 비운다. 아직 오지 않은 콜백(AllowSpontaneous)은 인스턴스가 사라질 때 CallbackCancelled 로 오고,
        // 그 userdata 가 이 표지다. https://webgpu-native.github.io/webgpu-headers/Asynchronous-Operations.html
        _transferQueue.retireAll( []( unique_ptr<WebGPUTransferFence>& probe )
        { (void)probe; } );
        _readbackTable.clear();
    }

    void WebGPURHIDevice::detachCommandRecordingInternal()
    {
        _frameStreamContext.reset();
        _liveCommandLists.detachAll();
    }

    void WebGPURHIDevice::registerCommandList( WebGPURHICommandContext* pList )
    {
        _liveCommandLists.add( pList );
    }

    void WebGPURHIDevice::unregisterCommandList( WebGPURHICommandContext* pList )
    {
        _liveCommandLists.remove( pList );
    }

    bool WebGPURHIDevice::resizeInternal( RHILogicalExtent extent )
    {
        // 표면 구성은 GPU 를 기다리지 않는다. 앞 프레임이 쓰던 표면 텍스처는 구현이 끝날 때까지 살린다(명세).
        // shortcut: 구성이 실패해도 참이다 — `configure` 가 실패 전에 새 크기를 적어 되돌릴 옛 상태가 없고, 표면 없는 실행도 거짓을 낸다. 구성이 실패 때 옛 크기를 지키게 되면 그 값을 돌려준다.
        (void)_swapChain.configure( _device, extent, isVSyncEnabled() );
        return true;
    }

    void WebGPURHIDevice::applyVSyncInternal()
    {
        (void)_swapChain.configure( _device, _swapChain.getLogicalExtent(), isVSyncEnabled() );
    }

    // ------------------------------------------------------------------------------
    // 능력 · 형식
    // ------------------------------------------------------------------------------
    RHICapabilities WebGPURHIDevice::getCapabilities() const
    {
        RHICapabilities caps = RHIStaticCapabilities::makeWebGPUCapabilities();
        // 장치 전에는 정적 표(명세 기본 한도)다. 장치는 어댑터 최대를 그대로 요구해 만들었으니(`initializeInternal`) 한도가 `_limits` 와 같다.
        if ( _device == nullptr )
            return caps;
        // 버퍼 묶기 한도는 GPUSize64 다(https://www.w3.org/TR/webgpu/#limits). 버퍼 크기가 32 비트라 그 안으로 자른다.
        constexpr uint64 kUInt32Max               = ~uint32{ 0 };
        caps._limits._maxComputeSharedMemoryBytes = _limits.maxComputeWorkgroupStorageSize;
        caps._limits._maxConstantBufferBytes      = static_cast<uint32>( MathUtil::min( static_cast<uint64>( _limits.maxUniformBufferBindingSize ), kUInt32Max ) );
        caps._limits._maxStorageBufferBytes       = static_cast<uint32>( MathUtil::min( static_cast<uint64>( _limits.maxStorageBufferBindingSize ), kUInt32Max ) );
        caps._limits._maxTextureDimension2D       = _limits.maxTextureDimension2D;
        caps._limits._maxTextureArrayLayers       = _limits.maxTextureArrayLayers;
        return caps;
    }

    WGPUTextureFormat WebGPURHIDevice::toTextureFormat( RHIFormat format ) const
    {
        if ( format == RHIFormat::R16G16_SNORM && _bTextureFormatsTier1 == SW_FALSE )
            return WGPUTextureFormat_RG16Float; // 셰이더는 `.rg` 를 [-1, 1] 실수로 읽는다 — 값이 같다(정밀도는 반정밀 실수)
        if ( format == RHIFormat::D24_UNORM_S8_UINT && _bDepth32Stencil8 != SW_FALSE )
            return WGPUTextureFormat_Depth32FloatStencil8; // 깊이를 되읽을 수 있다(depth24plus 는 복사 원본이 될 수 없다)
        const WebGPURHIUtil::TextureFormatRow& row = WebGPURHIUtil::findTextureFormatRow( format );
        if ( row._requiredFeature == WGPUFeatureName_TextureCompressionBC && _bTextureBC == SW_FALSE )
            return WGPUTextureFormat_Undefined;
        if ( row._requiredFeature == WGPUFeatureName_TextureCompressionASTC && _bTextureASTC == SW_FALSE )
            return WGPUTextureFormat_Undefined;
        if ( row._requiredFeature == WGPUFeatureName_TextureCompressionETC2 && _bTextureETC2 == SW_FALSE )
            return WGPUTextureFormat_Undefined;
        return row._wgpuFormat;
    }

    bool WebGPURHIDevice::supportsTextureFormat( RHIFormat format ) const
    {
        return toTextureFormat( format ) != WGPUTextureFormat_Undefined;
    }

    bool WebGPURHIDevice::isBindlessIndexLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        const WebGPUBindlessTable&         table = space == RHIBindlessIndexSpace::Texture ? _textureTable : _bufferTable;
        return table.isLive( index );
    }

    WebGPUBindlessEntry WebGPURHIDevice::findBindless( const WebGPUBindlessTable& table, RHIDescriptorIndex index ) const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        return table.get( index );
    }

    uint64 WebGPURHIDevice::findBindlessChangeSerial() const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        // 넷 다 오르기만 해 합이 같으면 넷 다 같다
        return _textureTable.getChangeSerial() + _bufferTable.getChangeSerial() + _uavTable.getChangeSerial() + _resourceDestroySerial;
    }

    IRHICommandContext* WebGPURHIDevice::getFrameStreamContext()
    {
        return _frameStreamContext.get();
    }

    void* WebGPURHIDevice::getNativeTexturePointer( RHITextureHandle texture ) const
    {
        const WebGPUTextureRecord* const pRecord = findTexture( texture );
        return pRecord != nullptr ? pRecord->_sampleView : nullptr;
    }

    bool WebGPURHIDevice::queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget )
    {
        (void)outBudget; // WebGPU 는 메모리 예산을 알려 주지 않는다(브라우저가 숨긴다) — 모든 칸이 "모름" 이다
        return false;
    }

    // ------------------------------------------------------------------------------
    // 커맨드 리스트 · 제출
    // ------------------------------------------------------------------------------
    unique_ptr<IRHICommandList> WebGPURHIDevice::createCommandList()
    {
        return make_unique<WebGPURHICommandContext>( this, true );
    }

    void WebGPURHIDevice::openFrameEncoder()
    {
        if ( _frameEncoder != nullptr || _device == nullptr )
            return;
        WGPUCommandEncoderDescriptor desc{};
        desc.label         = WebGPURHIUtil::toStringView( "SW Frame" );
        _frameEncoder      = wgpuDeviceCreateCommandEncoder( _device, &desc );
        _bFrameEncoderUsed = SW_FALSE;
    }

    void WebGPURHIDevice::submitRecordedBeforeQueueWrite()
    {
        // 렌더 스레드 밖의 갱신은 공통 입구가 다음 beginFrame 으로 미룬다(`IRHIDevice::routeBufferUpload`). 여기 오는 스레드는 프레임 스트림을 기록하는 스레드다.
        assumeRenderThreadRole();
        const bool bNothingRecorded = _frameEncoder == nullptr || ( _bFrameEncoderUsed == SW_FALSE && _listPendingCommandBuffer.empty() );
        if ( bNothingRecorded )
            return;
        // 큐 쓰기 순서를 맞추려면 앞 기록을 내야 하고, 패스 인코더가 열린 명령 인코더는 finish 할 수 없다. 그래서 열어 둔 패스는 복사로 끊긴 묶음으로 센다.
        if ( _frameStreamContext != nullptr )
            _frameStreamContext->endRenderPassForCopy();
        closeFrameEncoder();
        submitPending();
        openFrameEncoder();
    }

    void WebGPURHIDevice::closeFrameEncoder()
    {
        if ( _frameEncoder == nullptr )
            return;
        if ( _frameStreamContext != nullptr )
        {
            _frameStreamContext->endRenderPass(); // 열어 둔 렌더 패스 인코더도 finish 앞에서 닫는다(DX12 · Vulkan 의 세그먼트 자르기와 같다)
            _frameStreamContext->endComputePass();
        }
        WGPUCommandBufferDescriptor desc{};
        _listPendingCommandBuffer.push_back( wgpuCommandEncoderFinish( _frameEncoder, &desc ) );
        wgpuCommandEncoderRelease( _frameEncoder );
        _frameEncoder = nullptr;
    }

    void WebGPURHIDevice::submitPending()
    {
        if ( _activeRingIndex < _listConstantRing.size() )
        {
            // 이 제출이 읽는 상수 칸을 먼저 올린다 — 큐 쓰기는 뒤 제출보다 앞에 실행된다(명세).
            ConstantRing& ring = _listConstantRing[_activeRingIndex];
            if ( ring._used > ring._uploaded )
            {
                wgpuQueueWriteBuffer( _queue, ring._buffer, ring._uploaded, ring._staging.data() + ring._uploaded, ring._used - ring._uploaded );
                ring._uploaded = ring._used;
            }
        }
        if ( _listPendingCommandBuffer.empty() )
            return;
        wgpuQueueSubmit( _queue, _listPendingCommandBuffer.size(), _listPendingCommandBuffer.data() );
        for ( const WGPUCommandBuffer buffer : _listPendingCommandBuffer )
        {
            wgpuCommandBufferRelease( buffer );
        }
        _listPendingCommandBuffer.clear();
    }

    void WebGPURHIDevice::executeCommandListInternal( IRHICommandList* pCmdList )
    {
        WebGPURHICommandContext* const pList = static_cast<WebGPURHICommandContext*>( pCmdList );
        if ( pList == nullptr )
            return;
        // [지금까지의 세그먼트][이 리스트][새 세그먼트] — 같은 큐의 제출 순서가 곧 실행 순서다(DX12 · Vulkan 과 같다).
        closeFrameEncoder();
        const WGPUCommandBuffer commands = pList->takeFinishedCommandBuffer();
        if ( commands != nullptr )
            _listPendingCommandBuffer.push_back( commands );
        else
            reportCommandListDropped( "the list holds no finished command buffer" );
        if ( _bImmediateSubmit != SW_FALSE )
            submitPending();
        openFrameEncoder();
    }

    void WebGPURHIDevice::executeCommandListImmediateInternal( IRHICommandList* pCmdList )
    {
        WebGPURHICommandContext* const pList    = static_cast<WebGPURHICommandContext*>( pCmdList );
        const WGPUCommandBuffer        commands = pList != nullptr ? pList->takeFinishedCommandBuffer() : nullptr;
        if ( commands == nullptr )
            return;
        _listPendingCommandBuffer.push_back( commands );
        submitPending();
    }

    void WebGPURHIDevice::allocateConstantSlice( const void* pData, uint32 size, uint64 bindBytes, WGPUBuffer& outBuffer, uint64& outOffset )
    {
        // 리스트 컨텍스트도 이 링을 잠금 없이 고친다. 병렬 기록이 없는 계약(위 static_assert)을 Debug 에서 스레드로 확인한다.
        assumeRenderThreadRole();
        const uint64 stride  = WebGPUConstantRingPolicy::getSliceStride( size, bindBytes );
        const bool   bNoRoom = _activeRingIndex >= _listConstantRing.size() || _listConstantRing[_activeRingIndex]._used + stride > _listConstantRing[_activeRingIndex]._capacity;
        if ( bNoRoom )
            selectConstantRing( stride );
        ConstantRing& ring = _listConstantRing[_activeRingIndex];
        Memory::copy( ring._staging.data() + ring._used, pData, size );
        Memory::set( ring._staging.data() + ring._used + size, 0, static_cast<size_t>( stride - size ) ); // 갱신하지 않은 꼬리는 0 — 링의 지난 값이 새지 않는다
        outBuffer = ring._buffer;
        outOffset = ring._used;
        ring._used += stride;
        ring._retireSerial = getFrameSerial();
    }

    void WebGPURHIDevice::selectConstantRing( uint64 stride )
    {
        using Policy = WebGPUConstantRingPolicy;
        // 떠나는 링에 담은 칸을 올린다. 그 칸을 읽는 기록은 이 제출에 든다.
        if ( _activeRingIndex < _listConstantRing.size() )
            submitPending();
        const uint32 reusable = Policy::findReusableRing( _listConstantRing, _frameFenceRing.getCompletedSerial(), stride );
        if ( reusable < _listConstantRing.size() )
        {
            _listConstantRing[reusable].rewind();
            _activeRingIndex = reusable;
            return;
        }
        if ( _listConstantRing.size() >= Policy::kMaxRingCount )
            reportFatalError( "WebGPU: constant ring limit reached (%# rings) - per-frame constants do not fit in flight", Policy::kMaxRingCount );
        appendConstantRing( MathUtil::max( Policy::kRingBytes, stride ) );
    }

    void WebGPURHIDevice::appendConstantRing( uint64 capacity )
    {
        ConstantRing         ring{};
        WGPUBufferDescriptor desc{};
        desc.label     = WebGPURHIUtil::toStringView( "SW Constant Ring" );
        desc.usage     = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        desc.size      = capacity;
        ring._buffer   = wgpuDeviceCreateBuffer( _device, &desc );
        ring._capacity = capacity;
        ring._staging.resize( static_cast<size_t>( capacity ) );
        ring._retireSerial = getFrameSerial();
        _listConstantRing.push_back( std::move( ring ) );
        _activeRingIndex = static_cast<uint32>( _listConstantRing.size() - 1 );
    }

    // ------------------------------------------------------------------------------
    // 프레임
    // ------------------------------------------------------------------------------
#if !defined( SW_SHIPPING )
    void WebGPURHIDevice::collectBindlessOccupancy( RHIBindlessSpaceOccupancy& out ) const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        out.addReadRegistry( _textureTable.getOccupancy() );
        out.addReadRegistry( _bufferTable.getOccupancy() );
        out.addUAVRegistry( _uavTable.getOccupancy() );
    }
#endif

    void WebGPURHIDevice::beginFrameInternal()
    {
        processCompletions();
        if ( isDeviceLost() )
            return;
        // 앞서가기 상한(`IRHIDevice` 계약): 이 칸을 앞 프레임이 아직 쓰면 그 프레임을 기다린다. 기다리지 않으면 상수 링 · 프레임 완료가 GPU 가 뒤처진 만큼 자란다.
        // 브라우저도 같은 대기다 — 프레임은 `main` 의 promising 스택에서 돌아 `wgpuInstanceWaitAny` 가 JSPI 로 이벤트 루프에 양보한다(`waitForFuture` 와 같은 길).
        const uint64 busySerial = _frameFenceRing.getRecordingSlotBusySerial();
        if ( busySerial != 0 )
        {
            if ( waitFrameFence( _arrFrameFence[RHIFrameFenceRing::getSlot( busySerial )] ) == false )
                SW_LOG_ERROR_ONCE_ID( "WebGPU.FrameFenceWaitFailed", "WebGPU: waiting for frame %# to finish failed", busySerial );
            retireFinishedFrames();
        }
        _frameStreamContext->beginRecording();
        _bindGroupCache.beginFrame(); // 오래 걸지 않은 그룹만 놓는다(`WebGPUBindGroupCache`)
        ensureTimestampQuerySet();
        collectTimestampReadback( _frameFenceRing.getRecordingSlot() ); // 이 칸의 앞 프레임은 끝났다(위 칸 대기)
        // GPU 가 끝낸 링을 다시 쓴다. 없으면 이 프레임의 첫 칸 요청이 고른다(`selectConstantRing`).
        _activeRingIndex = WebGPUConstantRingPolicy::findReusableRing( _listConstantRing, _frameFenceRing.getCompletedSerial(), 0 );
        if ( _activeRingIndex < _listConstantRing.size() )
            _listConstantRing[_activeRingIndex].rewind();
        openFrameEncoder();
    }

    void WebGPURHIDevice::endFrameInternal( bool vsync, bool bPresent )
    {
        (void)vsync; // 스왑체인 구성이 정한다(`applyVSyncInternal`)
        if ( isDeviceLost() )
        {
            // 잃은 장치의 beginFrame 은 칸을 기다리지 않았다 — 칸의 앞 프레임이 남았을 수 있어 내지 않고 버린다(Vulkan 이 시작하지 않은 프레임을 건너뛰는 것과 같다).
            closeFrameEncoder();
            for ( const WGPUCommandBuffer buffer : _listPendingCommandBuffer )
            {
                if ( buffer != nullptr )
                    wgpuCommandBufferRelease( buffer );
            }
            _listPendingCommandBuffer.clear();
            _swapChain.finishFrame( _device, false );
            for ( const unique_ptr<WebGPURHISwapChain>& pSwapChain : _windowSwapChains.getOwnedList() )
            {
                pSwapChain->finishFrame( _device, false );
            }
            _windowSwapChains.clearFrame();
            return;
        }
        resolveTimestamps(); // 프레임 인코더는 이 프레임의 마지막 세그먼트다 — 앞서 낸 리스트의 시각까지 모두 풀린다
        closeFrameEncoder();
        submitPending();

        // 칸은 beginFrame 이 비웠다. 비지 않았으면 앞 프레임의 콜백이 이 칸을 아직 가리킨다 — 덮으면 그 콜백이 새 프레임의 셈을 깎는다.
        const uint64 busySerial = _frameFenceRing.getRecordingSlotBusySerial();
        if ( busySerial != 0 )
            reportFatalError( "WebGPU: frame %# is submitted into a ring slot still held by frame %#", _frameFenceRing.getRecordingSerial(), busySerial );
        WebGPUFrameFence* const pFence = &_arrFrameFence[_frameFenceRing.getRecordingSlot()];
        pFence->arm( _frameFenceRing.getRecordingSerial(), this );
        WGPUQueueWorkDoneCallbackInfo doneInfo{};
        doneInfo.mode          = WGPUCallbackMode_AllowSpontaneous;
        doneInfo.callback      = &WebGPURHIDevice::onFrameJobsDone;
        doneInfo.userdata1     = pFence;
        pFence->_jobDoneFuture = wgpuQueueOnSubmittedWorkDone( _queue, doneInfo );
        mapQueuedReadbacks( _frameFenceRing.getRecordingSerial() );
        mapTimestampReadback( pFence ); // 위 매핑 수 기록 뒤에 더한다(`mapQueuedReadbacks` 는 수를 덮어 적는다)

        // 메인 창은 이번 프레임에 백버퍼를 쓴 패스 · 복사가 받았을 때만 표시한다(`useSwapChain`). 받지 않은 창은 놓기만 한다.
        // 받다 실패한 창도 다음 프레임에 다시 받게 가진 창 전부를 끝낸다(`WebGPURHISwapChain::acquire` 는 프레임에 한 번만 묻는다).
        _swapChain.finishFrame( _device, bPresent );
        for ( const unique_ptr<WebGPURHISwapChain>& pSwapChain : _windowSwapChains.getOwnedList() )
        {
            pSwapChain->finishFrame( _device, bPresent );
        }
        _windowSwapChains.clearFrame();
        (void)_frameFenceRing.markSubmitted();
    }

    void WebGPURHIDevice::mapQueuedReadbacks( uint64 frameSerial )
    {
        if ( _listQueuedReadbackBuffer.empty() )
            return;
        WebGPUFrameFence* const pFence = &_arrFrameFence[RHIFrameFenceRing::getSlot( frameSerial )];
        pFence->_listMappedBuffer      = std::move( _listQueuedReadbackBuffer );
        _listQueuedReadbackBuffer.clear();
        pFence->_pendingMapCount.store( static_cast<uint32>( pFence->_listMappedBuffer.size() ), std::memory_order_release );
        for ( const RHIBufferHandle handle : pFence->_listMappedBuffer )
        {
            WebGPUBufferRecord* const pRecord = findBuffer( handle );
            if ( pRecord == nullptr )
            {
                pFence->_pendingMapCount.fetch_sub( 1, std::memory_order_acq_rel );
                continue;
            }
            pRecord->_bReadbackQueued = SW_FALSE;
            WGPUBufferMapCallbackInfo mapInfo{};
            mapInfo.mode      = WGPUCallbackMode_AllowSpontaneous;
            mapInfo.callback  = &WebGPURHIDevice::onFrameBufferMapped;
            mapInfo.userdata1 = pFence;
            pFence->_listMapFuture.push_back( wgpuBufferMapAsync( pRecord->_buffer, WGPUMapMode_Read, 0, pRecord->_sizeBytes, mapInfo ) );
        }
    }

    void WebGPURHIDevice::onFrameJobsDone( WGPUQueueWorkDoneStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        (void)pUserdata2;
        WebGPUFrameFence* const pFence = static_cast<WebGPUFrameFence*>( pUserdata1 );
        // 종료가 인스턴스를 놓으면 남은 콜백이 CallbackCancelled 로 온다(`shutdownInternal`, 출처는 그 주석). 전송 표지(`onQueueWorkDone`)처럼 오류로 알리지 않는다.
        if ( status != WGPUQueueWorkDoneStatus_Success && status != WGPUQueueWorkDoneStatus_CallbackCancelled )
            SW_LOG_ERROR_ONCE_ID( "WebGPU.FrameWorkFailed", "WebGPU: a submitted frame did not complete (status %#): %#", static_cast<uint32>( status ), WebGPURHIUtil::fromStringView( message ) );
        pFence->_bJobDone.store( SW_TRUE, std::memory_order_release );
    }

    void WebGPURHIDevice::onFrameBufferMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        (void)pUserdata2;
        WebGPUFrameFence* const pFence = static_cast<WebGPUFrameFence*>( pUserdata1 );
        if ( status != WGPUMapAsyncStatus_Success )
            SW_LOG_ERROR_ID( "WebGPU.FrameMapFailed", "WebGPU: readback buffer mapping failed: %#", WebGPURHIUtil::fromStringView( message ) );
        pFence->_pendingMapCount.fetch_sub( 1, std::memory_order_acq_rel );
    }

    void WebGPURHIDevice::retireFinishedFrames()
    {
        (void)_frameFenceRing.retire( [this]( uint32 slot, uint64 serial )
        {
            (void)serial;
            const WebGPUFrameFence& fence = _arrFrameFence[slot];
            if ( fence.isDone() == false )
                return false;
            for ( const RHIBufferHandle handle : fence._listMappedBuffer )
            {
                WebGPUBufferRecord* const pRecord = findBuffer( handle );
                if ( pRecord != nullptr )
                    pRecord->_bReadbackReady = SW_TRUE;
            }
            return true;
        } );
        // 그 프레임의 지연 해제를 부른다 — 읽기 버퍼를 읽는 콜백(`readReadbackBuffer`)이 여기서 돈다.
        releaseCompletedFrames();
    }

    bool WebGPURHIDevice::waitFrameFence( const WebGPUFrameFence& fence )
    {
        // 큐 완료와 매핑을 하나씩 기다린다(이미 끝난 퓨처는 바로 돌아온다). 시한은 다른 백엔드와 같은 `waitForGPU` 가 준다.
        // AllowSpontaneous 콜백도 WaitAny 로 기다릴 수 있다(AllowProcessEvents 와 같은 까닭으로 불린다 — https://webgpu-native.github.io/webgpu-headers/Asynchronous-Operations.html).
        if ( fence._jobDoneFuture.id != 0 && waitForFuture( fence._jobDoneFuture, "the frame's submitted work" ) == false )
            return false;
        for ( const WGPUFuture future : fence._listMapFuture )
        {
            if ( future.id != 0 && waitForFuture( future, "the frame's readback mapping" ) == false )
                return false;
        }
        return fence.isDone();
    }

    void WebGPURHIDevice::processCompletions()
    {
        if ( _instance == nullptr )
            return;
        // 네이티브(Dawn)는 이벤트를 돌려야 콜백이 온다. 브라우저는 이벤트 루프가 이미 불렀다 — 불러도 해가 없다.
        wgpuInstanceProcessEvents( _instance );
        retireFinishedFrames();
        (void)_transferQueue.retireDone( []( const unique_ptr<WebGPUTransferFence>& probe )
        { return probe->_bDone.load( std::memory_order_acquire ) != SW_FALSE; },
                                         []( unique_ptr<WebGPUTransferFence>& probe )
        { (void)probe; } );
    }

    bool WebGPURHIDevice::waitIdleInternal()
    {
        if ( _queue == nullptr )
            return false;
        // 열린 프레임 밖이다(렌더 스레드를 비웠다). 내지 않은 리스트가 있으면 마저 낸다.
        submitPending();
        // 낸 프레임을 오래된 순서로 프레임 펜스까지 기다린다 — `beginFrameInternal` 의 칸 대기와 같은 길(`wgpuInstanceWaitAny`, 잠 폴링 없음). 잃은 장치는 끝나지 않을 일을 기다리지 않는다.
        // 브라우저도 같다: 모든 호출 자리(크기 변경 · 표면 · 출력 바뀜 · 종료)가 프레임이나 기동 · 종료 안이고 그 스택은 `main` 의 promising 호출이라 JSPI 로 멈춘다 —
        // DOM 콜백은 크기 · 보임을 적기만 한다(`WebWindow`).
        const uint64 lastSubmitted = _frameFenceRing.getLastSubmittedSerial();
        for ( uint64 serial = _frameFenceRing.getCompletedSerial() + 1; serial <= lastSubmitted && isDeviceLost() == false; ++serial )
        {
            if ( waitFrameFence( _arrFrameFence[RHIFrameFenceRing::getSlot( serial )] ) == false )
            {
                SW_LOG_ERROR_ID( "WebGPU.WaitIdleFrameFailed", "WebGPU: waitIdle - waiting for frame %# failed", serial );
                break;
            }
        }
        processCompletions();
        return _frameFenceRing.isIdle() && isDeviceLost() == false; // 대기 실패 · 잃은 장치는 끝났는지 모른다
    }

    // ------------------------------------------------------------------------------
    // 창 스왑체인
    // ------------------------------------------------------------------------------
    IRHISwapChain* WebGPURHIDevice::createSwapChainInternal( const RHISwapChainDesc& desc )
    {
        unique_ptr<WebGPURHISwapChain> swapChain = make_unique<WebGPURHISwapChain>();
        if ( swapChain->createSurface( _instance, _adapter, desc ) == false || swapChain->configure( _device, desc._extent, isVSyncEnabled() ) == false )
            return nullptr;
        return _windowSwapChains.add( std::move( swapChain ) );
    }

    void WebGPURHIDevice::resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        (void)static_cast<WebGPURHISwapChain&>( swapChain ).configure( _device, extent, isVSyncEnabled() );
    }

    void WebGPURHIDevice::destroySwapChainInternal( IRHISwapChain& swapChain )
    {
        _windowSwapChains.remove( static_cast<WebGPURHISwapChain&>( swapChain ) ); // 이 프레임 목록에서도 뺀다 — 예전에는 부순 창이 표시 목록에 매달렸다
    }

    const WebGPURHISwapChain* WebGPURHIDevice::useSwapChain( const IRHISwapChain* pSwapChain )
    {
        if ( pSwapChain != nullptr && pSwapChain != &_swapChain )
        {
            const WebGPURHISwapChain* const pWindow = static_cast<const WebGPURHISwapChain*>( pSwapChain );
            return pWindow->getCurrentView() != nullptr ? pWindow : nullptr;
        }
        if ( _swapChain.acquire( _device ) == false )
            return nullptr; // 최소화 · 다시 구성 — 이번 프레임은 메인 창에 그리지 않는다(`acquire` 가 실패도 프레임 끝까지 기억한다)
        return &_swapChain;
    }

    bool WebGPURHIDevice::acquireSwapChainImageInternal( IRHISwapChain& swapChain )
    {
        WebGPURHISwapChain& target = static_cast<WebGPURHISwapChain&>( swapChain );
        if ( target.acquire( _device ) == false )
            return false;
        (void)_windowSwapChains.markUsedThisFrame( target );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 장치 콜백
    // ------------------------------------------------------------------------------
    void WebGPURHIDevice::onUncapturedError( const WGPUDevice* pDevice, WGPUErrorType type, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        (void)pDevice;
        (void)pUserdata1;
        (void)pUserdata2;
        SW_LOG_ERROR_ID( "WebGPU.ValidationError", "WebGPU error (type %#): %#", static_cast<uint32>( type ), WebGPURHIUtil::fromStringView( message ) );
    }

    void WebGPURHIDevice::onDeviceLost( const WGPUDevice* pDevice, WGPUDeviceLostReason reason, WGPUStringView message, void* pUserdata1, void* pUserdata2 )
    {
        (void)pDevice;
        (void)pUserdata2;
        WebGPURHIDevice* const pThis = static_cast<WebGPURHIDevice*>( pUserdata1 );
        // 종료 중의 장치 파괴(Destroyed)도 여기로 온다 — 그것은 잃은 것이 아니다.
        if ( reason == WGPUDeviceLostReason_Destroyed || pThis == nullptr )
            return;
        SW_LOG_ERROR_ID( "WebGPU.DeviceLost", "WebGPU device lost (reason %#): %#", static_cast<uint32>( reason ), WebGPURHIUtil::fromStringView( message ) );
        pThis->reportDeviceLost( "WGPUDeviceLostCallback" );
    }
} // namespace sw
