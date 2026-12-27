/**
 * @file WebGPURHIDevice.h
 * @brief WebGPU RHI 디바이스입니다(브라우저는 Emscripten emdawnwebgpu, 데스크톱은 Dawn). 바인딩은 DX11 · GL 과 같은 고정 슬롯 에뮬입니다.
 * @details 모델(docs/agents/Platform.md):
 *          - 셰이더는 WGSL 꾸러미(`WebGPUShaderContainer`)다. 파이프라인 레이아웃은 WGSL 선언으로 지은 명시 레이아웃이고, 바인드 그룹 0 은 그리기마다 지금 건 슬롯으로 정한다
 *            (번호 = `shaderslot::wgpu` 의 띠 + 레지스터 — 셰이더가 쓰는 번호만 든다). 같은 (레이아웃, 항목) 의 그룹은 한 번만 짓는다(`WebGPUBindGroupCache`).
 *            상수 버퍼는 동적 오프셋이라 상수 링의 칸이 바뀌어도 그룹은 그대로이고 `setBindGroup` 의 오프셋만 바뀐다(D3D12 루트 CBV · Vulkan UNIFORM_BUFFER_DYNAMIC 와 같은 자리).
 *          - 깊이 텍스처는 WGSL 에서 `texture_depth_*` 로만 읽힌다 — 엔진 셰이더는 깊이를 실수 텍스처로 읽으므로, 셰이더가 읽는 깊이 텍스처는 R32 실수 사본을 함께 두고
 *            `transitionTextureToShaderRead` 가 사본을 채운다(언리얼 모바일의 SceneDepthAux 와 같은 자리, 기억). 샘플 뷰는 그 사본이다.
 *          - 타임스탬프는 `timestamp-query` 기능이 있을 때만이다. WebGPU 는 패스 경계에서만 시각을 적는다 — 패스 밖 지점은 빈 계산 패스의 시작 시각이다.
 *          - 상수 버퍼는 두 길이다. 팩터리 갱신(프레임 밖)은 그 버퍼에 `wgpuQueueWriteBuffer` 하고, 기록 중 갱신 · 루트 상수는 프레임마다의 상수 링에 새 칸을 받아
 *            바인드 그룹이 그 칸을 가리킨다(DX11 `WRITE_DISCARD` 의 이름 바꾸기와 같은 뜻). 링은 그 프레임을 제출하기 전에 한 번 올린다.
 *          - 완료는 `wgpuQueueOnSubmittedWorkDone` 콜백이 프레임 시리얼을 올린다. 브라우저는 GPU 를 동기로 기다릴 수 없다 — `waitIdleInternal` 은 기다리지 않고
 *            해제 큐를 비운다(WebGPU 는 GPU 가 쓰는 객체를 놓아도 구현이 끝날 때까지 살린다 — 명세). 앞서가기 제한도 브라우저 프레임 콜백이 맡는다.
 *          - 장치는 만든 스레드에서만 쓴다(브라우저 JS 객체). 병렬 기록 · 워커 생성은 없다(`RHIStaticCapabilities::makeWebGPUCapabilities`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHISwapChainManager.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITimestampRing.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIGeometryBindings.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPURHIUtil.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/RHIBackend.h"

#include <webgpu/webgpu.h>

namespace sw
{
    struct RHIBufferSlice;
    struct RHIDeviceDesc;
    struct RHIReleasedResource;
    struct RHISwapChainDesc;
    class WebGPURHICommandContext;
    class WebGPURHIDevice;

    /** @brief 버퍼 하나입니다. 상수 버퍼는 기록 중 갱신이 상수 링의 칸으로 이름을 바꾼다(`_overrideSerial` 이 지금 프레임이면 그 칸을 건다). */
    struct WebGPUBufferRecord
    {
        WebGPUOwned<WGPUBuffer> _buffer;
        uint64                  _sizeBytes;
        /**
         * @brief 만들 때 준 WebGPU 용도 비트입니다(종류마다의 값은 `WebGPURHIDevice::createBufferNative` 의 갈래가 정한다).
         * @details 복사 · 간접 인자 · 되읽기 입구가 받는 종류(`RHIBufferKind`)는 그 명령이 요구하는 비트를 모두 가진다. 용도 비트가 없는 버퍼를 명령에 넣으면
         *          인코더가 무효가 되어 그 프레임 기록이 통째로 버려진다(명세). MapRead 는 CopyDst 하고만 묶인다(https://gpuweb.github.io/gpuweb/#dom-gpubufferusage-map_read).
         */
        WGPUBufferUsage        _usage;
        uint32                 _elementSize;
        RHIBufferKind          _kind;
        uint64                 _overrideSerial;      ///< 상수 링 칸이 유효한 프레임 시리얼(0 이면 없음)
        WGPUBuffer             _overrideBuffer;      ///< 그 칸의 링 버퍼(빌린 것 — 링이 가진다)
        uint64                 _overrideOffset;      ///< 그 칸의 오프셋
        uint8                  _bReadbackReady  : 1; ///< 복사한 프레임의 매핑이 끝나 `readReadbackBuffer` 가 읽을 수 있다
        uint8                  _bReadbackQueued : 1; ///< 이번 프레임에 복사 도착지가 됐다 — 제출 뒤 매핑한다
        [[maybe_unused]] uint8 _reserved        : 6;

        WebGPUBufferRecord();
    };

    /**
     * @brief 텍스처 하나입니다. 샘플용 뷰는 밉 · 면 전부(깊이는 깊이 측면만), 첨부용 뷰는 (밉, 면) 마다 하나입니다(칸 `mip * 면 수 + slice`).
     * @details 렌더 타깃 · 깊이만 밉마다 첨부 뷰를 둔다(다운샘플 체인이 밉 하나에 그린다 — R-10). 나머지는 밉 0 의 면 뷰뿐이다.
     */
    struct WebGPUTextureRecord
    {
        // 선언 순서의 거꾸로 놓인다 — 뷰 · 그룹이 먼저, 텍스처가 마지막이다(`destroyObjects` 도 같은 차례).
        WebGPUOwned<WGPUTexture>             _texture{};
        WebGPUOwned<WGPUTextureView>         _sampleView{};
        vector<WebGPUOwned<WGPUTextureView>> _listSliceView{};

        RHITextureDesc                        _desc{};
        WGPUTextureFormat                     _wgpuFormat{ WGPUTextureFormat_Undefined };
        unique_ptr<RHITextureTransferSerials> _pUploadSerials{};               ///< 첫 업로드 · 마지막 업로드 시리얼(등록 가능 판정 — 원자값이라 레코드가 움직여도 자리가 그대로이게 따로 둔다)
        WebGPUOwned<WGPUTexture>              _depthSampleTexture{};           ///< 셰이더가 읽는 깊이 텍스처의 R32 실수 사본(깊이가 아니거나 셰이더가 읽지 않으면 빈 칸). `_sampleView` 가 이 사본의 뷰다
        vector<WebGPUOwned<WGPUTextureView>>  _listDepthCopyTarget{};          ///< 면마다 사본의 첨부 뷰(밉 0)
        vector<WebGPUOwned<WGPUTextureView>>  _listDepthReadView{};            ///< 면마다 원본의 깊이 측면 2D 뷰(밉 0) — 사본 패스가 읽는다
        vector<WebGPUOwned<WGPUBindGroup>>    _listDepthCopyGroup{};           ///< 면마다 사본 패스의 그룹 0(`_listDepthReadView` 하나)
        uint64                                _depthWriteCount{ 1 };           ///< 깊이 첨부로 연 패스 · 복사 대상이 된 횟수(처음은 1 — 첫 사본을 옮긴다)
        uint64                                _depthCopySourceWriteCount{ 0 }; ///< 사본이 담은 깊이의 쓰기 횟수 — `_depthWriteCount` 와 같으면 사본이 최신이라 다시 옮기지 않는다

        /** @brief (밉 @p mip, 면 @p slice) 의 첨부 뷰입니다. 없으면 nullptr 입니다. */
        WGPUTextureView findAttachmentView( uint32 slice, uint32 mip ) const
        {
            const uint32 layers    = _desc._arraySize > 0 ? _desc._arraySize : 1u;
            const size_t viewIndex = RHISubresourceRange::getViewIndex( mip, slice, layers );
            return ( slice < layers && viewIndex < _listSliceView.size() ) ? _listSliceView[viewIndex].get() : nullptr;
        }

        /**
         * @brief 가진 네이티브 객체를 모두 놓습니다 — 뷰 · 그룹, 깊이 사본, 원본 차례이고 텍스처는 `Destroy` 로 메모리를 바로 돌려준 뒤 놓는다. 지연 해제가 부른다(`destroyTextureNative`).
         */
        void destroyObjects()
        {
            _listDepthCopyGroup.clear();
            _listDepthReadView.clear();
            _listDepthCopyTarget.clear();
            _listSliceView.clear();
            _sampleView.reset();
            if ( _depthSampleTexture != nullptr )
                wgpuTextureDestroy( _depthSampleTexture.get() );
            _depthSampleTexture.reset();
            if ( _texture != nullptr )
                wgpuTextureDestroy( _texture.get() );
            _texture.reset();
        }
    };

    /** @brief 파이프라인 그룹 0 의 바인딩 하나입니다. 동적 오프셋이면 그룹 항목의 오프셋은 0 이고, 거는 오프셋은 그리기마다 `setBindGroup` 이 넘긴다. */
    struct WebGPUPipelineBinding
    {
        uint32 _binding{ 0 };
        uint8  _bDynamicOffset{ SW_FALSE };
    };

    /** @brief 파이프라인 하나입니다. 명시 레이아웃의 그룹 0 과 그 그룹이 받는 바인딩(번호 오름차순)을 함께 듭니다. */
    struct WebGPUPipelineRecord
    {
        /**
         * @brief 파이프라인 하나가 동적 오프셋으로 거는 상수 버퍼의 최대 수입니다(명세 기본 한도 maxDynamicUniformBuffersPerPipelineLayout 8 — 어떤 어댑터든 준다).
         * @details https://www.w3.org/TR/webgpu/#limits. 넘는 상수 버퍼는 고정 오프셋으로 건다(그 칸이 바뀌면 그룹이 바뀐다).
         */
        static constexpr uint32 kMaxDynamicUniformBuffers = 8;

        WebGPUOwned<WGPURenderPipeline>  _renderPipeline{};
        WebGPUOwned<WGPUComputePipeline> _computePipeline{};
        WebGPUOwned<WGPUBindGroupLayout> _groupLayout{}; ///< 셰이더가 자원을 하나도 쓰지 않으면 빈 칸이다(그룹을 걸지 않는다)
        vector<WebGPUPipelineBinding>    _listBinding{};
        RHIVertexLayout                  _vertexLayout{};
        uint8                            _stencilRef{ 0 };
    };

    /** @brief 그리기 · 디스패치 하나가 거는 그룹 0 과 그 동적 오프셋(바인딩 번호 차례 — 명세가 그 차례로 받는다)입니다. */
    struct WebGPUBoundGroup
    {
        WGPUBindGroup _group{ nullptr };
        uint32        _dynamicOffsetCount{ 0 };
        uint32        _arrDynamicOffset[WebGPUPipelineRecord::kMaxDynamicUniformBuffers]{};

        /** @brief 같은 그룹을 같은 동적 오프셋으로 거는지입니다(열린 패스에 이미 건 것을 다시 걸지 않으려고 본다). */
        [[nodiscard]] bool isSame( const WebGPUBoundGroup& other ) const
        {
            if ( _group != other._group || _dynamicOffsetCount != other._dynamicOffsetCount )
                return false;
            for ( uint32 index = 0; index < _dynamicOffsetCount; ++index )
            {
                if ( _arrDynamicOffset[index] != other._arrDynamicOffset[index] )
                    return false;
            }
            return true;
        }
    };

    /**
     * @class WebGPUBindGroupCache
     * @brief 바인드 그룹 캐시입니다. 키는 (레이아웃, 항목 전부)이고, 같은 키의 그리기는 지은 그룹을 다시 겁니다 — 프레임을 넘겨 든다.
     * @details 프레임마다 비우면 장면이 그대로여도 그룹(브라우저에서는 JS 객체)을 프레임마다 그리기 조합 수만큼 다시 짓는다(유니티 · Babylon 의 WebGPU 도 프레임을 넘겨 든다).
     *          항목의 네이티브 핸들은 캐시가 참조를 하나 더 쥔다 — 놓인 자원의 핸들 값이 새 객체에 다시 나가 다른 자원이 걸리는 일이 없다.
     *          `kRetireFrameCount` 프레임 동안 걸지 않은 그룹은 놓는다(프레임 링의 구간은 링 한 바퀴 뒤에 같은 키로 돌아온다 — 그보다 조금 길다).
     */
    class WebGPUBindGroupCache
    {
    public:
        WebGPUBindGroupCache();

        /** @brief @p layout · @p listEntry 의 그룹입니다. 없으면 지어 넣습니다(지은 그룹은 캐시가 가진다 — 부르는 쪽은 놓지 않는다). 짓지 못하면 nullptr 입니다. */
        [[nodiscard]] WGPUBindGroup getOrCreate( WGPUDevice device, WGPUBindGroupLayout layout, const vector<WGPUBindGroupEntry>& listEntry );
        /** @brief 프레임을 넘깁니다 — `kRetireFrameCount` 프레임 동안 걸지 않은 그룹을 놓습니다. 기록한 커맨드는 그룹을 구현이 끝날 때까지 살린다(명세). */
        void beginFrame();
        /** @brief 지은 그룹을 모두 놓습니다(종료). */
        void clear();
        /** @brief 그룹을 놓을 수 있는 일(`beginFrame` · `clear`)마다 오르는 세대입니다. 같은 세대 안에서는 받은 그룹이 살아 있어 컨텍스트가 캐시를 다시 묻지 않고 건다. */
        uint32 getGeneration() const { return _generation; }
        /** @brief 컨텍스트가 캐시를 묻지 않고 같은 그룹을 다시 걸었습니다(진단 수만 센다). */
        void recordReuse() { ++_hitCount; }

        /** @brief 항목 목록의 해시입니다(레이아웃 포함). 장치 없이 돌아 단위 테스트가 본다. */
        [[nodiscard]] static uint64 makeKeyHash( WGPUBindGroupLayout layout, const vector<WGPUBindGroupEntry>& listEntry );
        /** @brief 두 항목 목록이 같은 자원을 같은 번호 · 범위로 거는지입니다(구조체 패딩을 비교하지 않으려고 칸마다 본다). */
        [[nodiscard]] static bool isSameEntryList( const vector<WGPUBindGroupEntry>& listA, const vector<WGPUBindGroupEntry>& listB );

    private:
        /** @brief 항목 하나가 가리키는 자원의 참조입니다. 항목의 칸은 자원 종류마다 하나만 차므로 나머지는 빈 칸이다. */
        struct EntryRef
        {
            WebGPUOwned<WGPUBuffer>      _buffer{};
            WebGPUOwned<WGPUSampler>     _sampler{};
            WebGPUOwned<WGPUTextureView> _textureView{};
        };
        /** @brief 지은 그룹과 키입니다. 지울 때(소멸) 그룹 → 항목 참조 → 레이아웃 차례로 놓인다(선언의 거꾸로). */
        struct CachedGroup
        {
            WebGPUOwned<WGPUBindGroupLayout> _layout{};
            vector<WGPUBindGroupEntry>       _listEntry{}; ///< 키(항목 값). 핸들은 `_listRef` 가 참조를 하나씩 쥐고 있어 다른 객체로 다시 나가지 않는다
            vector<EntryRef>                 _listRef{};
            WebGPUOwned<WGPUBindGroup>       _group{};
            uint32                           _unusedFrameCount{ 0 }; ///< 걸지 않고 지난 프레임 수
        };
        static constexpr uint32 kRetireFrameCount = constant::render::kMaxFrameCountInFlight + 1;

        unordered_map<uint64, vector<CachedGroup>> _mapGroup;
        uint32                                     _createdCount; ///< 이번 프레임에 지은 그룹 수(진단)
        uint32                                     _hitCount;     ///< 이번 프레임에 다시 건 수(진단)
        uint32                                     _generation;   ///< `getGeneration`
    };

    /**
     * @brief 프레임 칸 하나의 타임스탬프 되읽기 버퍼입니다(`RHIFrameFenceRing` 칸마다 하나 — 다른 백엔드의 칸마다 쿼리 묶음과 같은 자리).
     * @details 매핑은 그 칸의 프레임 완료(`WebGPUFrameFence::_pendingMapCount`)에 든다 — 칸을 다시 쓰는 `beginFrame` 에서는 매핑이 끝나 있다.
     *          적은 슬롯 마스크는 `RHITimestampRing` 이 칸마다 든다.
     */
    struct WebGPUTimestampReadback
    {
        WebGPUOwned<WGPUBuffer> _buffer{};
        uint8                   _bQueued{ SW_FALSE }; ///< 이 칸에 풀이 · 복사 · 매핑을 냈다(렌더 스레드만)
        atomic<uint8>           _bMapped{ SW_FALSE }; ///< 매핑이 성공했다(콜백이 켠다)
    };

    /** @brief 전송 하나의 완료 표지입니다. 콜백이 켜고 `RHITransferFenceQueue` 가 순서대로 거둡니다. 주소가 콜백의 userdata 라 큐 안에서 움직이지 않게 따로 할당한다. */
    struct WebGPUTransferFence
    {
        atomic<uint8>    _bDone{ SW_FALSE };
        atomic<uint8>    _bFailed{ SW_FALSE };
        WebGPURHIDevice* _pDevice{ nullptr }; ///< 읽기 매핑 콜백이 결과 표를 찾는 장치(업로드 표지는 쓰지 않는다)
        uint64           _serial{ 0 };        ///< 읽기 매핑 콜백이 결과를 찾는 시리얼
    };

    /**
     * @brief 제출한 프레임 하나의 완료입니다. 큐 완료 콜백이 `_bJobDone` 을 켜고, 그 프레임에 복사 도착지가 된 읽기 버퍼의 매핑이 모두 끝나야(`_pendingMapCount` 0) 끝난 것으로 본다.
     * @details 매핑까지 기다리는 까닭: `readReadbackBuffer` 는 그 프레임의 지연 해제 콜백 안에서 기다리지 않고 읽는다(장치 계약) — WebGPU 는 매핑 없이 읽을 수 없다.
     */
    struct WebGPUFrameFence
    {
        uint64                  _serial{ 0 };
        atomic<uint8>           _bJobDone{ SW_TRUE }; ///< 빈 칸은 끝난 것이다(`RHIFrameFenceRing` 은 낸 적 없는 칸을 기다리지 않는다)
        atomic<uint32>          _pendingMapCount{ 0 };
        WebGPURHIDevice*        _pDevice{ nullptr };
        vector<RHIBufferHandle> _listMappedBuffer{}; ///< 이 프레임에 매핑하는 읽기 버퍼(콜백이 다 끝나면 "읽을 수 있음" 으로 적는다)
        WGPUFuture              _jobDoneFuture{};    ///< 큐 완료 콜백의 퓨처 — 링이 차면 `wgpuInstanceWaitAny` 로 기다린다
        vector<WGPUFuture>      _listMapFuture{};    ///< 매핑 콜백의 퓨처(같은 대기)

        /** @brief 이 칸에 새 프레임을 겁니다. 칸의 앞 프레임은 끝났어야 합니다(링이 기다린다). 비운 뒤 "끝나지 않음" 으로 건다. */
        void arm( uint64 serial, WebGPURHIDevice* pDevice )
        {
            clear();
            _serial  = serial;
            _pDevice = pDevice;
            _bJobDone.store( SW_FALSE, std::memory_order_release );
        }
        /** @brief 칸을 빈 상태(끝남)로 되돌립니다(장치를 놓을 때). */
        void clear()
        {
            _bJobDone.store( SW_TRUE, std::memory_order_release );
            _pendingMapCount.store( 0, std::memory_order_release );
            _listMappedBuffer.clear();
            _jobDoneFuture = WGPUFuture{};
            _listMapFuture.clear();
        }
        /** @brief 큐 완료와 매핑이 모두 끝났는지 봅니다. */
        bool isDone() const { return _bJobDone.load( std::memory_order_acquire ) != SW_FALSE && _pendingMapCount.load( std::memory_order_acquire ) == 0; }
    };

    /** @brief 읽기 하나의 결과입니다(`submitTextureReadback`). 매핑 콜백이 패딩을 벗긴 바이트를 채운다. */
    struct WebGPUTextureReadback
    {
        WebGPUOwned<WGPUBuffer> _buffer{};
        RHITextureMipSpan       _layout{};
        uint32                  _paddedRowBytes{ 0 };
        vector<uint8>           _bytes{};
        uint8                   _bDepth{ SW_FALSE };
        uint8                   _bDiscarded{ SW_FALSE }; ///< 매핑이 끝나기 전에 버렸다 — 콜백이 버퍼만 놓고 결과를 남기지 않는다
    };

    /**
     * @class WebGPURHISwapChain
     * @brief 창 하나의 WebGPU 표면입니다. 표면 구성(`wgpuSurfaceConfigure`)이 스왑체인이고 프레임마다 지금 텍스처를 받습니다.
     */
    class WebGPURHISwapChain final : public IRHISwapChain
    {
    public:
        WebGPURHISwapChain();
        ~WebGPURHISwapChain() override;
        WebGPURHISwapChain( const WebGPURHISwapChain& )            = delete;
        WebGPURHISwapChain& operator=( const WebGPURHISwapChain& ) = delete;

        /** @brief 창 핸들로 표면을 만듭니다. @p adapter 는 표면 능력을 물을 어댑터다(장치가 들고 있다 — 웹 헤더에는 장치에서 어댑터를 꺼내는 함수가 없다). 표면 종류가 이 빌드에 없으면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool createSurface( WGPUInstance instance, WGPUAdapter adapter, const RHISwapChainDesc& desc );
        /** @brief 표면을 이 크기로 구성합니다. 0 크기(최소화)는 구성을 미룬다. */
        [[nodiscard]] bool configure( WGPUDevice device, RHILogicalExtent extent, bool bVSync );
        /** @brief 이번 프레임의 텍스처를 받습니다. 같은 프레임에 다시 부르면 처음 결과를 돌려준다. 낡았으면 다시 구성하고 이번 프레임은 false 입니다(그 창의 그리기를 건너뛴다). */
        [[nodiscard]] bool acquire( WGPUDevice device );
        /**
         * @brief 프레임 끝입니다. 받은 텍스처를 @p bPresent 면 표시하고 아니면 표면에서 버린 뒤, 텍스처와 뷰를 놓아 다음 프레임이 다시 받게 합니다.
         * @details 받다 실패한 창도 부른다. 놓기와 표면 정리를 한 함수로 묶어 표면에 지금 텍스처가 남은 채 놓는 길을 없앴다(남으면 다음 받기가 Error 다).
         */
        void endFrame( WGPUDevice device, bool bPresent );
        /** @brief 표면을 놓습니다. */
        void destroy();

        WGPUTextureView   getCurrentView() const { return _currentView.get(); }
        WGPUTexture       getCurrentTexture() const { return _currentTexture.get(); }
        WGPUTextureFormat getFormat() const { return _format; }
        RHIFormat         getRHIFormat() const { return _rhiFormat; }

    private:
        /** @brief 받은 텍스처와 뷰 참조를 놓습니다. 표면 쪽 정리는 부르는 쪽(`endFrame` · `destroy`)이 한다. */
        void releaseCurrent();

    private:
        WebGPUOwned<WGPUSurface>     _surface;
        WGPUAdapter                  _adapter; ///< 표면 능력을 묻는 어댑터 — 장치 소유(빌린 것), 여기서 놓지 않는다
        WebGPUOwned<WGPUTexture>     _currentTexture;
        WebGPUOwned<WGPUTextureView> _currentView;
        WGPUTextureFormat            _format;
        RHIFormat                    _rhiFormat;
        uint8                        _bConfigured   : 1;
        uint8                        _bVSync        : 1;
        uint8                        _bAcquireTried : 1; ///< 이번 프레임에 받기를 물었다(성공 여부와 무관). `releaseCurrent` 가 끈다
        [[maybe_unused]] uint8       _reserved      : 5;
    };

    /**
     * @class WebGPURHIDevice
     * @brief WebGPU 장치 · 큐 · 표면과 프레임 수명입니다. 자원은 자원 멤버, 기록은 `WebGPURHICommandContext` 가 합니다.
     */
    class WebGPURHIDevice : public IRHIDevice
    {
        friend class WebGPURHICommandContext;

    public:
        /** @brief @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다). */
        explicit WebGPURHIDevice( uint32 deviceGeneration );
        ~WebGPURHIDevice() override;

        [[nodiscard]] bool          initializeInternal( const RHIDeviceDesc& deviceDesc ) override;
        void                        shutdownInternal() override;
        [[nodiscard]] bool          resizeInternal( RHILogicalExtent extent ) override;
        void                        applyVSyncInternal() override;
        bool                        isFrameStarted() const override { return _frameEncoder != nullptr; } // 잃은 장치의 beginFrame 은 인코더를 열지 않는다
        RHIFormat                   getBackBufferFormat() const override { return _swapChain.getRHIFormat(); }
        RHIPhysicalExtent           getBackBufferImageExtent() const override { return _swapChain.getImageExtent(); }
        RHICapabilities             getCapabilities() const override;
        [[nodiscard]] bool          supportsTextureFormat( RHIFormat format ) const override;
        IRHICommandContext*         getFrameStreamContext() override;
        RHIBackend                  getBackendType() const override { return RHIBackend::WebGPU; }
        bool                        isBindlessIndexLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const override;
        const utf8*                 getBackendName() const override { return "WebGPU"; }
        unique_ptr<IRHICommandList> createCommandList() override;

        /**
         * @brief 켰고 쿼리 세트가 있으면 `kMaxGPUTimestampSlot`, 아니면 0 입니다(`timestamp-query` 가 없는 어댑터는 늘 0). 쿼리 세트는 켠 뒤 첫 프레임 시작에 만든다.
         * @details GPU 시계를 지금 묻는 길은 WebGPU 에 없어 `readGPUClockNanos` 는 기본값(false)이고, 외부 타임라인(Tracy)은 열지 않는다.
         */
        uint32 getTimestampSlotCount() const override;

        /**
         * @brief 장치가 @p format 을 만들 WebGPU 형식입니다. 장치 기능에 따른 대체를 여기서 한다 — R16G16_SNORM 은 tier1 이 없으면 RG16Float(셰이더는 `.rg` 를 [-1, 1] 실수로
         *        읽어 같다), D24S8 은 Depth32FloatStencil8 이 있으면 그것(깊이를 되읽을 수 있다). 못 만드는 형식은 `Undefined` 입니다.
         */
        [[nodiscard]] WGPUTextureFormat toTextureFormat( RHIFormat format ) const;

    protected:
        bool                         waitIdleInternal() override;
        void                         detachCommandRecordingInternal() override;
        void*                        getNativeDevice() const override { return _device.get(); }
        void*                        getNativeContext() const override { return _frameEncoder.get(); }
        void*                        getNativeCommandQueue() const override { return _queue.get(); }
        void*                        getNativeTexturePointer( RHITextureHandle texture ) const override;
        [[nodiscard]] bool           queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) override;
        void                         beginFrameInternal() override;
        void                         collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const override;
        void                         endFrameInternal( bool bVsync, bool bPresent ) override;
        [[nodiscard]] IRHISwapChain* createSwapChainInternal( const RHISwapChainDesc& desc ) override;
        void                         resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) override;
        void                         destroySwapChainInternal( IRHISwapChain& swapChain ) override;
        [[nodiscard]] bool           acquireSwapChainImageInternal( IRHISwapChain& swapChain ) override;

    private:
        /**
         * @brief 백버퍼를 쓰는 패스 · 복사가 고른 스왑체인(nullptr 은 메인 창)을 이번 프레임에 받은 것으로 풉니다. 못 받았으면 nullptr 입니다.
         * @details 메인 창은 처음 쓰는 자리에서 받는다. 백버퍼에 쓰지 않는 프레임(resize 앞 복사 건너뛰기 · 최소화)은 받지 않으므로 표시하지 않고, 캔버스는 앞 그림을 둔다.
         *          받지 않은 표면을 표시하면 검증 실패다("Validate that surface.currentFrame is not None", https://webgpu-native.github.io/webgpu-headers/Surfaces.html).
         *          다른 창은 `acquireSwapChainImage` 로 받은 것만 돌려준다(그래야 `endFrame` 의 표시 목록에 오른다).
         */
        [[nodiscard]] const WebGPURHISwapChain* useSwapChain( const IRHISwapChain* pSwapChain );
        /** @brief 퓨처(어댑터 · 장치 요청, 큐 완료, 매핑)를 `waitForGPU` 로 기다립니다. 브라우저는 ASYNCIFY · JSPI 로 링크해야 이 대기가 된다(cmake/Toolchain/Platform/Web.cmake). */
        [[nodiscard]] bool waitForFuture( WGPUFuture future, const utf8* pWhat );
        /** @brief 어댑터를 받고 필수 기능 · 한도를 대조해 장치를 만듭니다. 필수 기능이 없으면 `DriverUnsupported` 로 멈춘다. */
        [[nodiscard]] bool createDeviceInternal( const RHIDeviceDesc& desc );
        /** @brief 정적 샘플러 세트(s9..s15)와 빈 슬롯에 걸 1x1 텍스처 · 작은 버퍼, 깊이 사본 파이프라인을 만듭니다. */
        [[nodiscard]] bool createDefaultResources();
        /** @brief 깊이 → R32 실수 사본 파이프라인입니다(백엔드 내장 WGSL — 깊이 텍스처를 `textureLoad` 해 그대로 쓴다). */
        [[nodiscard]] bool createDepthCopyPipeline();
        /**
         * @brief 셰이더가 읽는 깊이 텍스처 @p record 에 R32 실수 사본 · 면마다의 사본 패스 그룹을 만들고 샘플 뷰를 사본으로 둡니다(`createTexture`).
         * @details 언리얼 모바일의 SceneDepthAux 처럼 사본이 셰이더 쪽 깊이다(기억). 원본은 깊이 첨부 · 되읽기로만 쓴다.
         */
        [[nodiscard]] bool createDepthSampleCopy( WebGPUTextureRecord& record );
        /** @brief @p record 의 깊이를 사본으로 옮기는 렌더 패스를 면마다 @p encoder 에 적습니다(`transitionTextureToShaderRead`). 열린 패스가 없어야 한다. */
        void encodeDepthSampleCopy( WGPUCommandEncoder encoder, WebGPUTextureRecord& record );
        /** @brief 켰는데 쿼리 세트가 없으면 만듭니다(프레임 시작). 기능이 없으면 아무것도 하지 않는다. */
        void ensureTimestampQuerySet();
        /** @brief 이번 프레임에 적은 칸을 굳혀(`RHITimestampRing::closeFrame`) 풀고 이 프레임 칸의 되읽기 버퍼로 복사합니다(프레임 인코더를 닫기 전). */
        void resolveTimestamps();
        /** @brief 이번 프레임 칸의 되읽기 버퍼를 매핑하고, 매핑을 그 프레임 완료(@p pFence)에 넣습니다(제출 뒤). */
        void mapTimestampReadback( WebGPUFrameFence* pFence );
        /** @brief 칸 @p ringSlot 의 앞 프레임 결과를 읽어 `_timestampFrame` 에 풀고 칸을 비웁니다(`beginFrame` — 그 프레임은 끝났다). */
        void collectTimestampReadback( uint32 ringSlot );
        /** @brief 빈 계산 패스의 시작 시각을 @p slotIndex 에 적습니다(`WebGPURHICommandContext::writeTimestamp`). 쿼리 세트가 없으면 아무것도 하지 않는다. */
        void writeTimestampSlot( WGPUCommandEncoder encoder, uint32 slotIndex );
        /** @brief 타임스탬프 되읽기 매핑 콜백입니다(userdata1 = 프레임 완료, userdata2 = 되읽기 버퍼). */
        static void onTimestampMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 );
        /** @brief 빈 프레임 인코더를 엽니다(프레임 시작 · 리스트 사이 잘린 뒤). */
        void openFrameEncoder();
        /** @brief 열린 프레임 인코더를 닫아 제출 목록에 넣습니다. */
        void closeFrameEncoder();
        /** @brief 모은 커맨드 버퍼를 제출하고 이 제출의 완료 콜백을 겁니다. 상수 링은 그 전에 올린다. */
        void submitPending();
        /** @brief 이번 프레임에 복사 도착지가 된 읽기 버퍼를 매핑합니다(제출 뒤). 매핑이 끝나야 그 프레임이 끝난 것으로 본다. */
        void mapQueuedReadbacks( uint64 frameSerial );
        /** @brief 메인 창과 가진 창 전부의 이번 프레임을 끝냅니다(@p bPresent 면 표시, 아니면 놓기만). */
        void endWindowFrames( bool bPresent );
        /** @brief 완료 콜백 · 매핑 콜백을 처리합니다(네이티브는 이벤트를 돌리고, 브라우저는 이벤트 루프가 이미 불렀다). 해제 큐와 전송 워터마크를 올린다. */
        void processCompletions();
        /** @brief 앞에서부터 끝난 프레임을 거둬 완료 시리얼을 올립니다(`processCompletions`). */
        void retireFinishedFrames();
        /** @brief 칸 @p fence 의 큐 완료 · 매핑을 `wgpuInstanceWaitAny` 로 기다립니다(앞서가기 상한 — `beginFrameInternal`). 잃은 장치도 콜백은 온다(명세). */
        [[nodiscard]] bool waitFrameFence( const WebGPUFrameFence& fence );
        /** @brief 큐 완료 콜백입니다(userdata1 = 프레임 완료). */
        static void onFrameJobsDone( WGPUQueueWorkDoneStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 );
        /** @brief 읽기 버퍼 매핑 콜백입니다(userdata1 = 프레임 완료). */
        static void onFrameBufferMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 );
        /** @brief 잡히지 않은 검증 오류를 남깁니다(장치 생성 때 건다). 브라우저는 파이프라인 오류도 여기로 늦게 온다. */
        static void onUncapturedError( const WGPUDevice* pDevice, WGPUErrorType type, WGPUStringView message, void* pUserdata1, void* pUserdata2 );
        /** @brief 장치를 잃었습니다 — 전송을 `Failed` 로 돌리고 프레임을 멈춥니다. */
        static void onDeviceLost( const WGPUDevice* pDevice, WGPUDeviceLostReason reason, WGPUStringView message, void* pUserdata1, void* pUserdata2 );

        /**
         * @brief 상수 링에서 @p bindBytes(묶음이 거는 크기, @p size 이상)를 정렬한 칸을 받아 @p pData 를 담고 그 칸을 돌려줍니다. 링은 이 프레임 제출 전에 올라간다.
         * @details 칸 크기 규칙은 `WebGPUConstantRingPolicy::getSliceStride` 다. 링 · 스테이징은 장치 하나가 가져 렌더 스레드에서만 부른다(병렬 기록 없음).
         */
        void allocateConstantSlice( const void* pData, uint32 size, uint64 bindBytes, WGPUBuffer& outBuffer, uint64& outOffset );
        /**
         * @brief 지금 링에 @p stride 바이트 칸이 없을 때 다음 링을 고릅니다. GPU 가 다 읽은 링을 먼저 다시 쓰고, 없으면 하나 더 만든다.
         * @details 링 수가 `WebGPUConstantRingPolicy::kMaxRingCount` 에 닿으면 오류로 멈춘다.
         */
        void selectConstantRing( uint64 stride );
        /** @brief @p capacity 바이트의 상수 링을 하나 더 두고 지금 링으로 삼습니다. */
        void appendConstantRing( uint64 capacity );

        /** @brief 핸들의 버퍼 레코드입니다. 없으면 nullptr 입니다. */
        WebGPUBufferRecord*        findBuffer( RHIBufferHandle buffer ) { return _buffers.find( buffer ); }
        const WebGPUBufferRecord*  findBuffer( RHIBufferHandle buffer ) const { return _buffers.find( buffer ); }
        WebGPUTextureRecord*       findTexture( RHITextureHandle texture ) { return _textures.find( texture ); }
        const WebGPUTextureRecord* findTexture( RHITextureHandle texture ) const { return _textures.find( texture ); }

        /** @brief 지금 프레임 인코더입니다. 프레임 밖이면 nullptr 입니다. */
        WGPUCommandEncoder getFrameEncoder() const { return _frameEncoder.get(); }
        /** @brief 프레임 인코더에 명령을 기록했음을 적습니다(프레임 스트림 문맥이 인코더를 꺼낼 때). */
        void markFrameEncoderUsed() { _bFrameEncoderUsed = SW_TRUE; }
        /**
         * @brief 프레임 안의 큐 쓰기(`wgpuQueueWriteBuffer`) 앞에서 지금까지의 기록을 냅니다. 프레임 밖이거나 기록한 것이 없으면 아무것도 하지 않습니다.
         * @details 큐 쓰기는 뒤에 내는 제출보다 앞에 실행된다(명세) — 이미 기록한 드로우 · 디스패치가 새 내용을 읽지 않게 먼저 낸다(다른 백엔드의 기록 순서와 같다).
         */
        void submitRecordedBeforeQueueWrite();
        /** @brief 세 번호 공간(텍스처 · 버퍼 · UAV)의 바뀐 횟수와 자원을 부순 횟수의 합입니다(공유 잠금 아래). 같으면 그 사이 칸도 칸이 가리키는 자원도 그대로다 — 컨텍스트가 그룹 항목을 다시 풀지 않는다. */
        uint64 findBindlessChangeSerial() const;
        /** @brief 이번 프레임(다음 제출)의 시리얼입니다. 상수 링 칸 · 지연 해제가 이 값을 쓴다. 어느 스레드에서나 읽는다. */
        uint64 getFrameSerial() const { return _frameFenceRing.getRecordingSerial(); }

    private:
        /** @brief 상수 링 하나입니다. 담을 바이트는 CPU 쪽에 모았다가 제출 전에 한 번 올린다. */
        struct ConstantRing
        {
            WebGPUOwned<WGPUBuffer> _buffer{};
            vector<uint8>           _staging{};
            uint64                  _capacity{ 0 };
            uint64                  _used{ 0 };
            uint64                  _uploaded{ 0 };     ///< 이미 올린 끝(같은 프레임에 여러 번 제출하면 이어서 올린다)
            uint64                  _retireSerial{ 0 }; ///< 이 링을 마지막으로 쓴 프레임 — 그 프레임이 끝나야 다시 쓴다

            /** @brief 처음부터 다시 담습니다(GPU 가 다 읽은 링만). */
            void rewind()
            {
                _used     = 0;
                _uploaded = 0;
            }
        };

        // ------------------------------------------------------------------------------
        // 자원: 생성 · 전송 · bindless(공통 입구는 `IRHIDevice`, 여기는 백엔드 몸)
        // ------------------------------------------------------------------------------
    public:
        [[nodiscard]] AsyncLoadState pollTransfer( RHITransferTicket ticket ) override;
        [[nodiscard]] bool           takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) override;
        void                         discardTextureReadback( RHITransferTicket ticket ) override;

        // 아래는 기반(`IRHIDevice`)이 protected 로 둔 백엔드 훅이다 — 기반과 같은 가시성이다. 부르는 쪽은 공통 입구(`createBuffer` · `executeCommandList` 등)다.
    protected:
        void executeCommandListInternal( IRHICommandList* pCmdList ) override;
        void executeCommandListImmediateInternal( IRHICommandList* pCmdList ) override;

        RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) override;
        RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) override;
        [[nodiscard]] bool     destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) override;

        RHIBufferHandle               createBufferNative( const RHIBufferDesc& desc ) override;
        [[nodiscard]] uint64          findBufferAccessBytesNative( RHIBufferHandle buffer ) const override;
        void                          writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override;
        [[nodiscard]] RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override;
        [[nodiscard]] bool            destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool            readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) override;

        RHITextureHandle   createTextureNative( const RHITextureDesc& desc ) override;
        [[nodiscard]] bool destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override;

        [[nodiscard]] bool              pollTextureTransferReadyNative() override { return isDeviceLost() == false; }
        [[nodiscard]] RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& readback ) override;

        RHITextureSRVIndex      registerBindlessTextureNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool      rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        RHITextureSRVIndex      reserveBindlessTextureIndexNative() override;
        [[nodiscard]] bool      activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        [[nodiscard]] bool      describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override;
        [[nodiscard]] bool      unregisterBindlessTextureNative( RHITextureSRVIndex index ) override;
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle buffer ) override;
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override;
        [[nodiscard]] bool      unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override;
        RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle buffer ) override;
        RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool      unregisterBindlessUAVNative( RHIUnorderedAccessIndex index ) override;

    private:
        /** @brief 종류 @p kind · 용도 @p usage 의 버퍼를 만들고 @p pData 가 있으면 담습니다. 크기는 4 의 배수로 올린다(명세의 쓰기 정렬). */
        RHIBufferHandle createBufferOfKind( uint64 sizeBytes, uint32 elementSize, RHIBufferKind kind, WGPUBufferUsage usage, const void* pData, const utf8* pLabel );
        /**
         * @brief 셰이더 꾸러미로 셰이더 모듈을 만들고, 그 WGSL 의 그룹 0 바인딩을 단계 @p stage 가 보는 레이아웃 항목으로 @p inoutListLayoutEntry 에 더합니다(번호 오름차순).
         * @details 다른 단계가 같은 번호를 이미 더했으면 보이는 단계만 합친다. 꾸러미가 아니거나, 선언을 읽지 못하거나, 두 단계의 선언이 다르면 오류를 남기고 nullptr 입니다.
         */
        WebGPUOwned<WGPUShaderModule> createShaderModule( const vector<uint8>& bytecode, const utf8* pLabel, WGPUShaderStage stage, vector<WGPUBindGroupLayoutEntry>& inoutListLayoutEntry );
        /**
         * @brief @p listLayoutEntry 로 그룹 0 의 명시 레이아웃과 파이프라인 레이아웃을 짓고 @p inoutRecord 의 그룹 레이아웃 · 바인딩을 채웁니다. 항목이 없으면 nullptr 입니다(자동 레이아웃).
         * @details 자동 레이아웃은 동적 오프셋을 켜지 못한다(https://www.w3.org/TR/webgpu/#default-pipeline-layout). 루트 상수 칸을 먼저, 나머지 상수 버퍼를 번호 차례로
         *          `kMaxDynamicUniformBuffers` 개까지 동적 오프셋으로 둔다. 돌려준 파이프라인 레이아웃은 소유 핸들이라 파이프라인을 만든 뒤 범위를 나가면 놓인다(파이프라인이 붙든다 — 명세).
         */
        WebGPUOwned<WGPUPipelineLayout> createPipelineLayout( vector<WGPUBindGroupLayoutEntry>& listLayoutEntry, const utf8* pLabel, WebGPUPipelineRecord& inoutRecord );
        /** @brief 전송 하나의 완료 표지를 큐에 넣고 시리얼을 받습니다. 표지는 지금까지 큐에 낸 일이 끝나면 켜진다(`wgpuQueueOnSubmittedWorkDone`). */
        [[nodiscard]] uint64 enqueueQueueFence();
        /** @brief 읽기 버퍼 매핑이 끝나면 부르는 콜백입니다. userdata1 은 전송 표지(장치 · 시리얼을 든다)입니다. 패딩을 벗긴 바이트를 결과에 담는다. */
        static void onReadbackMapped( WGPUMapAsyncStatus status, WGPUStringView message, void* pUserdata1, void* pUserdata2 );

    private:
        // 놓는 차례(큐 → 장치 → 어댑터 → 인스턴스)는 `shutdownInternal` 이 reset 으로 정한다. 소멸자도 선언의 거꾸로 같은 차례다.
        WebGPUOwned<WGPUInstance> _instance;
        WebGPUOwned<WGPUAdapter>  _adapter;
        WebGPUOwned<WGPUDevice>   _device;
        WebGPUOwned<WGPUQueue>    _queue;
        WGPULimits                _limits;

        WebGPURHISwapChain                      _swapChain;
        RHISwapChainManager<WebGPURHISwapChain> _windowSwapChains; ///< 다른 창과 이번 프레임에 그린 창(endFrame 이 표시한다)

        WebGPUOwned<WGPUCommandEncoder>        _frameEncoder;
        uint8                                  _bFrameEncoderUsed{ SW_FALSE }; ///< 지금 프레임 인코더에 기록한 것이 있다
        vector<WebGPUOwned<WGPUCommandBuffer>> _listPendingCommandBuffer;
        vector<WGPUCommandBuffer>              _listSubmitScratch; ///< `wgpuQueueSubmit` 이 받는 연속 배열(제출마다 다시 채운다 — 용량이 남는다)

        unique_ptr<WebGPURHICommandContext> _frameStreamContext;

        SlotHandleTable<WebGPUBufferRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle>          _buffers;
        SlotHandleTable<WebGPUTextureRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHITextureHandle>        _textures;
        SlotHandleTable<WebGPUPipelineRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIPipelineStateHandle> _pipelines;

        /// @brief 세 번호 공간을 지킨다. 등록은 게임 스레드, 읽기는 기록 스레드 · 진단(`isBindlessIndexLive`)이라 읽기는 공유 잠금이다.
        RHIBindlessState<RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessResourceEntry> _bindless;
        uint64                                                                                         _resourceDestroySerial{ 0 }; ///< 텍스처 · 버퍼를 부순 횟수(잠금 아래). 빌린 번호는 자원을 부숴도 칸이 남아 표 시리얼이 오르지 않는다

        WebGPUOwned<WGPUSampler>     _arrStaticSampler[shaderslot::kStaticSamplerArrayCount];
        WebGPUOwned<WGPUTexture>     _defaultTexture;
        WebGPUOwned<WGPUTextureView> _defaultTextureView;
        WebGPUOwned<WGPUBuffer>      _defaultBuffer;

        WebGPUOwned<WGPURenderPipeline>  _depthCopyPipeline;    ///< 깊이 → R32 실수 사본(`createDepthCopyPipeline`)
        WebGPUOwned<WGPUBindGroupLayout> _depthCopyGroupLayout; ///< 그 파이프라인의 그룹 0(깊이 텍스처 하나)
        WebGPUBindGroupCache             _bindGroupCache;

        WebGPUOwned<WGPUQuerySet> _timestampQuerySet;                                   ///< `kMaxGPUTimestampSlot` 칸(켠 뒤 첫 프레임에 만든다)
        WebGPUOwned<WGPUBuffer>   _timestampResolveBuffer;                              ///< QueryResolve | CopySrc — 풀이 결과를 되읽기 버퍼로 옮긴다
        WebGPUTimestampReadback   _arrTimestampReadback[RHIFrameFenceRing::kSlotCount]; ///< 칸마다 되읽기 버퍼(콜백 userdata 라 자리가 움직이지 않는 고정 배열)

        vector<ConstantRing> _listConstantRing;
        uint32               _activeRingIndex;

        RHITransferFenceQueue<unique_ptr<WebGPUTransferFence>> _transferQueue;
        RHIPendingReadbackTable<WebGPUTextureReadback>         _readbackTable;
        vector<RHIBufferHandle>                                _listQueuedReadbackBuffer;

        RHILiveCommandListTracker<WebGPURHICommandContext> _liveCommandLists;

        /// @brief 칸마다의 프레임 완료(`RHIFrameFenceRing::getSlot`). 콜백 userdata 라 자리가 움직이지 않는 고정 배열이다.
        WebGPUFrameFence _arrFrameFence[RHIFrameFenceRing::kSlotCount];

        uint8 _bInitialized         : 1;
        uint8 _bTextureFormatsTier1 : 1; ///< rg16snorm 첨부 · 블렌드(`texture-formats-tier1`)
        uint8 _bDepth32Stencil8     : 1; ///< 깊이를 되읽을 수 있는 깊이 · 스텐실 형식
        uint8 _bTextureBC           : 1;
        uint8 _bTextureASTC         : 1;
        uint8 _bTextureETC2         : 1;
        uint8 _bDepthClipControl    : 1; ///< 깊이 클립을 끄는 상태(`unclippedDepth`)

        uint8                  _bTimestampQuery : 1; ///< 어댑터가 `timestamp-query` 를 준다(선택 기능)
        [[maybe_unused]] uint8 _reservedFeature : 7;
    };
} // namespace sw
