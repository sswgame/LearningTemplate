/**
 * @file D3D12RHISwapChain.h
 * @brief 창 하나에 붙는 D3D12 백버퍼 모음입니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Foundation/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/DX/DXGISwapChain.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    /**
     * @class D3D12RHISwapChain
     * @brief 창 하나의 백버퍼 모음입니다. 스왑체인을 만들고, 다음 백버퍼를 고르고, 백버퍼 상태를 지킵니다. 크기 · 색 공간 · Present 는 `DXGISwapChain` 이 한다.
     * @details 백버퍼 리소스 상태와 그 상태를 바꾸는 배리어를 이 객체가 함께 가집니다. 상태를 바꾸는 곳
     *          (`beginRenderPass` / `blitTexture` / `endFrame`)이 각자 배리어를 기록하면 서로 어긋납니다.
     * @note 메인 창의 RTV 힙은 디바이스가 소유합니다. 오프스크린 렌더 타깃과 같은 힙을 쓰기 때문입니다.
     *       백버퍼는 그 힙의 앞쪽 `bufferCount()` 슬롯을 차지하고, 오프스크린은 그 뒤부터 씁니다.
     *       다른 창(`IRHIDevice::createSwapChain`)은 백버퍼 수만큼의 RTV 힙을 스스로 가진다(`createOwnedRTVHeap`) — 디바이스 힙의 칸 배치를 건드리지 않는다.
     */
    class D3D12RHISwapChain final : public DXGISwapChain<IDXGISwapChain3>
    {
    public:
        D3D12RHISwapChain();
        ~D3D12RHISwapChain() override = default;

        /**
         * @brief DXGI 스왑체인을 만듭니다.
         * @details 창 핸들이 없거나 크기가 0 이면 네이티브 스왑체인 없이 크기만 기억한 상태로
         *          성공합니다. 오프스크린 전용(테스트, 헤드리스) 디바이스가 그 경로입니다.
         */
        [[nodiscard]] bool initialize( IDXGIFactory4* pFactory, ID3D12CommandQueue* pQueue, const RHISwapChainDesc& desc );

        /** @brief 이 창의 백버퍼 RTV 힙을 만듭니다(다른 창 전용 — 메인 창은 디바이스 힙을 쓴다). */
        [[nodiscard]] bool createOwnedRTVHeap( ID3D12Device* pDevice );
        /** @brief `createOwnedRTVHeap` 이 만든 힙입니다. 메인 창은 nullptr 입니다. */
        ID3D12DescriptorHeap* getOwnedRTVHeap() const { return _ownedRTVHeap.Get(); }

        /** @brief 백버퍼와 네이티브 스왑체인을 모두 놓습니다. */
        void shutdown();

        /**
         * @brief 백버퍼를 얻어 RTV 를 만듭니다. RTV 힙의 앞쪽 `bufferCount()` 슬롯을 씁니다.
         * @note 하나라도 실패하면 전부 비웁니다. 일부만 null 인 채로 두면 크기는 정상이라
         *       범위 검사를 통과해버리고, null 리소스가 그대로 배리어에 들어가 GPU PageFault 가 됩니다.
         */
        void createBackBuffers( ID3D12Device* pDevice, ID3D12DescriptorHeap* pRTVHeap, uint32 rtvDescriptorSize );

        /** @brief 백버퍼만 놓습니다 (스왑체인은 유지). ResizeBuffers 전에 반드시 필요합니다. */
        void releaseBackBuffers();

        /**
         * @brief 백버퍼를 @p rotation 의 이미지 크기(실제 크기)로 바꾸고(`DXGISwapChain::resize`), 추적 상태를 PRESENT 로 맞춥니다.
         * @warning 부르기 전에 GPU 가 이전 프레임을 다 썼음이 보장돼야 하고, 백버퍼도 놓여 있어야 합니다.
         * @return ResizeBuffers 성공 여부. 실패하면 백버퍼가 비워진 채로 남습니다.
         */
        bool resize( const RHISurfaceRotation& rotation );

        /**
         * @brief 색 공간을 바꾸고(`DXGISwapChain::setColorSpace`), 추적 상태를 PRESENT 로 맞춥니다.
         * @warning `resize` 와 같다 — GPU 가 이전 프레임을 다 썼고 백버퍼가 놓여 있어야 합니다.
         * @return 실패하면 false 이고 백버퍼가 비워진 채로 남습니다(부르는 쪽이 다시 만든다). 색 공간은 성공했을 때만 바뀐다.
         */
        [[nodiscard]] bool setColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata );

        /** @brief 다음에 그릴 백버퍼를 고릅니다 (DXGI 가 정해 준 현재 인덱스를 읽어옵니다). */
        void acquireNextImage();

        /**
         * @brief 현재 백버퍼를 `stateAfter` 로 전이합니다. 이미 그 상태면 아무것도 하지 않습니다.
         * @details 백버퍼의 리소스 상태는 커맨드 리스트가 아니라 리소스 자체에 속한 전역 상태라
         *          이 객체가 보관합니다.
         */
        void transitionTo( ID3D12GraphicsCommandList* pCmdList, D3D12_RESOURCE_STATES stateAfter );

        /** @brief 표시 직후의 상태(PRESENT)로 되돌려 기록합니다. Present 뒤 동기화용입니다. */
        void markPresented();

        /**
         * @brief 병렬 기록 중 배리어 감시자를 붙입니다(디바이스 자신).
         * @details 스왑체인은 디바이스를 모르는 편이 낫지만, "기록 중에 상태가 바뀌면 알린다" 는
         *          감시는 디바이스가 맡고 있습니다. 그 한 가지만 포인터로 받습니다.
         */
        void setBarrierWatcher( const IRHIDevice* pWatcher ) { _pBarrierWatcher = pWatcher; }

        /** @brief 렌더 스레드 역할의 소유자를 맞춥니다(디바이스의 `onRenderThreadRoleChanged`). 빈 id 면 놓습니다. */
        void attachRenderThread( std::thread::id owner )
        {
            if ( owner == std::thread::id{} )
                _renderThread.detach();
            else
                _renderThread.attachToThread( owner );
        }
        /** @brief 렌더 스레드 역할입니다 — 렌더 스레드를 세운 뒤 다른 스레드가 백 버퍼를 다시 만들 때 빌린다(`ScopedThreadRoleBorrow`). */
        ThreadRole& getRenderThreadRole() { return _renderThread; }

        /** @brief 지금 그릴 수 있는 백버퍼가 준비돼 있는지 확인합니다. */
        bool isBackBufferReady() const
        {
            _renderThread.assumeHeldByJoinedTask(); // 병렬 패스 기록 태스크도 부른다(렌더 스레드가 합류를 기다린다)
            return _backBufferIndex < _listBackBuffer.size();
        }
        uint32 getBufferCount() const { return _bufferCount; }

        /** @brief 현재 백버퍼 리소스를 반환합니다. 준비 안 됐으면 nullptr 입니다. */
        ID3D12Resource* getCurrentBackBuffer() const;

        /** @brief 현재 백버퍼의 RTV 를 반환합니다. 준비 안 됐으면 `{ 0 }` 입니다. */
        D3D12_CPU_DESCRIPTOR_HANDLE getCurrentRTV() const;

        D3D12_RESOURCE_STATES getState() const;

    private:
        ThreadRole                                                     _renderThread; ///< 렌더 스레드 역할 — 백 버퍼 목록 · 인덱스는 프레임 진행(렌더 스레드와 그 병렬 기록 태스크)만 만지고 인덱스는 기록 밖(acquireNextImage)에서만 바뀐다(잠금이 아니라 분석용 능력)
        vector<Microsoft::WRL::ComPtr<ID3D12Resource>> _listBackBuffer SW_GUARDED_BY( _renderThread );
        vector<D3D12_CPU_DESCRIPTOR_HANDLE>                            _listBackBufferRTV;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>                   _ownedRTVHeap; ///< 다른 창의 백버퍼 RTV 힙입니다(`createOwnedRTVHeap`). 메인 창은 비어 있다

        /// @brief 소유하지 않는 감시자입니다(setBarrierWatcher 참고).
        const IRHIDevice* _pBarrierWatcher;

        HWND                    _pHWnd;
        uint32                  _bufferCount;
        uint32 _backBufferIndex SW_GUARDED_BY( _renderThread ){ 0 };

        /// @brief 현재 백버퍼의 실제 리소스 상태입니다. `transitionTo` 만 이 값을 바꿉니다.
        /// @details `_stateMutex` 로 보호합니다. RenderGraph::executeParallel 이 같은 레벨의 패스
        ///          콜백을 여러 태스크 스레드에서 동시에 돌리는데, 백버퍼를 타깃으로 하는 패스가
        ///          둘 이상이면 그 콜백들이 동시에 이 상태를 읽고 바꿉니다. 락이 없으면 둘 다
        ///          "아직 RENDER_TARGET 이 아니다" 를 보고 각자 배리어를 기록해서, 두 번째 것이
        ///          before==after 가 됩니다(D3D12 검증 오류 → 디바이스 제거).
        mutable mutex         _stateMutex;
        D3D12_RESOURCE_STATES _state;
    };
} // namespace sw
#endif
