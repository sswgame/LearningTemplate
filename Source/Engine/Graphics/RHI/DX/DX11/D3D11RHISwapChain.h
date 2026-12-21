/**
 * @file D3D11RHISwapChain.h
 * @brief 창 하나에 붙는 D3D11 백버퍼입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/DX/DXGISwapChain.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    /**
     * @class D3D11RHISwapChain
     * @brief 창 하나의 백버퍼입니다. 스왑체인을 넘겨받아 보관하고, RTV 를 다시 잡습니다. 크기 · 색 공간 · Present 는 `DXGISwapChain` 이 한다.
     * @details D3D11 은 메인 창의 스왑체인이 디바이스와 `D3D11CreateDeviceAndSwapChain` 한 호출에서 함께
     *          태어납니다. 그래서 메인 창은 `attach` 로 넘겨받아 소유하고, 다른 창(`IRHIDevice::createSwapChain`)은 `createLike` 가
     *          메인 창의 서술을 그대로 따라 만듭니다(포맷 · 버퍼 수 · 티어링 플래그가 같아야 같은 Present 경로를 쓴다).
     *          `resize` · `setColorSpace` 전에 RTV 를 놓고 컨텍스트 상태를 비워야 합니다.
     * @note 백버퍼 RTV 는 한 번 잡아 크기 · 색 공간이 바뀔 때까지 씁니다. 플립 모델은 런타임이 버퍼 0 의 핸들을 돌려 주므로
     *       뷰가 유효하고, Present 뒤에 컨텍스트에 다시 바인딩하면 됩니다(패스가 열릴 때마다 바인딩한다).
     *       출처: https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-flip-model ,
     *       https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model
     */
    class D3D11RHISwapChain final : public DXGISwapChain<IDXGISwapChain>
    {
    public:
        D3D11RHISwapChain()           = default;
        ~D3D11RHISwapChain() override = default;

        /**
         * @brief 디바이스와 함께 만들어진 스왑체인을 넘겨받습니다.
         * @param swapChainFlags 생성에 쓴 DXGI 플래그. `ResizeBuffers` 가 같은 값을 다시 넘겨야 합니다.
         * @return DXGI 창 연결(Alt+Enter)을 끄지 못하면 false 이고 넘겨받지 않습니다.
         */
        [[nodiscard]] bool attach( IDXGISwapChain* pSwapChain, HWND hWnd, RHILogicalExtent extent, uint32 swapChainFlags, RHIFormat sdrFormat );

        /** @brief @p source(메인 창)와 같은 서술로 @p hWnd 에 스왑체인을 만듭니다. 실패하면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool createLike( ID3D11Device* pDevice, const D3D11RHISwapChain& source, HWND hWnd, RHILogicalExtent extent );

        /** @brief 백버퍼 RTV 와 스왑체인을 모두 놓습니다. */
        void shutdown();

        /** @brief 백버퍼 RTV 가 없으면 잡습니다(있으면 그대로 둡니다). */
        void ensureBackBufferRTV( ID3D11Device* pDevice );

        /** @brief 백버퍼 RTV 를 놓습니다. */
        void releaseBackBufferRTV();

        /** @brief 현재 백버퍼의 RTV 를 반환합니다. 아직 잡지 않았으면 nullptr 입니다. */
        ID3D11RenderTargetView* getBackBufferRTV() const { return _backBufferRTV.Get(); }

        /** @brief 백버퍼 텍스처를 새로 얻습니다(복사 대상용). 실패하면 nullptr 입니다. */
        Microsoft::WRL::ComPtr<ID3D11Texture2D> getBackBufferTexture() const;

    private:
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> _backBufferRTV;

        HWND _pHWnd{ nullptr };
    };
} // namespace sw
#endif
