/**
 * @file D3D12RHIDevice.h
 * @brief Direct3D 12 RHI 백엔드 디바이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessReadSlot.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIConstantBufferMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIDescriptorRingMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIPipelineCacheFile.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHISwapChainManager.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITrackedState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITransientHeapTable.h" // IDAllocator · unordered_map 도 이 헤더가 준다
#include "Engine/Rendering/Graphics/RHI/Command/RHIGeometryBindings.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX12/D3D12RHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingRing.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/RHIBackend.h"

#if defined( SW_PLATFORM_WINDOWS )

// 서드파티(D3D12 Memory Allocator) 형식의 앞 선언이다 — 그쪽이 소멸자를 private 로 두고 `Release()` 로 지운다(COM 꼴).
namespace D3D12MA
{
    class Allocation; // NOLINT(cppcoreguidelines-virtual-class-destructor)
    class Allocator;  // NOLINT(cppcoreguidelines-virtual-class-destructor)
} // namespace D3D12MA

namespace sw
{
    struct RHIBufferSlice;
    struct RHIDeviceDesc;
    struct RHIReleasedResource;

    class D3D12RHICommandContext;

    /**
     * @class D3D12TransferQueue
     * @brief 텍스처 전송을 큐에 내는 자리입니다 — 복사 큐와 그 펜스, 그래픽스 큐로 낸 전송의 펜스, 낸 작업의 줄, 놀고 있는 작업.
     * @details 펜스 값 올리기 · 큐 제출 · 시리얼 발급이 한 뮤텍스 안의 한 덩어리다(전송 계약 5). 프레임 제출 락(`D3D12RHIDevice::_uploadSlotMutex`)과 서로 잡지 않는다 — 큐 객체는
     *          free-threaded 라 두 락의 제출은 서로 순서만 갖는다. 장치 소실은 모른다 — 부르는 쪽(장치)이 먼저 묻고, 실패한 Signal 을 받아 보고한다.
     */
    class D3D12TransferQueue
    {
    public:
        /**
         * @struct Job
         * @brief 텍스처 전송 하나의 커맨드 얼로케이터와 리스트입니다. 전송마다 자기 얼로케이터를 쥐고, 전송 펜스가 `_fenceValue` 에 닿으면 놀고 있는 목록으로 돌아가 다시 쓰인다.
         * @details 프레임 링 슬롯(`StructuredUploadSlot`)과 달리 얼로케이터를 다시 쓰려고 프레임 펜스를 기다리는 일이 없다 — 이 작업의 전송 펜스 값을 지난 것만 돌아온다.
         */
        struct Job
        {
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    _allocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> _list;
            UINT64                                            _fenceValue{ 0 };                        ///< 제출 뒤 그 큐의 펜스에 Signal 한 값. 0 이면 아직 내지 않았다
            D3D12_COMMAND_LIST_TYPE                           _type{ D3D12_COMMAND_LIST_TYPE_DIRECT }; ///< COPY 면 복사 큐에 내고 끝은 `_copyFence` 로 본다. DIRECT 면 그래픽스 큐와 `_directFence` 다
        };

        /** @brief @p serials 는 이 장치의 전송 시리얼이며 이 객체보다 오래 삽니다. */
        explicit D3D12TransferQueue( RHITransferSerials& serials );

        /** @brief 복사 큐와 그 펜스를 만듭니다. 만들지 못하면 경고를 남기고 업로드는 그래픽스 큐로 갑니다(장치를 실패로 보지 않는다). */
        void createCopyQueue( ID3D12Device& device );
        /** @brief 그래픽스 큐로 낸 전송의 펜스를 만듭니다. 만들지 못하면 false 입니다. */
        [[nodiscard]] bool createDirectFence( ID3D12Device& device );
        /** @brief 남은 작업을 모두 끝난 것으로 걷습니다. GPU 가 쉰 뒤에 부릅니다. */
        void retireAll();
        /** @brief 놀고 있는 작업의 얼로케이터와 리스트를 놓습니다. */
        void releaseJobs();
        /** @brief 펜스와 복사 큐를 놓습니다. */
        void releaseQueue();

        /** @brief 복사 큐가 있으면 true 입니다. */
        [[nodiscard]] bool hasCopyQueue() const { return _copyQueue != nullptr; }
        /** @brief 전송을 낼 수 있으면(펜스를 만들었으면) true 입니다. */
        [[nodiscard]] bool isReady() const { return _directFence != nullptr; }
        /** @brief 복사 큐가 작업마다 신호하는 펜스입니다. 복사 큐가 없으면 nullptr 입니다. */
        [[nodiscard]] ID3D12Fence* getCopyFence() const { return _copyFence.Get(); }
        /** @brief 마지막으로 신호한 복사 펜스 값입니다. 어느 스레드에서나 읽습니다. */
        [[nodiscard]] uint64 getCopyFenceValue() const { return _copyFenceValue.load( std::memory_order_acquire ); }

        /**
         * @brief 놀고 있는 전송 작업을 꺼내(없으면 만들어) 얼로케이터와 리스트를 열어 줍니다. 어느 스레드에서나, 락 없이 부른다(작업은 호출자 것이다).
         * @param type DIRECT(그래픽스 큐) 또는 COPY(복사 큐, `hasCopyQueue` 가 참일 때만)입니다. 종류마다 놀고 있는 목록이 따로다.
         * @return 열었으면 true. 만들거나 Reset 하지 못했으면 이유를 로그로 남기고 false 입니다.
         */
        [[nodiscard]] bool beginJob( ID3D12Device& device, D3D12_COMMAND_LIST_TYPE type, Job& outJob );
        /**
         * @brief 리스트를 닫아 즉시 큐에 내고 전송 펜스를 올린 뒤 시리얼을 매깁니다. 완료를 기다리지 않습니다(계약 2). 어느 스레드에서나 부릅니다.
         * @param graphicsQueue DIRECT 작업을 내는 큐입니다.
         * @param outSignalHr 펜스 Signal 의 결과입니다. 실패면 리스트는 큐에 났지만 끝을 알 수 없다 — 부르는 쪽이 장치 소실로 보고한다.
         * @return 시리얼입니다. 닫거나 신호하지 못했으면 0 입니다.
         */
        [[nodiscard]] uint64 submit( ID3D12CommandQueue& graphicsQueue, Job job, const utf8* pWhere, HRESULT& outSignalHr );
        /** @brief 전송 펜스를 지난(또는 내지 못한) 작업을 놀고 있는 작업 목록으로 돌려놓습니다. */
        void recycle( Job&& job );
        /** @brief 펜스가 지난 작업을 앞에서부터 걷어 워터마크를 올립니다. 기다리지 않습니다. 잃은 장치면 부르지 않습니다. */
        void retireCompleted();
        /**
         * @brief @p graphicsQueue 가 지금까지 복사 큐에 낸 일을 GPU 에서 기다리게 합니다(`ID3D12CommandQueue::Wait`). 새로 낸 복사가 없으면 아무것도 하지 않습니다. 어느 스레드에서나 부릅니다.
         * @details 그래픽스 큐에 일을 내기 직전에 부른다(`D3D12RHIDevice::flushPendingUploads` · DIRECT 작업의 `submit`). 그 뒤에 낸 그리기 · 구간 쓰기 · 되읽기가 복사 큐의 첫 업로드를 앞지르지 않는다.
         */
        void waitForCopyQueue( ID3D12CommandQueue& graphicsQueue );

    private:
        /// @brief 복사 큐(COPY)입니다. 처음 올리는 텍스처의 업로드를 낸다(`D3D12RHIDevice::shouldUploadOnCopyQueue`). 만들지 못하면 비어 있고 능력 `_bCopyQueue` 가 거짓이며 업로드는 그래픽스 큐로 간다.
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> _copyQueue;
        /// @brief 복사 큐가 작업마다 신호하는 펜스입니다. `_directFence` 와 따로다 — 두 큐가 한 펜스를 신호하면 늦게 낸 쪽의 값이 먼저 올라 앞선 제출이 끝난 것처럼 보인다.
        Microsoft::WRL::ComPtr<ID3D12Fence> _copyFence;
        atomic<uint64>                      _copyFenceValue;  ///< 마지막으로 신호한 복사 펜스 값(`_submitMutex` 안에서 올리고 아무 데서나 읽는다)
        atomic<uint64>                      _copyWaitedValue; ///< 그래픽스 큐가 이미 기다린 복사 펜스 값(`waitForCopyQueue`)
        /// @brief 그래픽스 큐로 낸 전송의 펜스입니다. 프레임 펜스와 따로 두어 전송 완료를 프레임 없이도 알 수 있습니다. 전송마다 한 값을 올립니다(`submit`).
        Microsoft::WRL::ComPtr<ID3D12Fence> _directFence;
        UINT64 _directFenceValue            SW_GUARDED_BY( _submitMutex ); ///< 마지막으로 올린 `_directFence` 값
        /**
         * @brief 전송의 큐 제출 · 펜스 올리기 · 시리얼 발급을 직렬화합니다(계약 5).
         * @details 잡는 순서는 `_submitMutex` → `_pendingJobs` 의 잎 락 하나입니다. 링 할당, 소스 복사, 리스트 기록은 이 락 밖에서 합니다.
         */
        mutex _submitMutex;
        /// @brief 제출 순서대로 쌓인 전송 작업입니다. 전송 펜스가 앞에서부터 연속으로 지난 만큼 워터마크를 올립니다(`retireCompleted`).
        RHITransferFenceQueue<Job> _pendingJobs;
        /// @brief 놀고 있는 전송 작업입니다(복사 큐 쪽은 COPY 얼로케이터 · 리스트).
        RHITransferJobPool<Job> _freeJobs;
    };

    /**
     * @class D3D12RHIDevice
     * @brief Direct3D 12 그래픽스 디바이스 구현입니다(bindless 지원).
     */
    class D3D12RHIDevice : public IRHIDevice
    {
    public:
        /**
         * @struct RecordingState
         * @brief "지금 이 커맨드 리스트가 기록 중" 인 상태입니다. 디바이스 전역이 아니라 리스트(컨텍스트)마다 있어야 합니다.
         * @details 리스트(`D3D12RHICommandContext::_ownState`)가 자기 것을 소유하므로 리스트끼리 독립이고 병렬로 기록할 수 있다. 디바이스 전역에
         *          두면 모든 기록이 한 상태를 나눠 써서 병렬 기록이 서로의 바인딩을 덮어쓴다. 스왑체인 리소스 상태처럼 "실제 GPU
         *          리소스의 상태" 를 나타내는 것은 여기 넣지 않는다. 그것은 디바이스와 리소스 전역에 속한다.
         */
        struct RecordingState
        {
            /**
             * @struct SlotTableState
             * @brief 바인드 포인트(그래픽스, 컴퓨트) 하나의 t/u 슬롯 테이블 상태입니다. 언리얼 FD3D12DescriptorCache 의 SRV/UAV 캐시에 해당합니다.
             * @details 공용 슬롯 표(`RHIShaderSlots`)의 번호를 오프라인 힙의 뷰 핸들로 푼 것이다. 드로우나 디스패치 직전에 flushBindings 가 바뀐
             *          테이블만 온라인(셰이더 가시) 힙 블록에 복사해 루트 테이블로 바인딩한다. 바인딩되지 않은 슬롯은 null 뷰로 채운다.
             */
            struct SlotTableState
            {
                D3D12_CPU_DESCRIPTOR_HANDLE _arrSRV[shaderslot::kSRVSlotCount]{};        ///< t# 의 오프라인 뷰. ptr 이 0이면 바인딩되지 않은 슬롯이다.
                D3D12_CPU_DESCRIPTOR_HANDLE _arrUAV[shaderslot::kComputeUAVSlotCount]{}; ///< u# 의 오프라인 뷰. ptr 이 0이면 바인딩되지 않은 슬롯이다.
                uint8                       _bSRVDirty{ SW_TRUE };                       ///< 새 리스트는 테이블이 없으므로 첫 드로우에서 반드시 확정한다.
                uint8                       _bUAVDirty{ SW_TRUE };
            };

            /// @brief 바인드 포인트별 슬롯 테이블 상태입니다([0] 그래픽스, [1] 컴퓨트). 서로 독립이라 디스패치가 드로우의 바인딩을 지우지 않습니다.
            SlotTableState _arrSlotState[2];
            /// @brief 이 리스트가 빌린 온라인 힙 블록들입니다. 리스트가 닫힐 때 GPU 펜스 뒤에 반납합니다(freeOnlineBlocksDeferred).
            vector<uint32> _listOnlineBlock;
            /// @brief 지금 쓰는 온라인 블록의 커서와 끝입니다(셰이더 가시 힙 인덱스). 같으면 블록이 없다는 뜻입니다.
            uint32 _onlineCursor;
            uint32 _onlineEnd;
            /** @brief _pCommandList 에 실제로 SetPipelineState 가 나간 PSO 핸들입니다(그래픽스든 컴퓨트든 리스트에 하나다). 드로우 · 디스패치가 같은 PSO 면 다시 설정하지 않습니다.
             *  Reset() 직후에는 0 으로 되돌려야 합니다(그 리스트에는 아직 아무 PSO 도 설정되지 않아 캐시가 무효입니다). */
            RHIPipelineStateHandle _boundNativePSO;
            /** @brief 이 리스트에 실제로 건 정점 · 인덱스 버퍼입니다. IA 바인딩은 리스트 Reset 까지 남으므로(PSO 를 바꿔도 그대로) 같은 버퍼를 다시 걸지 않습니다. Reset 때 `_boundNativePSO` 와 함께 비웁니다.
             *  출처: "Resource bindings that are set within a command list or bundle do persist" 와 직접 커맨드 리스트가 상태를 물려받지 않는다는 절 —
             *  https://learn.microsoft.com/en-us/windows/win32/direct3d12/managing-graphics-pipeline-state-in-direct3d-12 ("Graphics pipeline state inheritance"). 간접 드로우 시그니처는 DRAW · DRAW_INDEXED · DISPATCH 인자뿐이라 IA 를 바꾸지 않는다. */
            RHINativeGeometryShadow _geometry;
            RHITextureHandle        _arrActiveColorTarget[kMaxColorAttachments];
            RHITextureHandle        _activeDepthTarget;
            uint8                   _bActiveSwapchainRT : 1;
            uint8                   _bRecording         : 1;
            /**
             * @brief 이 리스트에 명령이 하나라도 기록되었는지 나타냅니다(컨텍스트의 `commandListForRecord` 가 설정합니다).
             * @details 프레임 스트림 조각이 비어 있으면 `executeCommandList` 가 자르지 않는다. 레벨 배리어는 패스 리스트에
             *          들어가므로 레벨 사이의 조각은 항상 비어 있는데, 잘라서 내보내면 큐에 빈 리스트가 나가고 그 제출이 리스트당 약 7µs 다.
             */
            uint8                  _bRecordedAny : 1;
            [[maybe_unused]] uint8 _reserved     : 5;

            /** @brief 아무것도 기록하지 않은 상태로 만듭니다. */
            RecordingState()
                : _arrSlotState{}
                , _listOnlineBlock{}
                , _onlineCursor{ 0 }
                , _onlineEnd{ 0 }
                , _boundNativePSO{ 0 }
                , _geometry{}
                , _arrActiveColorTarget{}
                , _activeDepthTarget{ 0 }
                , _bActiveSwapchainRT{ SW_FALSE }
                , _bRecording{ SW_FALSE }
                , _bRecordedAny{ SW_FALSE }
                , _reserved{ 0 }
            {
            }

            /**
             * @brief 새 기록을 위해 처음 상태로 되돌리되 온라인 블록 목록의 저장소는 남깁니다.
             * @details 앞 기록의 블록은 닫을 때 풀에서 온 빈 벡터와 바꿔 돌려줬다(`D3D12RHIDevice::freeOnlineBlocksDeferred`). 상태를 통째로 새로 만들면 그 벡터를
             *          버려 리스트마다 프레임마다 다시 할당했다. 돌려주지 않은 블록이 남아 있으면 버리지 않고 다음 닫기가 펜스 뒤에 돌려준다.
             */
            void resetForRecording()
            {
                vector<uint32> listOnlineBlock = std::move( _listOnlineBlock );
                *this                          = RecordingState{};
                _listOnlineBlock               = std::move( listOnlineBlock );
            }
        };

        /**
         * @struct CommandListEntry
         * @brief 커맨드 리스트와 그 리스트 전용 얼로케이터 한 쌍입니다.
         * @details D3D12 는 하나의 얼로케이터에 동시에 두 리스트를 기록할 수 없고, 기록 중인 리스트가
         *          있으면 Reset 도 할 수 없다. `RenderGraph::executeParallel` 이 조각마다 리스트를 만들어
         *          여러 스레드에서 동시에 기록하므로, 리스트는 반드시 자기 얼로케이터를 가져야 한다.
         */
        struct CommandListEntry
        {
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> _allocator;
            /// 네이티브 렌더 패스(`BeginRenderPass`)를 부르는 인터페이스로 만든다(Windows 10 1809 런타임부터 늘 있다). 패스마다 QueryInterface 하지 않는다.
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> _list;
            /// @brief 쌍의 종류입니다. DIRECT 는 그래픽스 큐, COMPUTE 는 비동기 컴퓨트 큐에 낸다 — 반납할 풀이 다르다(한 큐의 리스트는 다른 큐에 낼 수 없다).
            D3D12_COMMAND_LIST_TYPE _type{ D3D12_COMMAND_LIST_TYPE_DIRECT };
        };

        friend class D3D12RHICommandContext;
        // ------------------------------------------------------------------------------
        // 1) 수명: 디바이스, 큐, 스왑체인, 프레임
        // ------------------------------------------------------------------------------
        /** @brief 빈 D3D12 디바이스를 만듭니다. @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다). */
        explicit D3D12RHIDevice( uint32 deviceGeneration );
        /** @brief D3D12 자원과 펜스를 해제합니다. */
        ~D3D12RHIDevice() override;

        /** @brief Direct3D 12 디바이스, 커맨드 큐, DXGI 스왑체인, 힙 리소스를 초기화합니다. */
        [[nodiscard]] bool initializeInternal( const RHIDeviceDesc& deviceDesc ) override;

        /** @brief D3D12 자원과 펜스 동기화 객체를 해제합니다. */
        void shutdownInternal() override;
        void savePipelineCacheInternal() override { _pipelineLibrary.saveNow(); }
        /** @brief 스왑체인의 렌더 스레드 역할도 같은 소유자로 맞춥니다. */
        void onRenderThreadRoleChanged( thread::id owner ) override;

        /** @brief 종료 3단계입니다. 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 분리합니다. */
        void detachCommandRecordingInternal() override;

        /** @brief GPU 가 제출된 명령을 모두 끝낼 때까지 펜스로 기다립니다. */
        bool waitIdleInternal() override;

        /** @brief D3D12MA 가 DXGI `QueryVideoMemoryInfo` 로 읽은 이 프로세스의 사용량(로컬과 비로컬)과 로컬 예산을 채웁니다. 할당기가 없으면 false 입니다. */
        [[nodiscard]] bool queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) override;
        /** @brief D3D12MA 메모리 세그먼트 그룹(0 로컬 · 1 비로컬)마다의 통계입니다(`CalculateStatistics` 의 MemorySegmentGroup · `GetBudget`). 할당기가 없으면 비어 있다. */
        [[nodiscard]] optional<vector<RHIMemoryHeapStats>> queryGPUMemoryHeaps() const override;

        bool isFrameStarted() const override { return _frameStreamState._bRecording != SW_FALSE; } // 제거된 장치의 beginFrame 은 리스트를 열지 못한다
        /** @brief `ID3D12Device5::RemoveDevice` 로 장치를 제거합니다. 이후 펜스는 끝난 값(UINT64_MAX)을 돌려주고 호출은 DXGI_ERROR_DEVICE_REMOVED 로 실패한다. */
        bool   debugRemoveDevice() override;
        uint32 readLastBreadcrumbs( uint32* pOutID, uint32 capacity ) override;
        /** @brief DRED 자동 브레드크럼 · 페이지 폴트 할당을 로그로 남깁니다(손실 보고가 처음 한 번 부른다). */
        void reportDeviceFaultInternal() override;

        /** @brief 프레임 스트림 컨텍스트입니다. 백버퍼 패스와 Present 가 여기에 기록합니다. */
        IRHICommandContext* getFrameStreamContext() override;

        /** @brief 백엔드 종류(DirectX12)를 반환합니다. */
        RHIBackend getBackendType() const override { return RHIBackend::DirectX12; }

        /**
         * @brief 온라인(셰이더 가시) 힙 블록 하나를 빌립니다. 슬롯 테이블을 확정할 때 씁니다. 없으면 UINT32_MAX 이며 로그는 한 번만 남깁니다.
         * @details 언리얼의 FD3D12SubAllocatedOnlineHeap 처럼 전역 힙의 뒤쪽 구간을 블록으로 잘라 컨텍스트마다 빌려 준다.
         *          테이블과 텍스처 배열이 같은 힙에 있어야 하기 때문이다(CBV_SRV_UAV 힙은 한 번에 하나만 바인딩할 수 있다).
         *          여러 태스크 스레드가 부르므로 잠근다(블록 단위라 드로우마다 잠기지는 않는다).
         */
        uint32 allocateOnlineBlock();
        /**
         * @brief 기록 상태가 빌린 온라인 블록들을 현재 펜스 뒤에 프리리스트로 돌려보냅니다(리스트가 닫힐 때).
         * @details 블록 벡터를 통째로 옮겨 묶음에 넣는다. 주의: 벡터를 복사해 람다에 캡처하면 그 람다가 SBO 를 넘어
         *          힙으로 간다(리스트마다 프레임마다 두 번). 상태는 빈 벡터(용량은 남아 있다)를 돌려받는다.
         */
        void freeOnlineBlocksDeferred( RecordingState& state );
        /** @brief 오프라인(CPU 전용) 뷰 힙의 index 번째 핸들을 반환합니다. */
        D3D12_CPU_DESCRIPTOR_HANDLE offlineDescriptorAt( uint32 index ) const;
        /** @brief 셰이더 가시 힙의 index 번째 CPU 핸들을 반환합니다(복사 목적지). */
        D3D12_CPU_DESCRIPTOR_HANDLE shaderVisibleCPUAt( uint32 index ) const;
        /** @brief 셰이더 가시 힙의 index 번째 GPU 핸들을 반환합니다(루트 테이블 인자). */
        D3D12_GPU_DESCRIPTOR_HANDLE shaderVisibleGPUAt( uint32 index ) const;
        /** @brief 스왑체인이 만든 백버퍼 포맷입니다. 백버퍼 PSO 의 렌더 타깃 포맷이 여기서 나옵니다. */
        RHIFormat     getBackBufferFormat() const override { return _swapChain.getFormat(); }
        RHIColorSpace getBackBufferColorSpace() const override { return _swapChain.getColorSpace(); }
        void          refreshDisplayOutputSupport() override { _swapChain.refreshDisplayOutputSupport(); }

        RHIPhysicalExtent getBackBufferImageExtent() const override { return _swapChain.getImageExtent(); }

        /**
         * @brief 루트 시그니처의 무제한 텍스처 배열 테이블(t0 space1)로 g_SwBindlessTexture2D[] 를 샘플링합니다. SM6.6 힙 인덱싱이 아닙니다.
         * @details 늘 참이다 — 루트 시그니처를 만들지 못하면 `createGlobalResources` 가 실패해 장치가 초기화되지 않는다.
         */
        bool supportsNativeBindlessSampling() const override { return true; }

        /** @brief 힙 슬롯 @p index 에 그 종류(텍스처 · 버퍼)의 뷰가 등록돼 있으면 true 입니다. 텍스처와 버퍼는 힙 하나를 나눠 쓴다. */
        bool isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const override;

        /** @brief DXGI 에 대응이 있는 형식은 FL11 이 샘플링을 보장합니다(ASTC · ETC2 는 대응이 없다). */
        bool supportsTextureFormat( RHIFormat format ) const override { return DXGIFormatRow::toNative( format ) != DXGI_FORMAT_UNKNOWN; }

        /** @brief 정적 테이블에 런타임 값(네이티브 bindless)을 반영해 반환합니다. */
        RHICapabilities getCapabilities() const override
        {
            RHICapabilities caps              = RHIAvailability::getStaticCapabilities( RHIBackend::DirectX12 );
            caps._bNativeBindless             = SW_TRUE;
            caps._bWaveOperations             = _bWaveOperations;
            caps._bVertexPipelineShaderWrites = _bVertexPipelineShaderWrites;
            caps._bGPUBreadcrumbs             = _arrBreadcrumb[0]._address != 0 ? SW_TRUE : SW_FALSE;
            caps._bAsyncCompute               = _asyncComputeQueue.isReady() ? SW_TRUE : SW_FALSE;
            caps._bCopyQueue                  = _transferQueue.hasCopyQueue() ? SW_TRUE : SW_FALSE;
            caps._bPlacedTextures             = SW_TRUE; // RT · DS 전용 힙은 모든 리소스 힙 등급이 받는다
            caps._displayOutputSupport        = _swapChain.getDisplayOutputSupport()._mask;
            caps._displayMaxLuminanceNits     = _swapChain.getDisplayOutputSupport()._maxLuminanceNits;
            return caps;
        }

        /** @brief 백엔드 이름을 반환합니다. */
        const utf8* getBackendName() const override { return "Direct3D 12"; }
        /** @brief 독립 커맨드 리스트를 만듭니다. */
        unique_ptr<IRHICommandList> createCommandList() override;

        /** @brief 프레임을 엽니다. 링 슬롯이 풀릴 때까지 기다리고 프레임 스트림 리스트를 엽니다. 백버퍼 클리어는 beginRenderPass(`kRHIBackBufferTexture`)가 합니다. */
        void beginFrameInternal() override;
        void endFrameInternal( bool bVsync, bool bPresent ) override;
        void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const override;

        uint32             getTimestampSlotCount() const override;
        [[nodiscard]] bool readGPUClockNanos( int64& outGPUNanos ) override;
        bool               isGPUClockReadCheap() const override { return true; }
        /** @brief 컴퓨트 큐 타임스탬프를 직접 큐 시계로 읽을 수 있는지입니다(`measureComputeQueueClock` 이 힙을 만들 때 정한다). */
        bool isComputeQueueTimestampComparable() const override { return _bComputeTimestampComparable.load( std::memory_order_relaxed ) != SW_FALSE; }

        /** @brief 타임스탬프 쿼리 힙을 반환합니다. 준비되지 않았으면 nullptr 입니다. */
        ID3D12QueryHeap* getTimestampHeap() const { return _timestampHeap.Get(); }
        /** @brief 이번 프레임이 쓰는 쿼리 구간의 시작 인덱스를 반환합니다. */
        uint32 getTimestampBase() const { return _frameFenceRing.getTimestampBase(); }
        /** @brief 슬롯 하나를 기록했다고 표시합니다. 여러 패스 스레드가 동시에 부를 수 있습니다. */
        void               markTimestampWritten( uint32 slotIndex ) { _timestampRing.markWritten( slotIndex ); }
        void               markComputeQueueTimestampWritten( uint32 slotIndex ) { _timestampRing.markComputeQueueWritten( slotIndex ); }
        [[nodiscard]] bool resizeInternal( RHILogicalExtent extent ) override;
        /** @brief 이미지를 실제 크기로 만들고 DXGI 가 창에 맞춰 늘려 보인다 — 개발 강제 회전을 받는다. */
        [[nodiscard]] bool supportsForcedSurfaceTransform() const override { return true; }
        /** @brief DXGI 는 스왑체인 포맷 · 색 공간을 모니터 능력과 따로 정한다. 그래서 개발 강제 HDR 출력을 받는다. */
        [[nodiscard]] bool                      supportsForcedHDROutput() const override { return true; }
        [[nodiscard]] bool                      setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata ) override;
        [[nodiscard]] bool                      setDisplayMetadataInternal( const RHIDisplayMetadata& metadata ) override { return _swapChain.setDisplayMetadata( metadata ); }
        [[nodiscard]] unique_ptr<IRHISwapChain> buildSwapChainInternal( const RHISwapChainDesc& desc ) override;
        [[nodiscard]] IRHISwapChain*            attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain ) override;
        void                                    resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) override;
        void                                    destroySwapChainInternal( IRHISwapChain& swapChain ) override;
        [[nodiscard]] bool                      prepareSwapChainImageInternal( IRHISwapChain& swapChain ) override { return useSwapChain( &swapChain ).isBackBufferReady(); }

        void executeCommandListInternal( IRHICommandList* pCmdList ) override;
        /** @brief COMPUTE 종류의 리스트를 만듭니다. 컴퓨트 큐가 없으면(만들지 못한 장치) 오류를 남기고 nullptr 입니다. */
        unique_ptr<IRHICommandList> createAsyncComputeCommandList() override;
        /** @brief 그래픽스 일을 큐에 내고 신호 → 컴퓨트 큐가 기다리고 실행 → 컴퓨트 펜스 신호. 그 값을 돌려준다. */
        RHIQueueSyncPoint submitAsyncComputeInternal( IRHICommandList* pCmdList ) override;
        /** @brief 그 전 그래픽스 일을 큐에 낸 뒤 그래픽스 큐가 컴퓨트 펜스 값을 기다리게 합니다. */
        void waitForAsyncCompute( RHIQueueSyncPoint point ) override;

        /**
         * @brief 병렬 기록용 커맨드 리스트와 전용 얼로케이터 한 쌍을 풀에서 빌립니다.
         * @details 풀에 남은 것이 없으면 새로 만든다. 풀로 돌아온 항목은 이미 GPU 펜스를 통과한 것이라
         *          곧바로 Reset 해도 안전하다. 여러 태스크 스레드가 동시에 부르므로 안에서 잠근다.
         */
        CommandListEntry acquireCommandListEntry( D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT );
        /**
         * @brief 다 쓴 리스트와 얼로케이터 쌍을 GPU 가 끝낸 뒤 풀로 돌려보냅니다.
         * @details 제출 직후 파괴되더라도 GPU 는 아직 그 얼로케이터의 커맨드 메모리를 읽고 있다.
         *          그래서 해제 큐에 실어 현재 펜스가 통과한 다음에 재사용 풀로 되돌린다.
         */
        void releaseCommandListEntryDeferred( CommandListEntry&& entry );
        /** @brief 여유 쌍(DIRECT)이 모자라는 수입니다. */
        [[nodiscard]] uint32 countMissingSpareCommandListsInternal( uint32 recordedListCount ) const override;
        /** @brief DIRECT 쌍을 @p listCount 개 만들어 풀에 넣습니다. */
        void createSpareCommandListsInternal( uint32 listCount ) override;
        /** @brief 닫힌 리스트와 전용 얼로케이터 한 쌍을 새로 만듭니다(어느 스레드든). 만들지 못하면 빈 쌍입니다. */
        CommandListEntry createCommandListEntry( D3D12_COMMAND_LIST_TYPE type );

    private:
        struct OffscreenTargetView;

        // 루트 시그니처. 언리얼 FD3D12RootSignature 와 같은 배치다. b# 는 루트 CBV(GPU 주소)이고, t#/u# 슬롯은 디스크립터 테이블이다
        // (오프라인 힙의 뷰를 드로우 직전 온라인 블록에 복사해 바인딩한다. FD3D12DescriptorCache). 텍스처 배열(t0 space1)은 힙 시작을
        // 가리키는 테이블이다. 예산은 shaderslot::dx12 (25/64 dword)이고, 슬롯을 늘려도 테이블 안이라 예산이 늘지 않는다.
        // 슬롯 번호는 binding_slots.h(shaderslot)가 정한다. 드로우별 데이터는 GPUScene 버퍼의 원소라 바인딩은 배치마다 한 번이다.
        static constexpr uint32 kCBVRootParam0             = 0;                                                     ///< b0..b(N-1) 루트 CBV
        static constexpr uint32 kSRVTableParam             = kCBVRootParam0 + shaderslot::kConstantBufferSlotCount; ///< t0..t(N-1) space0 테이블
        static constexpr uint32 kUAVTableParam             = kSRVTableParam + 1;                                    ///< u0..u(N-1) space0 테이블
        static constexpr uint32 kBindlessTextureTableParam = kUAVTableParam + 1;                                    ///< t0/u0 space1 무제한 텍스처 배열 테이블
        static constexpr uint32 kRootConstantsParam        = kBindlessTextureTableParam + 1;                        ///< b0 space2 32비트 루트 상수 (set*RootConstants)
        static constexpr uint32 kRootParameterCount        = kRootConstantsParam + 1;
        static_assert( kRootParameterCount == shaderslot::dx12::kRootCBVCount + shaderslot::dx12::kRootTableCount + 1,
                       "루트 파라미터 배치가 shaderslot::dx12 예산 계산과 어긋난다" );
        /// @brief 슬롯 테이블 하나의 최대 원소 수입니다(t 테이블과 u 테이블 중 큰 쪽).
        static constexpr uint32 kMaxSlotTableSize = shaderslot::kSRVSlotCount > shaderslot::kComputeUAVSlotCount ? shaderslot::kSRVSlotCount : shaderslot::kComputeUAVSlotCount;

        /// @brief 오프스크린 텍스처와 RTV, SRV 핸들입니다. 만든 뒤에는 바뀌지 않는다(상태는 `D3D12TextureRecord::_state`).
        struct OffscreenTextureRecord
        {
            D3D12_CPU_DESCRIPTOR_HANDLE _rtvHandle{};
            D3D12_CPU_DESCRIPTOR_HANDLE _dsvHandle{};
            uint32                      _rtvIndex{ 0 };
            uint32                      _dsvIndex{ 0 };
            /// @brief (밉, 면) 의 RTV, DSV 칸 번호와 그 디스크립터입니다. 칸 `mip * _info._arraySize + slice - 1` 이 그 자리다((0, 0) 은 `_rtvIndex`, `_dsvIndex`). 하나뿐이면 비어 있습니다.
            /// 밉마다 RTV · DSV 를 만든다(다운샘플 체인이 밉 하나에 그린다).
            /// @details 핸들을 함께 든다 — 기록 경로는 쪽 목록(`OffscreenViewHeap`)을 잠그지 않고 읽어야 하므로 번호로 다시 찾지 않는다.
            vector<uint32>                      _listExtraRTVIndex;
            vector<uint32>                      _listExtraDSVIndex;
            vector<D3D12_CPU_DESCRIPTOR_HANDLE> _listExtraRTVHandle;
            vector<D3D12_CPU_DESCRIPTOR_HANDLE> _listExtraDSVHandle;
            DXGI_FORMAT                         _format = DXGI_FORMAT_UNKNOWN; ///< 뷰 포맷(깊이면 DSV 포맷). 서술의 포맷과 다르다
            RHITextureInfo                      _info{};                       ///< 만들 때의 서술(`RHITextureInfo::fromDesc`). 크기 · 밉 수 · 면 수의 유일한 사본이며 `describeTextureNative` 가 그대로 돌려준다
            uint8                               _bHasRTV  : 1;
            uint8                               _bHasDSV  : 1;
            [[maybe_unused]] uint8              _reserved : 6;
        };

        /// @brief 텍스처 · 버퍼 레코드의 추적 상태입니다(`RHITrackedState` — Vulkan 이미지 레이아웃과 같은 형식).
        using TrackedState = RHITrackedState<D3D12_RESOURCE_STATES>;

        /// @brief 텍스처 핸들 테이블의 칸입니다. 표에 오르는 길은 `createTextureResource` 하나이고, 핸들을 돌려주기 전에 뷰 · 상태를 붙인다.
        struct TextureRecord
        {
            Microsoft::WRL::ComPtr<ID3D12Resource>            _resource;
            OffscreenTextureRecord                            _offscreen{};     ///< 뷰 · 서술(만든 뒤에는 바뀌지 않는다)
            RHITrackedSubresourceState<D3D12_RESOURCE_STATES> _state;           ///< 서브리소스(밉 × 면) 단위 상태
            RHITextureTransferSerials                         _transferSerials; ///< 이 텍스처에 낸 전송(업로드 · 읽기 원본)의 첫 · 마지막 시리얼(bindless 등록 보호와 파괴 지연이 읽는다)
        };

        /// @brief 버퍼 핸들 테이블의 칸입니다. 구조 버퍼(`createBuffer(Structured)`)만 상태를 추적한다.
        struct BufferRecord
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _resource;
            TrackedState                           _state;
            uint8                                  _bTrackedState{ SW_FALSE };
            /// @brief 링 상수 버퍼의 매핑 주소 · 프레임 칸 크기입니다(다른 버퍼는 null · 0). 만들 때 정하고 바뀌지 않는다 — 쓰기(`updateConstantBuffer`)가 등록표 잠금 없이 읽는다.
            void*  _pConstantMapped{ nullptr };
            uint32 _constantAlignedSize{ 0 };
            /// @brief 칸 크기 @p alignedSize 인 링 상수 버퍼 리소스의 전체 바이트(칸 × 프레임 수)입니다. 만들 때와 쓰기 검사가 같은 식을 쓴다 — 쓸 때마다 `GetDesc` 를 부르지 않는다.
            [[nodiscard]] static constexpr uint64 computeConstantRingBytes( uint32 alignedSize ) { return static_cast<uint64>( alignedSize ) * constant::render::kMaxFrameCountInFlight; }
            /// @brief 스테이징 업로드(`updateBufferRegions`)가 끝낸 뒤 둘 읽기 상태입니다 — 구조 버퍼는 셰이더 읽기, 정점 버퍼는 정점 + 셰이더 읽기, 인덱스 버퍼는 인덱스 읽기.
            D3D12_RESOURCE_STATES _uploadReadState{ D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE };
        };

        /// @brief 기록 경로가 오프스크린 레코드에서 읽는 항목입니다. `tryGetOffscreenTargetView` 가 복사해 줍니다.
        struct OffscreenTargetView
        {
            D3D12_CPU_DESCRIPTOR_HANDLE _rtvHandle{}; ///< 고른 면의 RTV(없으면 0)
            D3D12_CPU_DESCRIPTOR_HANDLE _dsvHandle{}; ///< 고른 면의 DSV(없으면 0)
            DXGI_FORMAT                 _format = DXGI_FORMAT_UNKNOWN;
            RHIPhysicalExtent           _extent{}; ///< 고른 밉의 크기
            uint8                       _bHasRTV{ SW_FALSE };
            uint8                       _bHasDSV{ SW_FALSE };
            uint8                       _bSliceInRange{ SW_FALSE }; ///< 고른 (밉, 면) 이 범위 안에 있고 그 뷰가 있다.
        };

        /// @brief 네이티브 PSO 와 루트 시그니처입니다.
        struct D3D12PipelineStateRecord
        {
            Microsoft::WRL::ComPtr<ID3D12PipelineState> _pso;
            RHIVertexLayout                             _vertexLayout;                                    ///< 셰이더가 읽는 정점 버퍼 슬롯과 입력을 지은 메시 정점 형식(드로우가 `RHIGeometryBindings::bindVertexBuffersForDraw` 에 넘긴다)
            D3D_PRIMITIVE_TOPOLOGY                      _topology{ D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST }; ///< 드로우가 거는 위상입니다
            uint8                                       _stencilRef{ 0 };                                 ///< PSO 를 걸 때 함께 거는 스텐실 참조 값입니다(`OMSetStencilRef`)

            /** @brief 드로우 · 디스패치의 `requirePipeline` 이 함께 쓰는 판정입니다(그래픽스 · 컴퓨트가 같은 칸에 PSO 를 든다). */
            static bool hasPipeline( const D3D12PipelineStateRecord& record ) { return record._pso != nullptr; }
        };

        // 셰이더 가시 힙 하나는 [레지스트리 구간 | 온라인 블록 구간]으로 나뉜다. 레지스트리는 bindless 인덱스가 곧 힙 슬롯이다(텍스처 배열이 힙 시작을
        // 가리킨다). 온라인 구간은 슬롯 테이블을 확정하는 블록들이다(컨텍스트가 빌리고 펜스 뒤 반납한다). 언리얼의 bindless 힙과 서브할당
        // 온라인 힙을 나누는 방식과 같다. 오프라인(CPU 전용) 힙은 레지스트리와 같은 인덱스 공간에 null 뷰 둘을 더한 것이다.
        static constexpr uint32 kMaxShaderVisibleDescriptors = shaderslot::bindless::kDx12DescriptorHeapSize; ///< 셰이더가 첨자를 이 크기로 마스크한다
        static constexpr uint32 kBindlessDescriptorCapacity  = constant::render::kBindlessIndexCapacity;
        static constexpr uint32 kOnlineBlockDescriptorCount  = 512;
        static constexpr uint32 kOnlineBlockCount            = ( kMaxShaderVisibleDescriptors - kBindlessDescriptorCapacity ) / kOnlineBlockDescriptorCount;
        /// @brief bindless 구간의 링 사본 수입니다(프레임 링 슬롯마다 한 벌 — 감사 R-6). 0 번은 힙 시작, 나머지는 온라인 블록 뒤에 잇는다(`getBindlessRingBase`).
        static constexpr uint32 kBindlessRingCopyCount = constant::render::kMaxFrameCountInFlight;
        /// @brief 셰이더 가시 힙의 실제 칸 수입니다(bindless 구간 + 온라인 블록 + 링 사본 둘).
        static constexpr uint32 kShaderVisibleHeapDescriptorCount = kMaxShaderVisibleDescriptors + ( kBindlessRingCopyCount - 1u ) * kBindlessDescriptorCapacity;
        /** @brief 링 슬롯 @p slot 의 bindless 구간이 셰이더 가시 힙에서 시작하는 칸입니다. 루트 텍스처 테이블이 이 칸을 가리킨다. */
        static constexpr uint32 getBindlessRingBase( uint32 slot )
        {
            return ( slot % kBindlessRingCopyCount ) == 0 ? 0u : kMaxShaderVisibleDescriptors + ( ( slot % kBindlessRingCopyCount ) - 1u ) * kBindlessDescriptorCapacity;
        }
        static constexpr uint32 kOfflineNullSRVIndex    = kBindlessDescriptorCapacity;     ///< 바인딩되지 않은 t 슬롯을 채우는 null 버퍼 SRV
        static constexpr uint32 kOfflineNullUAVIndex    = kBindlessDescriptorCapacity + 1; ///< 바인딩되지 않은 u 슬롯을 채우는 null 버퍼 UAV
        static constexpr uint32 kOfflineDescriptorCount = kBindlessDescriptorCapacity + 2;
        /// @brief 레지스트리 0번은 null Texture2D SRV 로 비워 둡니다. 등록은 1번부터 받습니다.
        /// @details 이 힙은 CBV, 버퍼 SRV, 텍스처 SRV, UAV 가 한 인덱스 공간을 씁니다. 0 으로 초기화된 텍스처 인덱스(머티리얼 없는 배치의 폴백 원소 등)가
        ///          그 위치의 상수 버퍼나 구조 버퍼를 Texture2D 로 읽으면 값이 정의되지 않습니다(채널마다 NaN). null 뷰는 0 을 읽습니다.
        static constexpr uint32 kNullTextureBindlessIndex = 0;
        static_assert( kOnlineBlockDescriptorCount >= kMaxSlotTableSize, "온라인 블록이 슬롯 테이블 하나보다 작다" );

        /// @brief 힙 슬롯에 등록된 버퍼와 텍스처입니다. 버퍼 · 텍스처 · 구간은 공용 칸 값이고(구간 크기는 쓰지 않아 0) 자원 · 힙 핸들만 이 백엔드 것이다.
        struct BindlessResourceRecord
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _resource;
            D3D12_CPU_DESCRIPTOR_HANDLE            _cpuHandle{};        ///< 셰이더 가시 힙의 핸들(텍스처 배열이 인덱스로 읽는 위치)
            D3D12_CPU_DESCRIPTOR_HANDLE            _offlineCPUHandle{}; ///< 오프라인 힙의 같은 뷰. 슬롯 테이블 복사 원본이다(가시 힙은 복사 원본이 될 수 없다).
            RHIBindlessResourceEntry               _entry{};            ///< 구간 오프셋은 `registerBindlessBufferSRV( RHIBufferSlice )` 때만 0 이 아니다

            /** @brief `RHIBindlessRegistry` 가 "이 칸이 비었는가" 를 묻는 데 씁니다(핸들 값은 번호에서 나오므로 보지 않는다). */
            bool operator==( const BindlessResourceRecord& other ) const { return _resource.Get() == other._resource.Get() && _entry == other._entry; }
            /** @brief 자원을 부술 때 이 칸을 찾는 주인입니다(`RHIBindlessRegistry::unregisterBuffer` · `releaseTexture`). */
            RHIBindlessOwner getBindlessOwner() const { return _entry.getBindlessOwner(); }
        };

        // 버퍼 갱신(updateBufferRegions) 전용 프레임 링 슬롯. 매 호출마다 업로드 힙과 커맨드 리스트를
        // 새로 만들지 않도록 재사용한다. 이 슬롯은 prepareRecordingSlot() 이 이미 보장한 프레임 링 안전성에
        // 편승한다(같은 인덱스를 다시 쓸 때는 constant::render::kMaxFrameCountInFlight 프레임 전 제출이 이미 GPU 에서 끝났다).
        // 텍스처 전송(submitTexture*)은 이 슬롯을 쓰지 않는다 — 전송 작업과 스테이징 링이 따로 있다(`D3D12TransferQueue`, `D3D12StagingRing`).
        /**
         * @struct StructuredUploadSlot
         * @brief 버퍼 갱신(updateBufferRegions)이 쓰는 프레임 링 슬롯 하나입니다. 스테이징 힙과 복사 얼로케이터, 리스트로 이루어집니다.
         * @details 한 프레임 안에서 여러 번 불린다(GPUScene 만 해도 인스턴스, 배치 테이블, 간접 인자, 머티리얼 그룹). 그래서
         *          얼로케이터는 펜스 구간마다 한 번만 Reset 하고(_resetFence), 스테이징은 bump
         *          오프셋으로 이어서 쓴다(_uploadOffset). 주의: 호출마다 둘 다 처음부터 다시 쓰면 두 번째 호출이
         *          첫 번째 복사가 아직 실행 중인 얼로케이터를 Reset 한다("allocator is being reset [in use]"
         *          후 디바이스 제거, 세그폴트).
         */
        struct StructuredUploadSlot
        {
            Microsoft::WRL::ComPtr<ID3D12Resource>            _uploadHeap;
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    _copyAllocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> _copyCommandList;
            void*                                             _pMapped{ nullptr };
            uint64                                            _capacity{ 0 };
            uint64                                            _uploadOffset{ 0 };        ///< 이번 펜스 구간에서 쓴 스테이징 바이트
            uint64                                            _resetFence{ UINT64_MAX }; ///< 마지막으로 얼로케이터를 Reset 한 펜스 구간. 처음이면 UINT64_MAX
            uint8                                             _bFrameCopies{ SW_FALSE }; ///< 이 스테이징을 읽는 복사를 프레임 스트림에 기록했고 프레임을 아직 내지 않았다 — 펜스 값이 올라도 되감지 않는다
        };

        /** @brief 영속 매핑한 스테이징 버퍼 하나입니다(링 · 단독 버퍼). 업로드 링은 UPLOAD 힙, 되읽기 링은 READBACK 힙이다. */
        struct D3D12StagingBuffer
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _resource;
            uint8*                                 _pMapped{ nullptr };

            [[nodiscard]] bool isValid() const { return _resource != nullptr; }
        };
        /// @brief 구간 시작은 `D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT`(512)의 배수라 텍스처 복사의 배치 오프셋 규칙을 그대로 만족한다(`RHIStagingRing`).
        using D3D12StagingRing = RHIStagingRing<D3D12StagingBuffer>;

        /// @brief 읽기 하나가 들고 있는 것입니다. 읽기 힙 버퍼와 그 안의 배치, 결과를 꺼낼 때 필요한 배치입니다(`takeTextureReadback` 이 Map 해서 읽습니다).
        struct TextureReadbackRecord
        {
            RHIStagingSpan                     _span{};      ///< 되읽기 링의 구간(가져가거나 버릴 때까지 쥔다)
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT _footprint{}; ///< 링 안 배치(`Offset` 은 링 버퍼 시작에서 센다)
            RHITextureMipSpan                  _layout{};
            UINT                               _rowCount{ 0 };
            uint8                              _bDepth{ SW_FALSE };
            UINT64                             _rowSize{ 0 };
        };

        /**
         * @brief 온라인 힙 블록의 발급기입니다. 컨텍스트가 빌려 슬롯 테이블을 확정하고, 리스트가 닫히면 펜스 뒤에 돌아옵니다. 기록 워커들이 함께 부른다.
         */
        class OnlineBlockPool final
        {
        public:
            /** @brief 모든 블록이 빈 상태로 시작합니다(장치 초기화). */
            void initialize();
            /** @brief 블록을 모두 버립니다(장치 종료 — 힙이 사라진다). */
            void shutdown();
            /** @brief 블록 하나를 빌립니다. 바닥났으면 @p fence 가 지난 묶음을 먼저 거두고, 그래도 없으면 `UINT32_MAX` 입니다. */
            uint32 allocate( ID3D12Fence& fence );
            /** @brief @p inoutListBlock 을 펜스 값 @p fenceValue 뒤에 돌아올 묶음으로 옮깁니다. 받은 벡터는 비고 앞서 쓰던 용량을 받는다. */
            void freeDeferred( vector<uint32>& inoutListBlock, uint64 fenceValue );
            /** @brief 펜스가 지난 묶음의 블록을 프리리스트로 돌려보냅니다. 펜스 완료 값을 읽는 지점에서 부릅니다. */
            void recycleCompleted( uint64 completedFence );

        private:
            /** @brief 펜스를 기다리는 블록 묶음입니다. 리스트가 닫힐 때 상태의 블록 벡터를 통째로 옮겨 옵니다. */
            struct RecycleBatch
            {
                uint64         _fence{ 0 };
                vector<uint32> _listBlock;
            };

            /** @brief `recycleCompleted` 의 본문입니다. */
            void recycleCompletedLocked( uint64 completedFence ) SW_REQUIRES_LOCK( _mutex );

        private:
            mutex                                           _mutex;
            uint8 _bExhaustedLogged                         SW_GUARDED_BY( _mutex ){ SW_FALSE }; ///< 바닥났다는 오류를 한 번만 남기는 래치
            IDAllocator<uint32, IDPolicy::Reuse> _freeBlock SW_GUARDED_BY( _mutex );
            vector<RecycleBatch> _listPendingRecycle        SW_GUARDED_BY( _mutex );
            vector<vector<uint32>> _listEmptyList           SW_GUARDED_BY( _mutex ); ///< 돌아온 빈 벡터이며 용량을 남겨 둔다
        };

        /**
         * @brief 오프스크린 RTV · DSV 힙입니다. 텍스처의 뷰를 만들고 놓은 칸을 다시 씁니다(텍스처 생성 · 파괴만 잠근다 — 기록 경로는 레코드의 핸들만 읽는다).
         */
        class OffscreenViewHeap final
        {
        public:
            /**
             * @brief @p pResource 의 (밉, 면)마다 RTV(@p desc 가 렌더 타깃이면) · DSV(@p dsvFormat 이 있으면)를 만들어 @p outRecord 에 적습니다.
             * @return 쪽을 만들지 못하면(힙 메모리 부족) 받은 칸을 모두 돌려주고 false 입니다.
             */
            [[nodiscard]] bool createViews( ID3D12Device& device, ID3D12Resource* pResource, const RHITextureDesc& desc, DXGI_FORMAT colorFormat, DXGI_FORMAT dsvFormat, bool bDepth,
                                            OffscreenTextureRecord& outRecord );
            /** @brief 레코드가 받은 RTV · DSV 칸을 모두 돌려줍니다. 뷰를 붙이기 전의 레코드면 돌려줄 것이 없다(`_bHasRTV` · `_bHasDSV` · 추가 목록만 본다). */
            void releaseViews( const OffscreenTextureRecord& record );
            /** @brief 쪽과 칸을 모두 놓습니다(장치 종료). */
            void shutdown();

        private:
            /** @brief 한 종류(RTV 나 DSV)의 쪽 목록과 칸 발급기입니다. 쪽은 늘기만 한다. */
            struct ViewPageList
            {
                /// @brief 쪽 하나의 칸 수입니다. 칸이 모자라면 쪽을 하나 더 만든다 — 상한이 없다(언리얼 `FD3D12OfflineDescriptorManager` 의 힙 목록과 같다).
                ///        면마다 칸 하나를 쓴다(큐브 하나가 여섯). 크기는 비용이 아니라 힙 생성 횟수만 정한다.
                static constexpr uint32 kPageSize = 64;

                uint32                                               _nextSlot{ 0 };
                IDAllocator<uint32, IDPolicy::Reuse>                 _freeSlot;
                vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>> _listPage;

                /** @brief 칸 하나를 받고 그 디스크립터를 줍니다. 쪽이 모자라면 하나 더 만들고, 만들지 못하면 false 입니다. */
                [[nodiscard]] bool allocate( ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE heapType, uint32& outSlot, D3D12_CPU_DESCRIPTOR_HANDLE& outHandle );
            };

            /** @brief `releaseViews` 의 본문입니다. */
            void releaseViewsLocked( const OffscreenTextureRecord& record ) SW_REQUIRES_LOCK( _mutex );

        private:
            mutex             _mutex;
            ViewPageList _rtv SW_GUARDED_BY( _mutex );
            ViewPageList _dsv SW_GUARDED_BY( _mutex );
        };

        /**
         * @brief 디스크 파이프라인 라이브러리(`ID3D12PipelineLibrary`)입니다 — Vulkan 파이프라인 캐시와 같은 자리 · 같은 파일 규칙(`RHIPipelineCacheFile`)입니다.
         * @details 지원하지 않는 드라이버(`D3D12_SHADER_CACHE_SUPPORT_LIBRARY` 없음)나 검증 층을 켠 실행은 열지 않고 파이프라인을 늘 새로 만든다 — 검증 층은 생성 검사를 그대로 보게 둔다.
         *          다른 드라이버 · 장치의 데이터면 빈 라이브러리로 시작한다(`D3D12_ERROR_DRIVER_VERSION_MISMATCH` · `D3D12_ERROR_ADAPTER_NOT_FOUND`).
         */
        class PipelineLibrary final
        {
        public:
            /** @brief 파일을 읽어 엽니다. @p bValidationLayer 면 열지 않는다. */
            void open( const Microsoft::WRL::ComPtr<ID3D12Device>& device, IDXGIAdapter1& adapter, Duration saveInterval, bool bValidationLayer );
            /** @brief 저장 주기가 지났고 라이브러리가 자랐으면 저장을 맡깁니다. 프레임 시작이 부른다. */
            void saveIfDue();
            /** @brief 주기와 상관없이 지금 씁니다(`RHIPipelineCacheFile::saveNow`). */
            void saveNow();
            /** @brief 라이브러리를 저장하고 놓습니다(종료). 장치를 잃었으면(@p bDeviceLost) 저장하지 않는다. */
            void saveAndRelease( bool bDeviceLost );
            /** @brief 라이브러리를 만든 바이트를 놓습니다. 라이브러리에서 나온 파이프라인이 모두 사라진 뒤에 부른다. */
            void releaseBytes() { _listByte.clear(); }
            /** @brief 그래픽스 파이프라인을 라이브러리에서 찾고, 없으면 만들어 넣습니다. 이름은 서술 · 바이트코드 · 루트 시그니처의 해시입니다. */
            HRESULT createGraphicsPipeline( ID3D12Device& device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64 rootSignatureHash, Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO );
            /** @brief 컴퓨트 파이프라인을 라이브러리에서 찾고, 없으면 만들어 넣습니다. */
            HRESULT createComputePipeline( ID3D12Device& device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, uint64 rootSignatureHash, Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO );

        private:
            /** @brief 라이브러리 전체를 바이트로 냅니다(`RHIPipelineCacheFile`). 라이브러리는 스스로 동기화한다 — 워커가 도는 동안 다른 스레드가 파이프라인을 더해도 된다. */
            [[nodiscard]] bool serialize( vector<uint8>& outBytes );

        private:
            vector<uint8>                                 _listByte; ///< 라이브러리를 만든 바이트 — 라이브러리가 사본 없이 가리키므로 라이브러리보다 오래 산다
            Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> _library;  ///< 없으면 파이프라인을 늘 새로 만든다
            RHIPipelineCacheFile                          _file;
            mutex                                         _mutex; ///< 라이브러리에서 꺼내기를 줄 세운다(같은 이름을 두 스레드가 함께 꺼내면 안 된다 — D3D12 문서). 잎 락
        };

        /**
         * @brief 비동기 컴퓨트 큐(COMPUTE)와 그래픽스 큐를 잇는 두 펜스입니다. 값은 렌더 스레드만 올린다(다른 스레드는 렌더 스레드를 세운 `waitIdle` 에서만 읽는다).
         * @details 만들지 못하면 비어 있고 능력 `_bAsyncCompute` 가 거짓이다(그래픽스 큐로 대신 내지 않는다 — 부르는 쪽이 능력을 본다). 앞선 그래픽스 일을 큐에 내는 것은 장치가 한다.
         */
        class AsyncComputeQueue final
        {
        public:
            /** @brief 큐와 펜스 둘을 만듭니다. 하나라도 만들지 못하면 셋 다 비우고 알립니다(장치 실패가 아니다). */
            void initialize( ID3D12Device& device );
            /** @brief 펜스와 큐를 놓습니다(종료 — GPU 가 쉰 뒤). */
            void                shutdown();
            bool                isReady() const { return _queue != nullptr; }
            ID3D12CommandQueue* getQueue() const { return _queue.Get(); }
            ID3D12Fence*        getFence() const { return _computeFence.Get(); }
            /** @brief 마지막으로 신호한 컴퓨트 값입니다. */
            uint64 getFenceValue() const { return _computeFenceValue; }
            /** @brief 포크: @p graphicsQueue 에 지금까지 낸 일이 끝난 뒤 @p pList 를 컴퓨트 큐에서 실행하고, 그 끝의 번호를 돌려줍니다. */
            RHIQueueSyncPoint submit( ID3D12CommandQueue& graphicsQueue, ID3D12CommandList* pList );
            /** @brief 그래픽스 큐가 @p point 를 아직 기다리지 않았으면 true 입니다. */
            bool needsWait( RHIQueueSyncPoint point ) const { return point.isValid() && point._value > _waitedValue; }
            /** @brief 조인: @p graphicsQueue 가 @p point 의 컴퓨트 일을 기다리게 합니다. */
            void waitOnGraphicsQueue( ID3D12CommandQueue& graphicsQueue, RHIQueueSyncPoint point );
            /** @brief 아직 기다리지 않은 컴퓨트 일이 있으면 @p graphicsQueue 가 모두 기다리게 합니다(프레임 끝 — 프레임 펜스 하나가 두 큐의 끝을 덮는다). */
            void waitForRemaining( ID3D12CommandQueue& graphicsQueue );

        private:
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> _queue;
            Microsoft::WRL::ComPtr<ID3D12Fence>        _queueSyncFence;         ///< 그래픽스 큐가 포크 지점에서 신호하고 컴퓨트 큐가 기다린다
            Microsoft::WRL::ComPtr<ID3D12Fence>        _computeFence;           ///< 컴퓨트 큐가 일마다 신호하고 그래픽스 큐가 조인 지점에서 기다린다
            uint64                                     _queueSyncValue{ 0 };    ///< 마지막으로 신호한 포크 값
            uint64                                     _computeFenceValue{ 0 }; ///< 마지막으로 신호한 컴퓨트 값
            uint64                                     _waitedValue{ 0 };       ///< 그래픽스 큐가 이미 기다린 컴퓨트 값 — 프레임 끝이 그 위를 모두 기다린다
        };

    protected:
        // 네이티브 핸들 getter 는 기반처럼 보호 구역이다 — 바깥은 종류 확인이 든 `IRHIDevice::queryNativeHandles` · `tryGetNativeTexturePointer` 로만 읽는다.
        /** @brief ID3D12Device 포인터를 반환합니다. */
        void* getNativeDevice() const override { return _device.Get(); }

        /** @brief ID3D12CommandQueue 포인터를 반환합니다. */
        void* getNativeCommandQueue() const override { return _commandQueue.Get(); }

        /** @brief 네이티브 텍스처 포인터(ID3D12Resource*)를 반환합니다. */
        void* getNativeTexturePointer( RHITextureHandle texture ) const override;
        /**
         * @brief 지금 기록 중인 ID3D12GraphicsCommandList 포인터(프레임 스트림의 활성 세그먼트)입니다. 밖으로는 `withNativeContext` 로만 나갑니다.
         * @details 에디터 ImGui 백엔드가 렌더 스레드(present 훅)에서 이 리스트에 직접 드로우를 기록한다. 리스트와 `_pActiveFrameList` 는 렌더 스레드만 쓰므로
         *          잡을 잠금이 없다. _commandList 는 '첫 세그먼트' 일 뿐이고 커맨드 리스트가 제출될 때마다 닫힌다. 주의: 그것을 그대로 반환하면 닫힌 리스트에
         *          기록하게 되어 UI 가 통째로 사라진다.
         */
        void* getNativeContext() const override
        {
            ID3D12GraphicsCommandList* const pList = _pActiveFrameList != nullptr ? _pActiveFrameList : _commandList.Get(); // 밖은 ID3D12GraphicsCommandList* 로 읽는다
            return pList;
        }

    private:
        /** @brief 쿼리 힙과 읽기 버퍼를 한 번만 만듭니다. */
        void ensureTimestampResources();
        /**
         * @brief 컴퓨트 큐 틱을 직접 큐 시계로 옮기는 값(`_computeClockOffsetTick`)을 잽니다. 두 큐의 주파수가 다르거나 시계를 읽지 못하면 false 입니다.
         * @details 타임스탬프 주파수와 `GetClockCalibration` 은 큐마다 묻는다(https://learn.microsoft.com/en-us/windows/win32/direct3d12/timing) — 두 큐의 시계가 같다는 약속은 없다.
         *          그래서 어긋났다고 재기를 끄지 않고 각 큐의 CPU 표본으로 이어 옮긴다(언리얼 D3D12 도 큐마다 보정 표본을 들고 CPU 축으로 바꾼다 — 기억에 의존한 비교).
         */
        [[nodiscard]] bool measureComputeQueueClock( uint64 directFrequency );
        /** @brief 방금 펜스를 통과한 링 슬롯의 결과를 마이크로초로 변환합니다. */
        void collectTimestampsForSlot();
        /**
         * @brief 이전 프레임이 끝날 때까지 기다립니다.
         * @return 펜스가 지난 것을 확인했으면 true — 제거된 장치 · Signal 실패 · 대기 실패는 false(해제 큐 통지를 `Abandoned` 로 보낼지 가른다).
         */
        bool waitForPreviousFrame();
        /**
         * @brief 기록 칸(`_frameFenceRing.getRecordingSlot`)을 앞 프레임이 아직 쓰면 그 프레임을 기다리고, 칸이 비면 칸의 상수 버퍼 · bindless 사본을 채웁니다.
         */
        void prepareRecordingSlot();
        /**
         * @brief @p fence 가 @p fenceValue 에 닿을 때까지 기다립니다(이미 지났으면 바로 true). 공통 GPU 대기(`IRHIDevice::waitForGPU`)를 쓴다.
         * @details 시한을 넘기거나 장치가 제거되면 장치 소실로 보고하고 false 다. Signal 하지 않은 값을 넘기면 시한까지 기다린 뒤 장치 소실이 된다.
         * @param pWhat 무엇을 기다리는지(로그 · 장치 소실 원인 글)
         */
        bool waitForFenceValue( ID3D12Fence& fence, uint64 fenceValue, const utf8* pWhat );
        /**
         * @brief 현재 링 슬롯에 펜스를 기록하고 해제 큐를 진행합니다. GPU 를 기다리지 않습니다.
         */
        void signalCurrentFrame();
        /** @brief 현재 링 슬롯의 커맨드 얼로케이터입니다(디바이스 프레임 스트림 전용). */
        ID3D12CommandAllocator* currentAllocator();
        /** @brief 불투명 버퍼 핸들로 GPU 리소스를 찾습니다. */
        ID3D12Resource* resolveBuffer( RHIBufferHandle handle ) const;
        /** @brief 불투명 텍스처 핸들로 GPU 리소스를 찾습니다. */
        ID3D12Resource* resolveTexture( RHITextureHandle handle ) const;
        /** @brief 버퍼 레코드입니다. 핸들이 무효면 nullptr 입니다(락 없음). */
        BufferRecord*       findBufferRecord( RHIBufferHandle handle ) { return _gpuBuffers.find( handle ); }
        const BufferRecord* findBufferRecord( RHIBufferHandle handle ) const { return _gpuBuffers.find( handle ); }
        /** @brief 텍스처 레코드입니다. 핸들이 무효면 nullptr 입니다(락 없음). */
        TextureRecord*       findTextureRecord( RHITextureHandle handle ) { return _gpuTextures.find( handle ); }
        const TextureRecord* findTextureRecord( RHITextureHandle handle ) const { return _gpuTextures.find( handle ); }
        /**
         * @brief 전송 리스트 @p pList 에 텍스처를 추적 상태에서 @p detourState 로(@p bLeave) 또는 그 반대로 옮기는 배리어를 기록합니다. 추적 값은 바꾸지 않는다.
         * @details 복사 전이는 추적 상태에서 출발해 같은 상태로 돌아와야 SRV 바인딩 경로(COMMON 암묵 승격)가 그대로 맞는다. 상태가 서브리소스마다 갈라졌으면 서브리소스마다 낸다.
         *          추적하지 않는 텍스처(오프스크린이 아닌 것)는 COMMON 이다. 복사 큐 리스트에는 아무것도 기록하지 않는다(COMMON 에서 암시적 승격 · 감쇠).
         */
        void recordTemporaryStateTransition( ID3D12GraphicsCommandList* pList, RHITextureHandle texture, ID3D12Resource* pResource, D3D12_RESOURCE_STATES detourState, bool bLeave );
        /** @brief 오프스크린 레코드를 찾아 @p slice 면의 뷰와 함께 복사합니다. 오프스크린 레코드가 없으면 false 입니다(락 없음 — 레코드는 만든 뒤 바뀌지 않는다). */
        [[nodiscard]] bool tryGetOffscreenTargetView( RHITextureHandle texture, uint32 slice, uint32 mip, OffscreenTargetView& outView );
        /** @brief bindless 번호 @p index 의 기록 경로 값을 쓰고 마지막에 등록표를 공개합니다. `_bindless._mutex` 배타 락 아래에서 부릅니다. */
        void publishBindlessReadSlot( RHIDescriptorIndex index, RHIBindlessReadRegistry registry, const BindlessResourceRecord& record );
        /** @brief 번호 @p index 가 고른 등록표(@p bUAV)에 살아 있으면 그 읽기 칸을, 아니면 nullptr 를 줍니다(락 없음 — 기록 경로의 바인딩이 부른다). */
        const RHIBindlessReadSlot* findBindlessReadSlot( RHIDescriptorIndex index, bool bUAV ) const;
        /** @brief 걸지 않은 b 슬롯이 읽는 0 버퍼의 주소입니다. */
        D3D12_GPU_VIRTUAL_ADDRESS getNullConstantBufferAddress() const { return _nullConstantBuffer != nullptr ? _nullConstantBuffer->GetGPUVirtualAddress() : 0; }
        /** @brief bindless 번호 @p index 를 기록 경로에서 비웁니다(값은 번호가 다시 나갈 때까지 남긴다). `_bindless._mutex` 배타 락 아래에서 부릅니다. */
        void retireBindlessReadSlot( RHIDescriptorIndex index );
        /** @brief ComPtr 을 핸들 테이블에 넣고 핸들을 반환합니다. GPU 메모리 추적기의 Buffer 항목에 할당 크기를 올리는 유일한 지점입니다. */
        RHIBufferHandle storeBuffer( Microsoft::WRL::ComPtr<ID3D12Resource> buffer );
        /** @brief D3D12MA 할당기를 만듭니다(디바이스 바로 뒤). @p pAdapter 는 디바이스를 만든 어댑터입니다. */
        [[nodiscard]] bool createAllocator( IDXGIAdapter* pAdapter );
        /** @brief 할당기를 놓습니다(자원이 모두 사라진 뒤, 디바이스 바로 앞). 남은 할당은 이름과 함께 오류로 남긴다. */
        void releaseAllocator();
        /**
         * @brief 자원 하나를 D3D12MA 로 만듭니다(모든 버퍼 · 텍스처가 여기를 지난다). 실패하면 이유를 로그로 남기고 @p outResource 는 비어 있습니다.
         * @details 할당은 자원이 든다(사적 데이터) — 자원의 마지막 ComPtr 가 놓일 때 구간도 돌아가므로 해제 큐 · 등록표 · 전송이 할당을 따로 놓지 않는다.
         *          언리얼 `FD3D12ResourceLocation` · Godot 은 할당을 자원 옆 칸에 두고 놓는 쪽이 함께 놓는다 — 여기는 자원 ComPtr 가 여러 표에 나뉘어 있어 한 참조로 묶는다.
         * @param pName 할당의 진단 이름입니다(종료 때 남은 할당 보고가 이 이름을 보인다).
         */
        [[nodiscard]] bool createResource( D3D12_HEAP_TYPE heapType, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES initialState, const D3D12_CLEAR_VALUE* pClearValue, const utf16* pName,
                                           Microsoft::WRL::ComPtr<ID3D12Resource>& outResource );
        /** @brief 트랜지언트 힙 @p pHeap 의 @p offsetBytes 에 텍스처를 놓습니다(D3D12MA 앨리어싱 자원). 자원이 힙 할당을 붙든다. */
        [[nodiscard]] bool createAliasingResource( D3D12MA::Allocation* pHeap, uint64 offsetBytes, const D3D12_RESOURCE_DESC& desc, const D3D12_CLEAR_VALUE* pClearValue,
                                                   Microsoft::WRL::ComPtr<ID3D12Resource>& outResource );
        /** @brief 리소스와 그 할당에 같은 진단 이름을 붙입니다. */
        static void setResourceName( ID3D12Resource* pResource, const utf16* pName );
        /**
         * @brief 업로드 힙(GENERIC_READ)에 버퍼를 만들고 CPU 주소로 매핑합니다. 실패하면 false 이고 `outBuffer` 는 비웁니다. 로그는 호출하는 쪽이 남깁니다.
         * @details 상수 버퍼 링, 정점/인덱스 업로드 버퍼, 전체 화면 삼각형, 업로드 스테이징 네 곳이 "만들기, 매핑" 을 이 함수로 처리한다.
         */
        [[nodiscard]] bool createMappedUploadBuffer( uint64 sizeBytes, const utf16* pName, Microsoft::WRL::ComPtr<ID3D12Resource>& outBuffer, void*& pOutMapped );
        /** @brief READBACK 힙 버퍼를 만들어 영속 매핑합니다(복사 도착지 상태로 만든다). */
        [[nodiscard]] bool createMappedReadbackBuffer( uint64 sizeBytes, const utf16* pName, Microsoft::WRL::ComPtr<ID3D12Resource>& outBuffer, void*& pOutMapped );
        /** @brief ComPtr 을 핸들 테이블에 넣고 핸들을 반환합니다. GPU 메모리 추적기에 서술 @p desc 의 항목 · 모양과 할당 크기를 올리는 유일한 지점입니다. */
        RHITextureHandle storeTexture( Microsoft::WRL::ComPtr<ID3D12Resource> texture );
    #if defined( SW_DO_CHECKS )
        /**
         * @brief 리소스에 `SW <종류> <핸들> (<폭>x<높이> fmt <포맷>)` 이름을 붙입니다. DRED 페이지 폴트 출력이 폴트 주소의 할당을 이 이름으로 보여 줍니다.
         * @details 배포가 아닌 구성에서 늘 붙인다(언리얼 Development 빌드도 자원 이름을 늘 붙인다) — 생성마다 서식 한 번 · `SetName` 한 번이라 값싸다.
         */
        static void nameResourceForDiagnostics( ID3D12Resource* pResource, const utf16* pType, uint64 handle );
    #endif
        /** @brief 자원 하나가 차지하는 실제 할당 크기입니다(`GetResourceAllocationInfo`이며 정렬과 패딩을 포함합니다). */
        uint64 computeAllocationBytes( ID3D12Resource* pResource ) const;
        /**
         * @brief 루트 시그니처(루트 CBV, t/u 슬롯 테이블, 텍스처 배열 테이블, 루트 상수, 정적 샘플러), 커맨드 시그니처, 풀스크린 정점 버퍼를 만듭니다.
         */
        [[nodiscard]] bool createGlobalResources();
        /**
         * @brief 새로 연 커맨드 리스트에 셰이더 가시 힙, 루트 시그니처(그래픽스/컴퓨트), 텍스처 배열 테이블을 바인딩합니다.
         * @details 리스트가 열릴 때 한 번이면 된다. 이후 드로우는 루트 CBV, 슬롯 테이블, 루트 상수만 바꾼다. 힙을 바인딩하는 4곳
         *          (프레임 스트림 begin, 세그먼트, 리스트 begin, 프레임 스트림 컨텍스트의 ensureRecording)이 모두 이 함수를 부른다.
         */
        void bindBindlessRootState( ID3D12GraphicsCommandList* pList );
        /** @brief 컴퓨트 큐 리스트의 힙과 컴퓨트 루트 시그니처를 겁니다. COMPUTE 리스트는 그래픽스 루트를 받지 않는다(디버그 레이어 오류). */
        void bindBindlessComputeRootState( ID3D12GraphicsCommandList* pList );
        /**
         * @brief 지금까지 기록한 프레임 스트림 조각과 대기 리스트(구조 버퍼 복사 포함)를 곧바로 그래픽스 큐에 내고, 이어 기록할 새 조각을 엽니다.
         * @details 큐 사이 동기화(신호 · 대기)는 큐에 낸 일에만 걸린다 — 모아 두었다가 프레임 끝에 내면 포크의 신호가 그 일을 덮지 못한다.
         */
        void submitFrameJobNow();
        /** @brief 프레임 스트림의 새 조각을 열고 바인딩 캐시 · 뷰포트 · 시저를 다시 깝니다(`executeCommandList` · `submitFrameJobNow` 가 함께 쓴다). */
        void openNextFrameSegment();
        /** @brief 지금 프레임 리스트에 백버퍼 전체 뷰포트 · 시저를 겁니다(`beginFrameInternal` · `openNextFrameSegment`). */
        void setFullBackBufferViewport();
        /**
         * @brief 링 상수 버퍼의 `slot` 슬롯에 씁니다. 미러의 잠금 안에서 부릅니다(파괴가 같은 잠금 안에서 레코드를 거둔다 — `RHIConstantBufferMirror::remove`).
         * @details 만들 때 크기를 넘는 쓰기는 자른다. 그대로 복사하면 다음 슬롯(다음 프레임의 값)까지 덮어쓴다.
         */
        void writeConstantBufferSlot( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size );
        /** @brief 링이 넘어온 슬롯에 옛 값이 남은 상수 버퍼를 마지막 값으로 채웁니다(`RHIConstantBufferMirror`). `prepareRecordingSlot` 이 부릅니다. */
        void fillConstantBufferSlot();
        /**
         * @brief D3D12 InfoQueue 메시지를 로그로 비웁니다.
         */
        void flushDebugMessages( const utf8* pStage );
        /**
         * @brief 디버그 레이어가 메시지를 내는 그 자리에서 부르는 콜백입니다(`ID3D12InfoQueue1::RegisterMessageCallback`, Debug 만). 경고 이상을 세고 앞의 몇 개를 로그로 남깁니다.
         * @details 기록 스레드에서 API 호출 안에서 불린다. 그래서 로그 바로 앞의 패스 구간 로그와 함께 읽으면 어느 패스의 호출인지 보인다.
         */
        static void CALLBACK onValidationMessage( D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR pDescription,
                                                  void* pContext );
        /**
         * @brief 열어 둔 업로드 복사 리스트를 닫아 제출합니다.
         * @details 업로드 리스트는 프레임 밖 · 다른 스레드의 갱신과 새 버퍼의 첫 내용만 담는다 — 프레임을 기록하는 스레드의 갱신은 프레임 스트림에 기록 순서대로 들어간다
         *          (`D3D12RHIDevice::recordBufferCopies`). 큐 순서가 곧 실행 순서라 프레임 리스트 앞에 넣으면 그 프레임의 드로우보다 먼저 실행된다.
         *          텍스처 전송은 이 리스트를 거치지 않는다(`submitTransferJob`).
         * @param bExecuteNow true 면 지금 큐에 넣습니다(펜스 대기 직전). false 면 `_listPendingSubmit` 맨 앞에 끼워
         *                    endFrame 의 한 번의 제출에 같이 나갑니다.
         */
        void flushPendingUploads( bool bExecuteNow );
        /** @brief 이 스레드가 프레임 스트림을 기록하는 중이면 true 입니다. */
        bool isRecordingFrameOnThisThread() const { return _frameThreadID.load( std::memory_order_relaxed ) == ThreadUtil::getCurrentThreadID() && _pActiveFrameList != nullptr; }
        /** @brief 프레임을 냈다 — 프레임 스트림 복사가 읽은 스테이징은 지금 펜스 구간의 것이다. 부르는 쪽이 `_uploadSlotMutex` 를 쥡니다. */
        void retireFrameCopies();
        /** @brief 프레임 스트림에 업로드 슬롯 @p slotIndex 의 스테이징을 읽는 복사를 기록한다고 표시합니다. 부르는 쪽이 `_uploadSlotMutex` 를 쥡니다. */
        void markFrameStreamCopy( uint32 slotIndex );

        /**
         * @brief 전송 전용 스테이징 링(`RHIDeviceDesc::_stagingRingBytes`)을 만듭니다. 용량이 0 이면 오류를 남기고 false 입니다(기본값으로 바꾸지 않는다).
         * @param desc 업로드 링 용량과 링보다 큰 한 장의 상한(`_stagingDedicatedMaxBytes`)을 읽습니다.
         */
        [[nodiscard]] bool initializeTransfers( const RHIDeviceDesc& desc );
        /** @brief 남은 전송 작업, 전송을 기다리던 해제, 가져가지 않은 읽기, 링을 놓습니다. GPU 가 쉰 뒤(종료 2단계 뒤)에 부릅니다. */
        void shutdownTransfers();
        /** @brief 업로드 힙에 @p capacityBytes 의 버퍼를 만들어 영속 매핑하고 구간 할당기를 초기화합니다. 실패하면 이유를 로그로 남기고 false 입니다. */
        [[nodiscard]] bool createStagingRing( D3D12StagingRing& ring, D3D12_HEAP_TYPE heapType, uint64 capacityBytes, uint64 dedicatedMaxBytes );
        /** @brief 링 버퍼와 단독 버퍼를 놓고 구간 할당기를 비웁니다. 없는 링이면 아무것도 하지 않습니다. */
        void destroyStagingRing( D3D12StagingRing& ring );
        /** @brief 업로드 힙 버퍼를 만들어 영속 매핑하고 메모리 추적기의 Staging 항목에 올립니다(링과 단독 버퍼가 같이 쓴다). 실패하면 두 출력은 비어 있다. */
        [[nodiscard]] bool createMappedStagingBuffer( D3D12_HEAP_TYPE heapType, uint64 sizeBytes, D3D12StagingBuffer& outBuffer );
        /** @brief `createMappedStagingBuffer` 로 만든 버퍼를 놓고 메모리 추적기에서 내립니다. 비어 있으면 아무것도 하지 않습니다. */
        void destroyMappedStagingBuffer( D3D12StagingBuffer& rBuffer );
        /**
         * @brief @p ring 에서 구간을 잡습니다. 차 있으면 끝난 전송을 한 번 걷은 뒤 다시 봅니다. 기다리지 않습니다.
         * @details 할당 결과를 제출 결과로 옮기고 못 받은 구간을 놓고 이유를 남기는 곳은 `RHIStagingAllocator::completeAllocation` 하나다(잃은 장치면 Full 도 Rejected). 단독 구간이면 그 크기의
         *          일회성 버퍼를 만들어 붙인다(앞선 단독 버퍼가 남아 있으면 먼저 지운다 — 할당기가 새 단독 구간을 내줬다면 앞 구간은 이미 돌아왔다).
         *          Rejected 면 이유를 로그로 남기고 잡은 구간은 놓는다. 어느 스레드에서나, 전송 제출 락 밖에서 부른다.
         */
        [[nodiscard]] RHISubmitResult allocateStagingSpan( D3D12StagingRing& ring, uint64 sizeBytes, const utf8* pCaller, RHIStagingSpan& outSpan );
        /** @brief 할당기가 단독 구간을 돌려받았으면(`hasLiveDedicated` 거짓) @p ring 의 단독 버퍼를 지웁니다. `retireCompletedTransfers` 가 부릅니다. */
        void destroyIdleDedicatedBuffer( D3D12StagingRing& ring );
        /**
         * @brief 텍스처 전체 업로드를 복사 큐로 낼지 정합니다. 복사 큐가 있고, 모든 서브리소스의 추적 상태가 COMMON 이며, 앞선 쓰기 전송이 없을 때만 참입니다.
         * @details 복사 큐는 COMMON 상태로 시작하는 리소스만 받고 배리어 없이 COPY_DEST 로 암시적 승격한다. 첫 업로드 전에는 그래픽스 큐가 이 텍스처를 읽지 않는다(bindless 등록이 첫 업로드 완료를 기다린다,
         *          `RHITransferSerials::isFirstUploadComplete`). 두 번째 쓰기부터는 그래픽스 큐가 읽는 중일 수 있어 그래픽스 큐에 낸다.
         */
        [[nodiscard]] bool shouldUploadOnCopyQueue( RHITextureHandle texture );
        /** @brief 기록한 전송 작업을 냅니다(`D3D12TransferQueue::submit`). 잃은 장치면 내지 않고, Signal 이 실패하면 장치 소실로 보고합니다. 내지 못했으면 이유를 로그로 남기고 0 입니다. */
        [[nodiscard]] uint64 submitTransferJob( D3D12TransferQueue::Job job, const utf8* pWhere );
        /**
         * @brief 전송 펜스가 지난 작업을 앞에서부터 걷어 워터마크를 올리고, 전송을 기다리던 해제를 풀어 줍니다. 기다리지 않습니다. 어느 스레드에서나 부릅니다.
         * @details `pollTransfer` · 링이 찬 제출 · 프레임 끝(`signalCurrentFrame`) · `waitIdleInternal` 이 부른다. 잃은 장치의 펜스는 묻지 않는다(끝난 값을 돌려줘 잃은 전송이 `Ready` 로 보인다).
         */
        void retireCompletedTransfers();
        /**
         * @brief 런타임에 장치 제거 이유(`GetDeviceRemovedReason`)를 묻고, 제거됐으면 전송 손실로 표시합니다(`RHITransferSerials::markLost`). 어느 스레드에서나 부릅니다.
         * @details DXGI_ERROR_DEVICE_REMOVED · DEVICE_RESET · DEVICE_HUNG 등 제거 이유가 실패인 모든 경우가 이 한 곳으로 표시된다 — 호출 결과를 보는 자리마다 따로 표시하면 빠뜨린 자리의 티켓이
         *          손실 뒤에도 `Pending` 으로 남는다. 장치가 없으면 false 입니다.
         */
        bool pollDeviceRemoved();
        /**
         * @brief 장치를 잃었으면 true 입니다(이미 표시했거나 `pollDeviceRemoved` — 드라이버에 묻는다). 전송 제출 함수가 진입에서 보고 `Rejected` 를 돌려줍니다(계약 2).
         * @details 표시만 읽는 공용 질의는 `IRHIDevice::isDeviceLost` 다. 이름을 가른 까닭은 이쪽이 `GetDeviceRemovedReason` 을 부르고 처음 보면 손실을 표시하기 때문이다.
         */
        bool pollDeviceLost();
        /** @brief 이 텍스처에 제출한 업로드의 시리얼을 기록합니다(bindless 등록 보호와 파괴 지연이 읽는다). */
        void recordTextureUpload( RHITextureHandle texture, uint64 serial );
        /** @brief 이 텍스처를 원본으로 제출한 되읽기의 시리얼을 기록합니다(파괴 지연만 읽는다). */
        void recordTextureReadback( RHITextureHandle texture, uint64 serial );
        /**
         * @brief 즉시 제출 모드(`setImmediateSubmit`)면 모아 둔 리스트를 지금 큐에 넣습니다. 그 앞에 여기까지 기록된 업로드 복사를 끼웁니다.
         * @details 즉시 모드가 아니면 아무것도 하지 않는다(endFrame 의 한 번의 제출에 같이 나간다). 잘라 담은 순서 그대로 내보내므로 실행
         *          순서는 같고 제출 시점만 앞당긴다. `executeCommandList` 의 두 분기(빈 조각과 자른 조각)가 함께 쓴다.
         */
        void submitPendingIfImmediate();

        /**
         * @brief 렌더 패스가 고른 스왑체인(`RHIRenderPassInfo::_pSwapChain`)을 이 백엔드의 것으로 풉니다. nullptr 은 메인 창입니다.
         * @details 다른 창은 이 프레임에 처음 쓰일 때 DXGI 가 정한 현재 백버퍼를 읽고 `endFrame` 의 표시 목록에 오른다.
         */
        D3D12RHISwapChain& useSwapChain( IRHISwapChain* pSwapChain );
        /** @brief 열린 프레임 리스트를 내고 GPU 를 기다린 뒤 백버퍼를 새 크기로 다시 만듭니다(메인 · 다른 창 공통). 못 바꿨으면 옛 크기로 다시 만들고 false 입니다. */
        [[nodiscard]] bool resizeSwapChainBuffers( D3D12RHISwapChain& swapChain, const RHISurfaceRotation& rotation );
        /** @brief 열린 프레임 리스트를 내고 GPU 를 기다린 뒤 백버퍼를 놓습니다 — `ResizeBuffers` 앞(크기 · 색 공간 바꿈 공통). 부르는 쪽이 렌더 스레드 역할을 빌렸다. */
        void releaseSwapChainBuffersForRebuild( D3D12RHISwapChain& swapChain );
        /** @brief `ResizeBuffers` 뒤 백버퍼 RTV 를 다시 만들고 현재 백버퍼를 고릅니다. */
        void recreateSwapChainBuffers( D3D12RHISwapChain& swapChain );
        /// @brief 브레드크럼 버퍼를 만들어 매핑합니다. 못 만들면 능력을 켜지 않을 뿐 초기화는 이어진다(진단 기능이다).
        void createBreadcrumbBuffer();
        /** @brief 큐의 브레드크럼 버퍼 GPU 주소입니다(@p bComputeQueue — 비동기 컴퓨트 리스트). 버퍼가 없으면 0 입니다. */
        D3D12_GPU_VIRTUAL_ADDRESS getBreadcrumbAddress( bool bComputeQueue ) const;

    private:
    public:
        RHIPipelineStateHandle          createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) override;
        RHIPipelineStateHandle          createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) override;
        [[nodiscard]] bool              destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) override;
        RHIBufferHandle                 createBufferNative( const RHIBufferDesc& desc ) override;
        [[nodiscard]] uint64            findBufferAccessBytesNative( RHIBufferHandle buffer ) const override;
        void                            writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override;
        [[nodiscard]] RHISubmitResult   updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override;
        [[nodiscard]] RHISubmitResult   fillBufferNative( const RHICheckedBufferFill& write ) override;
        [[nodiscard]] bool              destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool              readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) override;
        RHITextureHandle                createTextureNative( const RHITextureDesc& desc ) override;
        RHITextureAllocationInfo        getTextureAllocationInfoNative( const RHITextureDesc& desc ) const override;
        RHITransientHeapHandle          createTransientHeapNative( uint64 sizeBytes ) override;
        [[nodiscard]] bool              destroyTransientHeapNative( RHITransientHeapHandle heap ) override;
        void                            setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName ) override;
        [[nodiscard]] bool              destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool              pollTextureTransferReadyNative() override;
        [[nodiscard]] RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& checked ) override;
        [[nodiscard]] AsyncLoadState    pollTransfer( RHITransferTicket ticket ) override;
        [[nodiscard]] bool              takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) override;
        void                            discardTextureReadback( RHITransferTicket ticket ) override;
        RHITextureSRVIndex              registerBindlessTextureNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        RHITextureSRVIndex              reserveBindlessTextureIndexNative() override;
        [[nodiscard]] bool              activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHIBufferHandle buffer ) const override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHITextureHandle texture, const RHITextureDesc& desc ) const override;
        [[nodiscard]] bool              describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override;
        [[nodiscard]] bool              unregisterBindlessTextureNative( RHITextureSRVIndex index ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( RHIBufferHandle buffer ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override;
        [[nodiscard]] bool              unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override;
        RHIUnorderedAccessIndex         registerBindlessBufferUAVNative( RHIBufferHandle buffer ) override;
        RHIUnorderedAccessIndex         registerBindlessTextureUAVNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              unregisterBindlessUAVNative( RHIUnorderedAccessIndex index ) override;

    private:
        /**
         * @brief 텍스처 리소스와 뷰 · 레코드를 만듭니다. @p pHeap 이 있으면 그 힙의 @p offsetBytes 에 놓고(placed — 리소스가 힙을 붙든다), 없으면 자기 메모리를 잡는다(`D3D12RHIDevice::createResource`).
         * @details `createTextureNative` 가 서술의 배치 칸(`RHITextureDesc::_placement`)에서 힙을 찾아 넘긴다.
         */
        RHITextureHandle createTextureResource( const RHITextureDesc& desc, D3D12MA::Allocation* pHeap, uint64 offsetBytes );
        /**
         * @brief default 힙 버퍼를 만들고 @p pData 를 스테이징 복사로 올립니다. 올린 뒤 @p readState 에 둔다(정점 · 인덱스는 정적 자원을 시스템 메모리에서 그리지 않는다).
         * @return 첫 내용을 올리지 못하면 버퍼를 놓고 0 입니다(`IRHIDevice::uploadInitialContent` 와 같은 규칙).
         */
        RHIBufferHandle createDefaultBufferWithData( const void* pData, uint32 sizeBytes, D3D12_RESOURCE_STATES readState );
        // `createBufferNative` 의 종류별 몸이다. 크기는 입구가 검사한 `RHIBufferDesc::_sizeBytes` 만 받는다(원소 곱을 여기서 다시 하지 않는다).
        RHIBufferHandle createConstantBufferResource( uint32 size );
        RHIBufferHandle createStructuredBufferResource( uint32 sizeBytes, uint32 elementSize );
        /** @brief 내용 없는 default 힙 정점 · 인덱스 버퍼입니다. 스테이징 복사로 올린 뒤에는 @p readState 에 둡니다. */
        RHIBufferHandle createGeometryBufferResource( uint32 sizeBytes, D3D12_RESOURCE_STATES readState );
        RHIBufferHandle createReadbackBufferResource( uint32 sizeBytes );
        /**
         * @brief bindless 힙에서 디스크립터 인덱스를 하나 가져옵니다.
         * @return 힙이 가득 찼으면 `kInvalidDescriptorIndex`.
         * @details 인덱스를 가져오는 것과 그 자리에 뷰를 만드는 것이 한 임계 구역이라 부르는 쪽이 잠급니다.
         * @note 네 등록 함수(`registerBindlessTexture`, `registerBindlessBufferSRV`, `registerBindlessBufferUAV`,
         *       `registerBindlessTextureUAV`)가 이것을 같이 씁니다. 용량 검사와 프리리스트 정책이 여러 벌이면 한 곳만
         *       고치고 넘어가기 쉽고, 그 결과는 디스크립터가 어긋나 화면이 조용히 깨지는 것입니다.
         */
        RHIDescriptorIndex allocateBindlessIndex() SW_REQUIRES_LOCK( _bindless._mutex );

        struct BindlessHandleSet;
        /**
         * @brief 힙 인덱스의 디스크립터 핸들 쌍을 계산합니다.
         * @details 뷰는 온라인 힙과 오프라인 힙에 같이 만듭니다(슬롯 테이블 t#/u# 은 오프라인에서 온라인 블록으로 복사합니다).
         *          네 등록 함수가 같이 씁니다. 한 곳이 오프라인 힙을 빠뜨리면 그 종류의 리소스만 슬롯 테이블에서 사라집니다.
         */
        BindlessHandleSet bindlessHandlesAt( RHIDescriptorIndex index ) const;
        /** @brief bindless 텍스처 표의 SRV 서술입니다(등록 · 다시 묶기 · 예약 활성화가 같은 서술을 쓴다). 깊이(typeless)는 깊이 평면만 읽습니다. */
        static D3D12_SHADER_RESOURCE_VIEW_DESC makeBindlessTextureDesc( ID3D12Resource* pResource );

        /**
         * @brief 레지스트리의 슬롯 `index` 에 리소스, 핸들 쌍, 원래 핸들(버퍼나 텍스처 하나, 다른 쪽은 0)을 기록합니다. 슬롯이 모자라면 늘립니다.
         * @details 다섯 등록 경로(텍스처 SRV, 구조 버퍼 SRV, CBV, 버퍼 UAV, 텍스처 UAV)가 같이 씁니다.
         *          인덱스를 집은 잠금 안에서 부릅니다. @p link 는 번호가 자원의 것인가(등록) · 받은 쪽의 것인가(예약)다(`RHIBindlessLink`).
         */
        void writeBindlessRecord( RHIBindlessReadRegistry registry, RHIDescriptorIndex index, ID3D12Resource* pResource, const BindlessHandleSet& handle,
                                  RHIBufferHandle buffer, RHITextureHandle texture, RHIBindlessLink link, uint32 sliceOffset = 0 );

        /** @brief 비운 인덱스를 기록 경로의 읽기 칸에서 바로 지우고 GPU 펜스 뒤에 프리리스트로 돌려보냅니다. `_bindless._mutex` 배타 락 아래에서 부릅니다. */
        void deferFreeBindlessIndex( RHIDescriptorIndex index );

        /** @brief 버퍼 복사를 어디에 기록하는가입니다. */
        enum class UploadOrder : uint8
        {
            FrameStream, ///< 프레임 스트림의 지금 자리 — 앞서 낸 리스트 뒤, 뒤에 내는 리스트 앞에 실행된다
            BeforeFrame, ///< 업로드 리스트 — 다음 제출의 맨 앞에 실행된다(프레임 밖 · 다른 스레드 · 새 버퍼의 첫 내용)
        };

        /** @brief 조각들을 스테이징에 모아 복사와 상태 전이를 @p order 자리에 기록합니다. 스테이징 · 업로드 리스트를 못 얻으면 `Busy` 이고 아무것도 기록하지 않는다. */
        [[nodiscard]] RHISubmitResult recordBufferCopies( const RHICheckedBufferRegions& regions, UploadOrder order );
        /**
         * @brief 스테이징 @p pSource 의 @p sourceOffset 부터 이어진 바이트를 @p pRegions 의 목적 구간으로 복사하고 상태 전이를 @p pList 에 기록합니다.
         * @details 스테이징 힙은 번호가 아니라 인자로 받는다(칸의 힙은 커지면 바뀐다).
         */
        void recordStagedCopies( ID3D12GraphicsCommandList* pList, RHIBufferHandle buffer, ID3D12Resource* pDestination, ID3D12Resource* pSource, uint64 sourceOffset,
                                 const RHIBufferCopyRegion* pRegions, uint32 regionCount );
        /**
         * @brief 현재 프레임 링 슬롯의 스테이징 힙에서 sizeBytes 를 bump 할당합니다.
         * @details 같은 펜스 구간의 앞선 복사가 GPU 에서 도는 중일 수 있어 구간이 바뀔 때만 되감습니다. 부르는 쪽이 `_uploadSlotMutex` 를 쥡니다.
         */
        bool allocateUploadStaging( uint64 sizeBytes, uint64 alignment, uint32& outSlotIndex, uint64& outOffset, void*& pOutMapped );
        /**
         * @brief 슬롯 @p slotIndex 의 펜스 구간이 바뀌었으면 앞 구간의 복사가 끝나기를 기다려 얼로케이터를 Reset 하고 스테이징을 되감습니다. 부르는 쪽이 `_uploadSlotMutex` 를 쥡니다.
         * @details 그 슬롯의 복사 리스트가 앞 구간에서 열린 채면(프레임 제출과 Signal 사이에 연 복사) 내보내고, 프레임 스트림 복사가 남았으면 되감지 않는다.
         */
        [[nodiscard]] bool beginUploadPeriod( uint32 slotIndex );
        /** @brief 슬롯 @p slotIndex 의 복사 리스트를 엽니다(`beginUploadPeriod` 뒤). 다른 칸이 열려 있으면 먼저 내보냅니다. 닫고 제출하는 것은 `D3D12RHIDevice::flushPendingUploads`. */
        [[nodiscard]] bool openUploadList( uint32 slotIndex );
        /**
         * @brief 번호 @p index 의 오프라인 뷰를 링 슬롯 @p slot 의 bindless 사본에 복사합니다(`CopyDescriptorsSimple`).
         * @details 새 번호 등록은 모든 슬롯에 바로 쓴다(그 번호는 펜스 뒤에야 다시 나가 진행 중 프레임이 읽지 않는다). 산 번호의 다시 쓰기는
         *          `_bindlessRingMirror` 에 예약하고 링이 그 슬롯에 들어온 직후에만 쓴다(`flushBindlessRingSlot`) — 진행 중 커맨드가 읽는 디스크립터를 덮지 않는다.
         */
        void copyBindlessDescriptorToRingSlot( uint32 slot, RHIDescriptorIndex index );
        /** @brief 새 번호 @p index 의 디스크립터를 모든 링 사본에 씁니다(등록 · null 텍스처). */
        void copyBindlessDescriptorToAllRingSlots( RHIDescriptorIndex index );
        /** @brief 링이 지금 슬롯에 들어온 직후(앞 사용의 펜스를 지난 뒤, 기록 전) 그 슬롯의 예약된 다시 쓰기를 사본에 씁니다. `prepareRecordingSlot` 이 부른다. */
        void flushBindlessRingSlot();
        /**
         * @brief 프레임 스트림의 다음 세그먼트를 열고 기록 대상으로 만듭니다.
         * @details 커맨드 리스트가 제출될 때마다 스트림을 여기서 자른다(executeCommandList 참고).
         */
        ID3D12GraphicsCommandList4* beginNextFrameSegment();
        /** @brief 남은 트랜지언트 힙 핸들을 모두 놓습니다(장치 종료 — 할당기보다 먼저). */
        void releaseTransientHeaps();

    private:
        /// @brief 트랜지언트 힙(`createTransientHeap`)입니다. 핸들을 놓아도 그 위의 placed 텍스처가 각자 힙을 붙든다(`SetPrivateDataInterface`).
        RHITransientHeapTable<Microsoft::WRL::ComPtr<D3D12MA::Allocation>> _transientHeaps;

    private:
        Microsoft::WRL::ComPtr<IDXGIFactory4>              _factory; ///< 기동 때 어댑터를 고르고 메인 스왑체인을 만든 팩터리. 다른 창의 스왑체인도 이것으로 만든다
        Microsoft::WRL::ComPtr<ID3D12Device>               _device;
        Microsoft::WRL::ComPtr<D3D12MA::Allocator>         _allocator; ///< 이 디바이스의 모든 버퍼 · 텍스처 메모리를 준다. 자원이 모두 사라진 뒤 놓는다(`releaseAllocator`).
        Microsoft::WRL::ComPtr<ID3D12CommandQueue>         _commandQueue;
        AsyncComputeQueue                                  _asyncComputeQueue;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>       _rtvHeap; ///< 메인 스왑체인 백버퍼의 RTV 만 든다(오프스크린은 쪽 목록)
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>       _cbvHeap;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>       _offlineViewHeap;        ///< CPU 전용 뷰 힙. 슬롯 테이블 CopyDescriptors 의 원본과 null 뷰를 담는다.
        Microsoft::WRL::ComPtr<ID3D12RootSignature>        _rootSignature;          ///< 그래픽스와 컴퓨트가 같이 쓴다(같은 블롭).
        uint64                                             _rootSignatureHash{ 0 }; ///< 루트 시그니처 블롭의 해시 — 파이프라인 라이브러리의 이름에 든다
        PipelineLibrary                                    _pipelineLibrary;
        Microsoft::WRL::ComPtr<ID3D12Resource>             _nullConstantBuffer; ///< 걸지 않은 b 슬롯이 읽는 0 버퍼(루트 CBV 는 null 을 읽을 수 없다)
        Microsoft::WRL::ComPtr<ID3D12CommandSignature>     _drawCommandSignature;
        Microsoft::WRL::ComPtr<ID3D12CommandSignature>     _drawIndexedCommandSignature;
        Microsoft::WRL::ComPtr<ID3D12CommandSignature>     _dispatchCommandSignature;
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator>     _arrCommandAllocator[constant::render::kMaxFrameCountInFlight];
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> _commandList;

        /// @brief 이번 프레임에 큐로 넘길 커맨드 리스트들입니다. 기록 순서가 곧 실행 순서입니다.
        vector<ID3D12CommandList*> _listPendingSubmit;
        /// @brief 프레임 스트림을 자를 때마다 풀에서 빌린 추가 세그먼트들입니다(프레임 끝에 반납합니다).
        vector<CommandListEntry> _listFrameSegment;
        /// @brief 지금 기록 중인 프레임 세그먼트입니다. beginFrame 이 _commandList 로 시작합니다.
        ID3D12GraphicsCommandList4* _pActiveFrameList;
        /// @brief 병렬 기록용 리스트와 얼로케이터의 재사용 풀입니다. 태스크 스레드가 동시에 빌려 가므로 잠급니다.
        mutable mutex _commandListPoolMutex;
        /// @brief 구조 버퍼 복사 리스트(`StructuredUploadSlot`)의 기록과, 프레임 리스트 제출 · 프레임 펜스 Signal 과 값 올리기를 지킵니다. 열어 두는 동안 잠급니다.
        /// @details 텍스처 전송은 이 락을 잡지 않습니다(`D3D12TransferQueue`). 그래서 큰 텍스처의 소스 복사 · 풋프린트 계산 · 리스트 기록이 렌더 스레드의 프레임 제출과 겨루지 않는다.
        mutex                                          _uploadSlotMutex;
        vector<CommandListEntry> _listFreeCmdListEntry SW_GUARDED_BY( _commandListPoolMutex );
        /// @brief 컴퓨트 큐 리스트(COMPUTE 종류)의 재사용 풀입니다. DIRECT 쌍과 섞으면 다른 큐에 낼 수 없는 리스트를 빌려 준다.
        vector<CommandListEntry> _listFreeComputeCmdListEntry SW_GUARDED_BY( _commandListPoolMutex );

        /** @brief 살아 있는 커맨드 리스트입니다(소유하지 않습니다). 종료할 때 연결을 끊어 줍니다. */
        RHILiveCommandListTracker<D3D12RHICommandContext> _liveCommandLists;
        OnlineBlockPool                                   _onlineBlockPool;

        /**
         * @brief GPU 타임스탬프입니다. 링 슬롯마다 `constant::render::kMaxGPUTimestampSlot` 개의 슬롯을 씁니다.
         * @details 읽기는 `prepareRecordingSlot()` 이 그 슬롯의 펜스를 통과시킨 직후에 한다. 그때가
         *          "그 프레임의 GPU 작업이 끝났음" 이 이미 보장된 유일한 지점이라, 측정하려고 파이프라인을
         *          멈춰 세우는 일이 없다.
         */
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> _timestampHeap;
        Microsoft::WRL::ComPtr<ID3D12Resource>  _timestampReadback;
        uint64                                  _timestampFrequency;
        /// @brief 컴퓨트 큐 틱에 더하면 직접 큐 시계가 되는 값입니다(렌더 스레드만). 같은 카운터면 0 이다.
        int64 _computeClockOffsetTick;
        /// @brief 시계가 다른 장치에서 마지막으로 잰 뒤 읽은 프레임 수입니다(렌더 스레드만). 시계는 GPU 가 쉬면 멈출 수 있어 다시 잰다.
        uint32 _computeClockAgeFrames;
        /// @brief 프레임을 기록하는 스레드입니다(프레임 밖이면 빈 값). 이 스레드의 갱신은 프레임 스트림에, 다른 스레드의 갱신은 업로드 리스트에 기록한다. 업로드 스레드도 읽어 atomic 입니다.
        atomic<thread::id> _frameThreadID{ thread::id{} };
        // 쿼리 힙은 리셋하지 않아 안 적은 칸에 지난 사이클 값이 남는다. 그래서 `_timestampRing` 의 슬롯 비트로 가린다.
        StructuredUploadSlot _arrStructuredUploadSlot[constant::render::kMaxFrameCountInFlight];
        /**
         * @brief 복사 리스트가 열려 있고 아직 제출하지 않은 복사가 있는 업로드 슬롯입니다. 없으면 빈 값입니다(`_uploadSlotMutex`).
         * @details 열린 리스트는 장치에 하나다. 슬롯마다 열림 표시를 두면 프레임 밖 업로드(프레임 앞 렌더 명령의 자원 만들기)가 연 리스트와 다음 링 칸의 리스트가 함께 열리고,
         *          제출 순서를 슬롯 번호로 정해 뒤에 기록한 복사가 먼저 실행됐다 — 0 채움이 그 뒤의 갱신을 덮고, 추적 상태로 적은 배리어의 앞 상태가 어긋났다(디버그 레이어 527).
         *          다른 칸을 열려면 열린 리스트를 먼저 낸다. 같은 ExecuteCommandLists 안에서는 버퍼가 COMMON 으로 감쇠하지 않아 순서가 곧 상태다.
         *          https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#state-decay-to-common
         *          Vulkan 도 열린 업로드 커맨드버퍼가 하나다(`VulkanStagedUploads`).
         */
        optional<uint32> _openUploadSlotIndex;

        /// @brief 버퍼 · 텍스처 레코드입니다. 칸 찾기는 락이 없고(`SlotHandleTable::find`), 추적 상태도 칸 안의 원자값이라 배리어가 락을 잡지 않는다.
        SlotHandleTable<BufferRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle>   _gpuBuffers;
        SlotHandleTable<TextureRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHITextureHandle> _gpuTextures;
        /// @brief 이 stride 로 적힌 버퍼는 원시 버퍼다(`RHIBufferUsage::Raw` — SRV · UAV 가 R32_TYPELESS RAW 뷰).
        static constexpr uint32 kRawViewStride = 0;
        /// @brief 구조 버퍼 핸들에서 원소 stride 를 찾는 맵입니다(bindless SRV, UAV 생성용 — `kRawViewStride` 면 RAW 뷰). 등록이 배타 락 안에서 읽습니다.
        unordered_map<RHIBufferHandle, uint32> _mapStructuredStride SW_GUARDED_BY( _bindless._mutex );

        OffscreenViewHeap                           _offscreenViewHeap;
        RHIDescriptorRingMirror _bindlessRingMirror SW_GUARDED_BY( _bindless._mutex ); ///< 산 번호 다시 쓰기를 링 슬롯마다 그 차례에 쓰도록 예약한다
        RHIConstantBufferMirror                     _constantBufferMirror;             ///< 한 번 쓴 상수 버퍼를 나머지 링 슬롯에도 채운다.

        SlotHandleTable<D3D12PipelineStateRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIPipelineStateHandle> _pipelineStates;

        /// @brief 메인 창의 백버퍼 묶음입니다. 백버퍼, 인덱스, 리소스 상태, Present 가 모두 여기 모여 있습니다.
        D3D12RHISwapChain _swapChain;
        /// @brief 다른 창(`createSwapChain`)과 이 프레임에 그린 창입니다(`endFrame` 이 표시한 뒤 비운다).
        RHISwapChainManager<D3D12RHISwapChain> _windowSwapChains;

        uint8                  _bValidationLayer            : 1; ///< 디버그 레이어를 켰다(`RHIDeviceDesc::_bValidationLayer`, 배포가 아닌 구성). 장치를 만들 때 한 번 정한다
        uint8                  _bDRED                       : 1; ///< DRED 를 켰다(`RHIDeviceDesc::_bDRED`). 장치를 만들 때 한 번 정한다 — 배포 구성의 소실 보고가 이것을 본다
        uint8                  _bWaveOperations             : 1; ///< 드라이버가 SM6.0 웨이브 연산을 준다(`D3D12_FEATURE_DATA_D3D12_OPTIONS1::WaveOps`)
        uint8                  _bVertexPipelineShaderWrites : 1; ///< 어댑터의 기능 수준이 11_1 이상이다(`RHICapabilities::_bVertexPipelineShaderWrites`)
        [[maybe_unused]] uint8 _reservedPassFlags           : 4;
        /// @brief 디바이스 제거(DEVICE_HUNG/REMOVED) 상태를 이미 한 번 로그로 남겼으면 true 입니다. 매
        /// 프레임 flushDebugMessages() 가 똑같은 검증 메시지 수십 줄을 끝없이 반복 출력하는 것을 막습니다.
        /// 렌더 스레드 · 기록 워커(리스트 생성) · PSO 생성이 함께 읽고 쓰므로 atomic 입니다(비트필드면 옆 비트와 한 바이트를 고쳐 쓴다).
        atomic<uint8> _bDeviceRemovedLogged;
        /// @brief 컴퓨트 큐 타임스탬프를 직접 큐 시계로 읽을 수 있는가입니다(`isComputeQueueTimestampComparable`). 힙을 만들 때 한 번 정하고, 병렬 기록 워커가 읽어 atomic 이다.
        atomic<uint8> _bComputeTimestampComparable;
        /// @brief 지금까지 새로 만든 (리스트, 얼로케이터) 쌍 수입니다. 풀이 끝없이 늘어나는지 확인하기 위한 계측입니다.
        atomic<uint32> _commandListEntryCreated;
        /// @brief 브레드크럼 버퍼의 칸 수입니다 — [0] 시작 표지(MARKER_IN) · [1] 끝 표지(MARKER_OUT, `GPUBreadcrumbs::kEndMarkerBit`).
        static constexpr uint32 kBreadcrumbSlotCount = 2;
        /// @brief 브레드크럼 버퍼를 따로 두는 큐 수입니다 — [0] 그래픽스(DIRECT) · [1] 비동기 컴퓨트(COMPUTE).
        static constexpr uint32 kBreadcrumbQueueCount = 2;
        /**
         * @brief 큐 하나의 GPU 브레드크럼 버퍼입니다(`IRHICommandList::writeBreadcrumb`) - 읽기 힙의 uint32 두 칸 버퍼를 영속 매핑해 두고 `WriteBufferImmediate` 가 패스 id 를 쓴다(시작 MARKER_IN · 끝 MARKER_OUT).
         * @details 디바이스를 잃은 뒤에도 CPU 가 이 매핑으로 마지막으로 닿은 패스를 읽는다(`readLastBreadcrumbs`). 만들지 못했거나 `-rhi-breadcrumbs`(`_rhi._gpuBreadcrumbs`)가 꺼졌으면 주소가 0 이다.
         *          큐마다 따로다 — 한 버퍼를 두 큐가 쓰면 서로 기다리지 않는 쓰기라 디버그 레이어가 큐 사이 경합(id 1047)으로 막았다(같은 버퍼의 다른 칸이어도 자원 단위로 본다).
         */
        struct BreadcrumbTrack
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _buffer;
            D3D12_GPU_VIRTUAL_ADDRESS              _address{ 0 };
            const volatile uint32*                 _pMapped{ nullptr };
        };
        BreadcrumbTrack _arrBreadcrumb[kBreadcrumbQueueCount];
        atomic<uint32>  _validationMessageCount;   ///< 디버그 레이어가 알린 경고 이상의 메시지 수. 로그로 남길 앞의 몇 개를 가린다(`onValidationMessage`)
        DWORD           _validationCallbackCookie; ///< `RegisterMessageCallback` 이 준 번호입니다. 0 이면 등록하지 않았다.

        /// @brief 디바이스 프레임 스트림(스왑체인 begin/endFrame 과 백버퍼 패스)의 기록 상태입니다.
        /// @details RenderThread 가 백버퍼 렌더 패스(beginRenderPass `kRHIBackBufferTexture`)를 여는 정식 경로입니다. 패스별
        ///          커맨드 리스트(`D3D12RHICommandContext`)와는 다른 스트림이라는 뜻일 뿐입니다.
        RecordingState _frameStreamState;

        /// @brief 셰이더 가시 힙의 번호 발급기입니다. SRV/CBV 와 UAV 가 같은 힙 인덱스 공간을 나눈다 — 셰이더가 RWStructuredBuffer<T> name[] 을
        /// 그 번호로 고르므로 힙 슬롯 번호와 같아야 한다. 0 번은 null 텍스처 자리라 초기화가 그 다음부터 내게 한다.
        RHIBindlessIndexAllocator _bindlessIndexAllocator SW_GUARDED_BY( _bindless._mutex );
        /// @brief 텍스처 SRV · 버퍼 SRV/CBV · UAV 표와 잠금입니다(셋이 `_bindlessIndexAllocator` 를 나눈다). 힙 뷰가 GPU 에 읽히므로 비운 번호는 펜스 뒤에 다시 낸다.
        /// 구조를 바꾸는 register/unregister 와 파괴만 배타로 잡습니다. 기록 중의 읽기(컨텍스트의
        /// resolveBufferAddress, resolveOfflineView)는 이 락도 등록표도 보지 않고 고정 크기 표 `_arrBindlessReadSlot` 를 읽습니다. 병렬 기록 중의 등록 ·
        /// 해제는 `requireRegistryMutableNow` 가 멈춥니다.
        RHIBindlessState<BindlessResourceRecord, BindlessResourceRecord, BindlessResourceRecord, RHIBindlessOwnerOf<BindlessResourceRecord>,
                         RHIBindlessOwnerOf<BindlessResourceRecord>, RHIBindlessReuse::AfterFence>
            _bindless;
        /// @brief 기록 경로가 락 없이 읽는 번호별 값입니다(`RHIBindlessReadSlot`). 쓰기는 `_bindless._mutex` 배타 락 아래 `publishBindlessReadSlot` · `retireBindlessReadSlot` 만 한다(종료는 읽는 쪽이 없어 표를 새로 만든다).
        FixedCountArray<RHIBindlessReadSlot, kBindlessDescriptorCapacity> _arrBindlessReadSlot;

        UINT _rtvDescriptorSize;
        UINT _cbvDescriptorSize;

        /// @brief 프레임 펜스입니다. Signal 하는 값은 기록 시리얼(`_frameFenceRing`)이다.
        /// @details Signal 과 시리얼 올리기는 `_uploadSlotMutex` 안에서 한 덩어리로 한다. 구조 버퍼 갱신이 같은 락 안에서 시리얼을 읽고 복사를 실행하므로
        ///          "복사가 끝나는 펜스" 가 Signal 순서와 어긋나지 않는다(락 밖이면 Signal(V) 뒤에 실행된 복사가 V 를 받는다).
        Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
        /// @brief 프레임 스트림이 기록 중일 때의 GPU 유휴 대기 펜스입니다(`waitForPreviousFrame`). 기록 중에 프레임 펜스를 Signal 하면 시리얼이 올라 기록 칸이 프레임 도중에 바뀐다.
        Microsoft::WRL::ComPtr<ID3D12Fence> _idleFence;
        UINT64                              _idleFenceValue; ///< 마지막으로 Signal 한 유휴 대기 값(렌더 스레드 역할만 올린다)
        /// @brief 텍스처 전송을 내는 큐 · 펜스 · 작업입니다.
        D3D12TransferQueue _transferQueue;
        /// @brief 업로드 스테이징 링입니다(`_rhi._stagingRingMegabytes`).
        D3D12StagingRing _uploadRing;
        D3D12StagingRing _readbackRing; ///< 텍스처 되읽기 도착지(READBACK 힙). 예전에는 되읽기마다 읽기 버퍼를 새로 만들었다
        /// @brief 아직 가져가지 않은 텍스처 읽기입니다(시리얼로 찾습니다).
        RHIPendingReadbackTable<TextureReadbackRecord> _readbackTable;

        /** @brief 프레임 스트림 컨텍스트입니다. 백버퍼 패스와 Present 가 여기에 기록합니다. */
        sw::unique_ptr<D3D12RHICommandContext> _frameStreamContext;
    };
} // namespace sw

#endif
