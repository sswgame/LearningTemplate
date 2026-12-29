#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/DX/DX11/D3D11RHISwapChain.h"

#include "Engine/Rendering/Graphics/RHI/DX/D3DInfoQueueUtil.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGITearingUtil.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    bool D3D11RHISwapChain::attach( IDXGISwapChain* pSwapChain, HWND hWnd, RHILogicalExtent extent, uint32 swapChainFlags, RHIFormat sdrFormat )
    {
        // 모든 DX11 스왑체인이 여기를 지나므로 창 연결 끄기도 여기 하나다(DXGITearingUtil.h — Alt+Enter 배타 전체 화면 R-1).
        if ( DXGITearingUtil::disableDXGIWindowChanges( pSwapChain, hWnd ) == false )
            return false;                                            // 이유는 안에서 남겼다
        describe( extent, sdrFormat, RHIColorSpace::SRGBNonLinear ); // 넘겨받는 스왑체인은 늘 SDR 로 만든다(주 창 · 다른 창). HDR 은 `setColorSpace` 가 켠다
        attachNative( pSwapChain, swapChainFlags );
        return true;
    }

    bool D3D11RHISwapChain::createLike( ID3D11Device* pDevice, const D3D11RHISwapChain& source, HWND hWnd, RHILogicalExtent extent )
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        const bool           bNoSource = pDevice == nullptr || source.isValid() == false;
        if ( bNoSource || D3DInfoQueueUtil::isHrSuccess( source.getNative()->GetDesc( &desc ), "IDXGISwapChain::GetDesc" ) == false )
            return false;
        desc.OutputWindow      = hWnd;
        desc.BufferDesc.Width  = extent._width; // 다른 창은 돌리지 않아 이미지 크기가 논리 크기다
        desc.BufferDesc.Height = extent._height;
        desc.BufferDesc.Format = DXGIFormatRow::toNative( source.getSDRFormat() ); // 주 창이 HDR 이어도 다른 창(에디터 도구 창)은 SDR 이다 — 그 창의 UI PSO 는 SDR 포맷 하나다

        // 디바이스를 만든 팩터리에 만든다 — 다른 팩터리의 스왑체인은 이 디바이스와 짝이 아니다.
        Microsoft::WRL::ComPtr<IDXGIDevice>    dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter>   adapter;
        Microsoft::WRL::ComPtr<IDXGIFactory>   factory;
        Microsoft::WRL::ComPtr<IDXGISwapChain> created;
        const bool                             bCreated = D3DInfoQueueUtil::isHrSuccess( pDevice->QueryInterface( IID_PPV_ARGS( dxgiDevice.GetAddressOf() ) ), "QueryInterface(IDXGIDevice)" ) &&
                                                          D3DInfoQueueUtil::isHrSuccess( dxgiDevice->GetAdapter( adapter.GetAddressOf() ), "IDXGIDevice::GetAdapter" ) &&
                                                          D3DInfoQueueUtil::isHrSuccess( adapter->GetParent( IID_PPV_ARGS( factory.GetAddressOf() ) ), "IDXGIAdapter::GetParent" ) &&
                                                          D3DInfoQueueUtil::isHrSuccess( factory->CreateSwapChain( pDevice, &desc, created.GetAddressOf() ), "IDXGIFactory::CreateSwapChain" );
        if ( bCreated == false )
            return false;
        return attach( created.Get(), hWnd, extent, desc.Flags, source.getSDRFormat() );
    }

    void D3D11RHISwapChain::shutdown()
    {
        releaseBackBufferRTV();
        releaseNative();
    }

    void D3D11RHISwapChain::ensureBackBufferRTV( ID3D11Device* pDevice )
    {
        if ( _backBufferRTV != nullptr )
            return; // 잡아 둔 뷰를 쓴다. 크기 · 색 공간 변경은 먼저 `releaseBackBufferRTV` 로 놓는다
        if ( isValid() == false || pDevice == nullptr )
            return;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer = getBackBufferTexture();
        if ( backBuffer == nullptr )
            return;

        // 뷰를 못 만들면 _backBufferRTV 가 비어 있고 백버퍼 패스가 대상 없이 열린다 — 오류로 남긴다(장치 분실이면 다음 Present 가 분실로 처리한다).
        if ( D3DInfoQueueUtil::isHrSuccess( pDevice->CreateRenderTargetView( backBuffer.Get(), nullptr, _backBufferRTV.GetAddressOf() ), "CreateRenderTargetView (back buffer)" ) == false )
            _backBufferRTV.Reset();
    }

    void D3D11RHISwapChain::releaseBackBufferRTV()
    {
        _backBufferRTV.Reset();
    }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> D3D11RHISwapChain::getBackBufferTexture() const
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        if ( isValid() == false )
            return backBuffer;

        const HRESULT hr = getNative()->GetBuffer( 0, IID_PPV_ARGS( backBuffer.GetAddressOf() ) );
        if ( FAILED( hr ) )
        {
            SW_LOG_ERROR_ID( "D3D11.GetBufferFailedHrX", "GetBuffer failed hr=0x%#", static_cast<uint32>( hr ) );
            backBuffer.Reset();
        }
        return backBuffer;
    }
} // namespace sw
#endif
