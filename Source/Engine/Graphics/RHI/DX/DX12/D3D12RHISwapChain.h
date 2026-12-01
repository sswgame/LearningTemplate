/**
 * @file D3D12RHISwapChain.h
 * @brief 창 하나에 붙는 D3D12 백버퍼 모음입니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Foundation/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/DX/DXGISwapChainBuffers.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHISwapChain.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    /**
     * @class D3D12RHISwapChain
     * @brief 창 하나의 백버퍼 모음입니다. 스왑체인을 만들고, 크기를 바꾸고, 다음 백버퍼를 고르고, 화면에 표시합니다.
     * @details 백버퍼 리소스 상태와 그 상태를 바꾸는 배리어를 이 객체가 함께 가집니다. 상태를 바꾸는 곳
     *          (`beginRenderPass` / `blitTexture` / `endFrame`)이 각자 배리어를 기록하면 서로 어긋납니다.
     * @note 메인 창의 RTV 힙은 디바이스가 소유합니다. 오프스크린 렌더 타깃과 같은 힙을 쓰기 때문입니다.
     *       백버퍼는 그 힙의 앞쪽 `bufferCount()` 슬롯을 차지하고, 오프스크린은 그 뒤부터 씁니다.
     *       다른 창(`IRHIDevice::createSwapChain`)은 백버퍼 수만큼의 RTV 힙을 스스로 가진다(`createOwnedRTVHeap`) — 디바이스 힙의 칸 배치를 건드리지 않는다.
     */
    class D3D12RHISwapChain final : public IRHISwapChain
    {
    public:
        D3D12RHISwapChain();
        ~D3D12RHISwapChain() override                            = default;
        D3D12RHISwapChain( const D3D12RHISwapChain& )            = delete;
        D3D12RHISwapChain& operator=( const D3D12RHISwapChain& ) = delete;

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
         * @brief 백버퍼를 @p rotation 의 이미지 크기(실제 크기)로 바꿉니다. 돌리지 않는 창은 Identity 를 넘긴다.
         * @warning 부르기 전에 GPU 가 이전 프레임을 다 썼음이 보장돼야 하고, 백버퍼도 놓여 있어야 합니다.
         * @return ResizeBuffers 성공 여부. 실패하면 백버퍼가 비워진 채로 남습니다.
         */
        bool resize( const RHISurfaceRotation& rotation );

        /**
         * @brief 색 공간을 바꿉니다 — 그 색 공간의 포맷(`RHISwapChainDesc::getFormatFor`)으로 `ResizeBuffers` 한 뒤 `SetColorSpace1` · `SetHDRMetaData` 를 알린다.
         * @warning `resize` 와 같다 — GPU 가 이전 프레임을 다 썼고 백버퍼가 놓여 있어야 합니다.
         * @return 실패하면 false 이고 백버퍼가 비워진 채로 남습니다(부르는 쪽이 다시 만든다). 색 공간은 성공했을 때만 바뀐다.
         */
        [[nodiscard]] bool setColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata );
        /** @brief 색 공간은 그대로 두고 HDR10 마스터링 값만 다시 알립니다(버퍼를 놓지 않아도 된다). HDR10 이 아니면 값만 기억합니다. 실패하면 옛 값을 다시 알리고 false 입니다. */
        [[nodiscard]] bool setDisplayMetadata( const RHIDisplayMetadata& metadata );

        /** @brief 다음에 그릴 백버퍼를 고릅니다 (DXGI 가 정해 준 현재 인덱스를 읽어옵니다). */
        void acquireNextImage();

        /**
         * @brief 화면에 표시합니다. 네이티브 스왑체인이 없으면 S_OK 로 아무것도 하지 않습니다.
         * @details VSync 를 끈 경우 티어링 플래그를 함께 넘깁니다. 스왑체인 생성 플래그와 짝이어야
         *          합니다(RHIDxgiTearing.h). 짝이 맞지 않으면 DXGI 가 INVALID_CALL 을 반환합니다.
         */
        HRESULT present( bool vsync );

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

        /** @brief 네이티브 스왑체인이 있는지 확인합니다(오프스크린 전용 디바이스면 false). */
        bool isValid() const { return _swapChain != nullptr; }

        /** @brief 지금 그릴 수 있는 백버퍼가 준비돼 있는지 확인합니다. */
        bool isBackBufferReady() const
        {
            _renderThread.assumeHeldByJoinedTask(); // 병렬 패스 기록 태스크도 부른다(렌더 스레드가 합류를 기다린다)
            return _backBufferIndex < _listBackBuffer.size();
        }
        uint32 getBufferCount() const { return _bufferCount; }
        /** @brief 백버퍼 포맷입니다 — 색 공간에서 정한다(`RHISwapChainDesc::getFormatFor`). DXGI 는 요청 포맷을 그대로 만듭니다(Vulkan 처럼 협상하지 않습니다). */
        RHIFormat getFormat() const { return RHISwapChainDesc::getFormatFor( _colorSpace, _sdrFormat ); }
        /** @brief SDR 일 때의 백버퍼 포맷입니다(다른 창은 늘 이 포맷의 SDR 로 만든다). */
        RHIFormat getSDRFormat() const { return _sdrFormat; }
        /** @brief 지금 화면에 내는 색 공간입니다. */
        RHIColorSpace getColorSpace() const { return _colorSpace; }
        /** @brief `ResizeBuffers` 에 다시 넘길 서술입니다. */
        DXGISwapChainBuffers makeBuffers() const { return DXGISwapChainBuffers{ _swapChain.Get(), _bufferCount, getImageExtent(), _swapChainFlags, _sdrFormat, _bForcedHDROutput }; }
        /** @brief 창이 놓인 모니터가 받는 출력입니다(만들 때 · 크기 · 색 공간을 바꿀 때 묻는다 — `queryDXGIDisplayOutputSupport`). 개발 강제 HDR 출력이면 HDR 도 받는다. */
        DXGIDisplayOutputSupport getDisplayOutputSupport() const { return _displayOutputSupport.withForcedHDR( _bForcedHDROutput != SW_FALSE ); }
        /** @brief 개발 강제 HDR 출력을 켜고 끕니다(`IRHIDevice::setForcedHDROutput`). 다음 색 공간 바꿈부터 듣는다. */
        void setForcedHDROutput( bool bForced ) { _bForcedHDROutput = bForced ? SW_TRUE : SW_FALSE; }
        /** @brief 창이 놓인 모니터가 받는 출력을 다시 묻습니다(창이 다른 모니터로 옮겨졌을 때). */
        void refreshDisplayOutputSupport() { _displayOutputSupport = queryDXGIDisplayOutputSupport( _swapChain.Get() ); }
        /** @brief 백버퍼 이미지 크기입니다. 개발 강제 회전이면 논리 크기와 너비 · 높이가 맞바뀌고, DXGI 가 창에 맞춰 늘려 보인다. */
        RHIPhysicalExtent getImageExtent() const { return _rotation.getPhysicalExtent(); }
        RHILogicalExtent  getLogicalExtent() const override { return _rotation._logicalExtent; }

        /** @brief 현재 백버퍼 리소스를 반환합니다. 준비 안 됐으면 nullptr 입니다. */
        ID3D12Resource* getCurrentBackBuffer() const;

        /** @brief 현재 백버퍼의 RTV 를 반환합니다. 준비 안 됐으면 `{ 0 }` 입니다. */
        D3D12_CPU_DESCRIPTOR_HANDLE getCurrentRTV() const;

        D3D12_RESOURCE_STATES getState() const;

    private:
        Microsoft::WRL::ComPtr<IDXGISwapChain3>                        _swapChain;
        ThreadRole                                                     _renderThread; ///< 렌더 스레드 역할 — 백 버퍼 목록 · 인덱스는 프레임 진행(렌더 스레드와 그 병렬 기록 태스크)만 만지고 인덱스는 기록 밖(acquireNextImage)에서만 바뀐다(잠금이 아니라 분석용 능력)
        vector<Microsoft::WRL::ComPtr<ID3D12Resource>> _listBackBuffer SW_GUARDED_BY( _renderThread );
        vector<D3D12_CPU_DESCRIPTOR_HANDLE>                            _listBackBufferRTV;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>                   _ownedRTVHeap; ///< 다른 창의 백버퍼 RTV 힙입니다(`createOwnedRTVHeap`). 메인 창은 비어 있다

        /// @brief 소유하지 않는 감시자입니다(setBarrierWatcher 참고).
        const IRHIDevice* _pBarrierWatcher;

        HWND _pHWnd;
        /// @brief 마지막 생성 · 크기 변경의 회전과 논리 크기입니다. 이미지 크기는 여기서만 나온다(`getImageExtent`).
        RHISurfaceRotation      _rotation;
        uint32                  _bufferCount;
        uint32 _backBufferIndex SW_GUARDED_BY( _renderThread ){ 0 };
        /// @brief SDR 일 때의 백버퍼 포맷입니다(요청값 = 실제값). 지금 포맷은 색 공간과 함께 정한다(`getFormat`).
        RHIFormat _sdrFormat;
        /// @brief 지금 화면에 내는 색 공간입니다. `setColorSpace` 만 바꾼다.
        RHIColorSpace _colorSpace;
        /// @brief 창이 놓인 모니터가 받는 출력입니다.
        DXGIDisplayOutputSupport _displayOutputSupport;
        /// @brief 마지막으로 알린 HDR10 마스터링 값입니다 — `ResizeBuffers` 뒤에 다시 알린다.
        RHIDisplayMetadata _displayMetadata;
        /// @brief 생성할 때 쓴 DXGI 플래그입니다. `ResizeBuffers` 가 같은 값을 다시 넘겨야 합니다.
        uint32 _swapChainFlags;
        /// @brief 티어링 허용으로 만들었는지입니다. Present 플래그와 짝입니다.
        uint8 _bAllowTearing : 1;
        /// @brief 개발 강제 HDR 출력입니다(`setForcedHDROutput`). 배포에서는 늘 꺼져 있다.
        uint8 _bForcedHDROutput : 1;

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
