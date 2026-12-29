/**
 * @file DXGISwapChain.h
 * @brief DX11 · DX12 스왑체인의 DXGI 공용부입니다. 크기 · 색 공간 · HDR10 마스터링 값 바꾸기, 모니터가 받는 색 공간 묻기, Present 를 한 벌로 둔다.
 * @details 묻기는 창이 놓인 출력(`IDXGISwapChain::GetContainingOutput`)의 `IDXGIOutput6::GetDesc1` 이다. 그 색 공간이 `G2084_NONE_P2020` 이면 OS 의 HDR 이 켜진 모니터다 —
 *          그때만 HDR10 · scRGB 를 받는다(`CheckColorSpaceSupport` 가 PRESENT 를 함께 답해야 한다). Microsoft D3D12HDR 예제 · 언리얼 `FD3D12Viewport::CheckHDRSupport` 와 같은 순서다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/DX/D3DInfoQueueUtil.h"
#include "Engine/Rendering/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"

#include "Foundation/Reflection/EnumNameCache.h"

#if defined( SW_PLATFORM_WINDOWS )

    #include <dxgi1_6.h>

namespace sw
{
    inline constexpr auto kArrDXGIColorSpace = EnumArray<RHIColorSpace, DXGI_COLOR_SPACE_TYPE>::makeKeyed( {
        {     RHIColorSpace::SRGBNonLinear,    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709},
        {       RHIColorSpace::HDR10ST2084, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020},
        {RHIColorSpace::ExtendedSRGBLinear,    DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709},
    } );

    /** @brief 모니터가 받는 출력(`RHICapabilities::_displayOutputSupport` 비트)과 알린 최대 휘도(nits, 모르면 0)입니다. */
    struct DXGIDisplayOutputSupport
    {

        /**
         * @brief @p pSwapChain 이 놓인 모니터가 받는 출력을 묻습니다. 묻지 못하면(출력 없음 · DXGI 1.6 없음 · WARP) SDR 만입니다 — 능력 표가 정한 길이지 실패가 아니다.
         * @details 스왑체인을 만들거나 크기 · 색 공간을 바꿀 때, 창이 다른 모니터로 옮겨졌을 때(`IRHIDevice::refreshDisplayOutputSupport`) 묻는다.
         */
        static DXGIDisplayOutputSupport query( IDXGISwapChain* pSwapChain )
        {
            DXGIDisplayOutputSupport                support{};
            Microsoft::WRL::ComPtr<IDXGIOutput>     output;
            Microsoft::WRL::ComPtr<IDXGIOutput6>    output6;
            Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain3;
            DXGI_OUTPUT_DESC1                       outputDesc{};
            const bool                              bQueried = pSwapChain != nullptr && SUCCEEDED( pSwapChain->GetContainingOutput( output.GetAddressOf() ) ) &&
                                                               SUCCEEDED( output.As( &output6 ) ) && SUCCEEDED( output6->GetDesc1( &outputDesc ) ) &&
                                                               SUCCEEDED( pSwapChain->QueryInterface( IID_PPV_ARGS( swapChain3.GetAddressOf() ) ) );
            if ( bQueried == false )
                return support;
            support._maxLuminanceNits = outputDesc.MaxLuminance;
            // OS 의 HDR 이 꺼진 모니터(출력 색 공간이 G22)는 HDR 스왑체인을 받아도 SDR 로 눌러 보인다 — 받지 않는 것으로 친다.
            if ( outputDesc.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 )
                return support;
            for ( const RHIColorSpace colorSpace : { RHIColorSpace::HDR10ST2084, RHIColorSpace::ExtendedSRGBLinear } )
            {
                UINT flags{ 0 };
                if ( SUCCEEDED( swapChain3->CheckColorSpaceSupport( toDXGIColorSpace( colorSpace ), &flags ) ) && ( flags & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT ) != 0 )
                    support._mask = static_cast<uint8>( support._mask | RHICapabilities::makeColorSpaceBit( colorSpace ) );
            }
            return support;
        }

        uint8   _mask{ RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) };
        float32 _maxLuminanceNits{ 0.0f };

        /** @brief 개발 강제 HDR 출력(@p bForced, `RenderDiagnosticsPolicy::_bForcedHDROutput`)이면 모니터가 받지 않아도 HDR10 · scRGB 를 받는 것으로 친 값입니다. */
        [[nodiscard]] DXGIDisplayOutputSupport withForcedHDR( bool bForced ) const
        {
            DXGIDisplayOutputSupport support = *this;
            if ( bForced )
                support._mask = static_cast<uint8>( _mask | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) | RHICapabilities::makeColorSpaceBit( RHIColorSpace::ExtendedSRGBLinear ) );
            return support;
        }

        /** @brief 색 공간의 DXGI 값입니다. */
        static constexpr DXGI_COLOR_SPACE_TYPE toDXGIColorSpace( RHIColorSpace colorSpace )
        {
            return kArrDXGIColorSpace[colorSpace];
        }

        /**
         * @brief @p pSwapChain(이미 그 색 공간의 포맷으로 `ResizeBuffers` 했다)에 색 공간을 알리고, HDR10 이면 마스터링 값을, 아니면 메타데이터 없음을 알립니다. 실패하면 오류 로그와 false 입니다.
         * @details 원색은 BT.2020 · 흰점 D65 이고 단위는 DXGI 규약이다(색도 × 50000, 마스터링 휘도 × 10000) — D3D12HDR 예제와 같다.
         *          @p bForced(개발 강제 HDR 출력)면 SDR 모니터가 거절한 알리기도 정보 로그만 남기고 true 다. 버퍼 포맷과 인코딩은 그대로 두고, 판정은 백버퍼 사진으로 한다.
         */
        [[nodiscard]] static bool applyDXGIColorSpace( IDXGISwapChain* pSwapChain, RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata, bool bForced )
        {
            Microsoft::WRL::ComPtr<IDXGISwapChain4> swapChain4;
            if ( pSwapChain == nullptr || FAILED( pSwapChain->QueryInterface( IID_PPV_ARGS( swapChain4.GetAddressOf() ) ) ) )
            {
                SW_LOG_ERROR_ID( "DXGI.SwapChain4Missing", "IDXGISwapChain4 is not available - the color space cannot be set (DXGI 1.5+ is needed for HDR output)" );
                return false;
            }
            const HRESULT colorSpaceHr = swapChain4->SetColorSpace1( toDXGIColorSpace( colorSpace ) );
            if ( FAILED( colorSpaceHr ) && bForced )
            {
                SW_LOG_INFO_ID( "DXGI.ForcedHDRColorSpaceRejected", "IDXGISwapChain3::SetColorSpace1 for %# was rejected (HRESULT 0x%#) - the forced HDR output keeps encoding into the HDR back buffer",
                                EnumNameCache::getEnumName( colorSpace ), static_cast<uint32>( colorSpaceHr ) );
                return true;
            }
            if ( FAILED( colorSpaceHr ) )
            {
                SW_LOG_ERROR_ID( "DXGI.SetColorSpaceFailed", "IDXGISwapChain3::SetColorSpace1 failed (HRESULT 0x%#)", static_cast<uint32>( colorSpaceHr ) );
                return false;
            }
            // 메타데이터가 실패하면 색 공간을 SDR(G22)로 되돌린다 — 알린 색 공간과 메타데이터가 어긋난 채(G2084 + 메타데이터 없음) 남지 않게. 부르는 쪽이 포맷 · 옛 색 공간을 되돌린다.
            HRESULT metadataHr = S_OK;
            if ( colorSpace != RHIColorSpace::HDR10ST2084 )
            {
                metadataHr = swapChain4->SetHDRMetaData( DXGI_HDR_METADATA_TYPE_NONE, 0, nullptr );
            }
            else
            {
                constexpr float32       kPrimaryScale   = 50000.0f;
                constexpr float32       kLuminanceScale = 10000.0f;
                DXGI_HDR_METADATA_HDR10 hdr10{};
                hdr10.RedPrimary[0]             = static_cast<UINT16>( RHIDisplayMetadata::kRedPrimaryX * kPrimaryScale );
                hdr10.RedPrimary[1]             = static_cast<UINT16>( RHIDisplayMetadata::kRedPrimaryY * kPrimaryScale );
                hdr10.GreenPrimary[0]           = static_cast<UINT16>( RHIDisplayMetadata::kGreenPrimaryX * kPrimaryScale );
                hdr10.GreenPrimary[1]           = static_cast<UINT16>( RHIDisplayMetadata::kGreenPrimaryY * kPrimaryScale );
                hdr10.BluePrimary[0]            = static_cast<UINT16>( RHIDisplayMetadata::kBluePrimaryX * kPrimaryScale );
                hdr10.BluePrimary[1]            = static_cast<UINT16>( RHIDisplayMetadata::kBluePrimaryY * kPrimaryScale );
                hdr10.WhitePoint[0]             = static_cast<UINT16>( RHIDisplayMetadata::kWhitePointX * kPrimaryScale );
                hdr10.WhitePoint[1]             = static_cast<UINT16>( RHIDisplayMetadata::kWhitePointY * kPrimaryScale );
                hdr10.MaxMasteringLuminance     = static_cast<UINT>( metadata._maxLuminanceNits * kLuminanceScale );
                hdr10.MinMasteringLuminance     = static_cast<UINT>( metadata._minLuminanceNits * kLuminanceScale );
                hdr10.MaxContentLightLevel      = static_cast<UINT16>( metadata._maxLuminanceNits );
                hdr10.MaxFrameAverageLightLevel = static_cast<UINT16>( metadata._maxFrameAverageNits );
                metadataHr                      = swapChain4->SetHDRMetaData( DXGI_HDR_METADATA_TYPE_HDR10, sizeof( hdr10 ), &hdr10 );
            }
            if ( FAILED( metadataHr ) && bForced )
            {
                SW_LOG_INFO_ID( "DXGI.ForcedHDRMetaDataRejected", "IDXGISwapChain4::SetHDRMetaData for %# was rejected (HRESULT 0x%#) - the forced HDR output keeps the color space",
                                EnumNameCache::getEnumName( colorSpace ), static_cast<uint32>( metadataHr ) );
                return true;
            }
            if ( FAILED( metadataHr ) )
            {
                SW_LOG_ERROR_ID( "DXGI.SetHDRMetaDataFailed", "IDXGISwapChain4::SetHDRMetaData for %# failed (HRESULT 0x%#) - the color space goes back to SDR", EnumNameCache::getEnumName( colorSpace ),
                                 static_cast<uint32>( metadataHr ) );
                (void)swapChain4->SetColorSpace1( toDXGIColorSpace( RHIColorSpace::SRGBNonLinear ) );
                return false;
            }
            return true;
        }
    };

    /**
     * @class DXGISwapChain
     * @brief DX11 · DX12 스왑체인이 함께 쓰는 DXGI 부분입니다. 네이티브 스왑체인 · 회전 · 색 공간 · 마스터링 값 · 모니터 출력 능력을 들고, 크기 · 색 공간 바꾸기와 Present 를 한다.
     * @details 백엔드 클래스는 백버퍼 뷰(DX11 RTV, DX12 리소스 · 상태)와 만들기만 더한다. 언리얼 `FD3D11Viewport` · `FD3D12Viewport` 가 따로 들고 있는 같은 칸을 여기 한 벌로 둔다.
     *          @p TNative 는 DX11 이 `IDXGISwapChain`(장치와 함께 태어난다), DX12 가 `IDXGISwapChain3`(`GetCurrentBackBufferIndex`)이다.
     *          `ResizeBuffers` 의 버퍼 수는 늘 0 이다. 0 은 지금 버퍼 수를 그대로 둔다
     *          (https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-resizebuffers — "Set this number to zero to preserve the existing number of buffers").
     */
    template <typename TNative>
    class DXGISwapChain : public IRHISwapChain
    {
    public:
        DXGISwapChain( const DXGISwapChain& )            = delete;
        DXGISwapChain& operator=( const DXGISwapChain& ) = delete;

        /**
         * @brief 백버퍼를 @p rotation 의 이미지 크기(실제 크기)로 바꿉니다. 돌리지 않는 창은 Identity 를 넘긴다.
         * @warning 부르기 전에 백버퍼 참조(DX11 RTV · 컨텍스트 바인딩, DX12 리소스)를 모두 놓아야 한다. 하나라도 남으면 `ResizeBuffers` 가 실패한다.
         * @return 실패하면 false 이고 크기는 그대로다(기록한 크기가 실제 버퍼와 짝이다).
         */
        bool resize( const RHISurfaceRotation& rotation )
        {
            if ( _swapChain == nullptr )
                return false;
            // 플래그는 생성 때와 같아야 한다. 티어링 스왑체인을 0 으로 리사이즈하면 그 뒤의 Present( 0, ALLOW_TEARING ) 이 INVALID_CALL 이 된다.
            const HRESULT resizeHr = resizeBuffers( rotation.getPhysicalExtent(), DXGI_FORMAT_UNKNOWN );
            if ( FAILED( resizeHr ) )
            {
                SW_LOG_ERROR_ID( "DXGI.ResizeBuffersFailedHrX", "ResizeBuffers failed hr=0x%#", static_cast<uint32>( resizeHr ) );
                return false;
            }
            _rotation = rotation;
            refreshDisplayOutputSupport();                                    // 창을 다른 모니터로 끌어 크기가 바뀌었을 수 있다
            _colorSpace = reapplyColorSpace( _colorSpace, _displayMetadata ); // ResizeBuffers 가 HDR 메타데이터를 잃을 수 있다
            return true;
        }

        /**
         * @brief 색 공간을 바꿉니다. 그 색 공간의 포맷(`RHISwapChainDesc::getFormatFor`)으로 `ResizeBuffers` 한 뒤 `SetColorSpace1` · `SetHDRMetaData` 를 알린다.
         * @details 버퍼 수 · 크기 · 플래그는 그대로 두고 포맷만 바꿔 다시 만든다(언리얼 `FD3D12Viewport::Resize` 의 픽셀 포맷 바꿈과 같은 길).
         *          실패하면 옛 포맷 · 색 공간(못 하면 SDR)으로 되돌린 값이 남는다. 버퍼 포맷과 기록한 색 공간이 늘 짝이다.
         * @warning `resize` 와 같이 백버퍼 참조를 모두 놓은 뒤 부른다.
         */
        [[nodiscard]] bool setColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata )
        {
            if ( _swapChain == nullptr )
                return false;
            const RHIColorSpace result   = changeColorSpace( _colorSpace, _displayMetadata, colorSpace, metadata );
            const bool          bChanged = result == colorSpace;
            if ( bChanged )
                _displayMetadata = metadata;
            _colorSpace = result;
            refreshDisplayOutputSupport();
            return bChanged;
        }

        /** @brief 색 공간은 그대로 두고 HDR10 마스터링 값만 다시 알립니다(버퍼를 놓지 않아도 된다). HDR10 이 아니면 값만 기억합니다. 실패하면 옛 값을 다시 알리고 false 입니다. */
        [[nodiscard]] bool setDisplayMetadata( const RHIDisplayMetadata& metadata )
        {
            if ( _colorSpace != RHIColorSpace::HDR10ST2084 )
            {
                _displayMetadata = metadata;
                return true;
            }
            if ( DXGIDisplayOutputSupport::applyDXGIColorSpace( _swapChain.Get(), _colorSpace, metadata, isForcedHDROutput() ) )
            {
                _displayMetadata = metadata;
                return true;
            }
            (void)DXGIDisplayOutputSupport::applyDXGIColorSpace( _swapChain.Get(), _colorSpace, _displayMetadata, isForcedHDROutput() ); // 실패는 색 공간을 SDR 로 내렸다. 버퍼는 HDR10 이라 옛 값으로 다시 알린다
            return false;
        }

        /**
         * @brief 화면에 표시합니다. 네이티브 스왑체인이 없으면 S_OK 로 아무것도 하지 않습니다.
         * @details VSync 를 끈 경우 티어링 플래그를 함께 넘깁니다. 스왑체인 생성 플래그와 짝이어야 합니다(DXGITearingUtil.h). 짝이 맞지 않으면 DXGI 가 INVALID_CALL 을 반환합니다.
         */
        HRESULT present( bool bVsync )
        {
            if ( _swapChain == nullptr )
                return S_OK;
            const bool bAllowTearing = ( _swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING ) != 0;
            const UINT presentFlags  = ( bVsync == false && bAllowTearing ) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
            return _swapChain->Present( bVsync ? 1 : 0, presentFlags );
        }

        /** @brief 네이티브 스왑체인이 있는지 확인합니다(창 없는 오프스크린 디바이스면 false). */
        bool isValid() const { return _swapChain != nullptr; }
        /** @brief 백버퍼 포맷입니다. 색 공간에서 정한다(`RHISwapChainDesc::getFormatFor`). DXGI 는 요청 포맷을 그대로 만듭니다(Vulkan 처럼 협상하지 않습니다). */
        RHIFormat getFormat() const { return RHISwapChainDesc::getFormatFor( _colorSpace, _sdrFormat ); }
        /** @brief SDR 일 때의 백버퍼 포맷입니다(다른 창은 늘 이 포맷의 SDR 로 만든다). */
        RHIFormat getSDRFormat() const { return _sdrFormat; }
        /** @brief 지금 화면에 내는 색 공간입니다. */
        RHIColorSpace getColorSpace() const { return _colorSpace; }
        /** @brief 창이 놓인 모니터가 받는 출력입니다(붙일 때 · 크기 · 색 공간을 바꿀 때 묻는다). 개발 강제 HDR 출력이면 HDR 도 받는다. */
        DXGIDisplayOutputSupport getDisplayOutputSupport() const { return _displayOutputSupport.withForcedHDR( isForcedHDROutput() ); }
        /** @brief 창이 놓인 모니터가 받는 출력을 다시 묻습니다(창이 다른 모니터로 옮겨졌을 때). */
        void refreshDisplayOutputSupport() { _displayOutputSupport = DXGIDisplayOutputSupport::query( _swapChain.Get() ); }

    protected:
        DXGISwapChain() = default; // 생성만 막는다 — 소멸자는 `IRHISwapChain` 의 public 가상 소멸자를 그대로 잇는다

        /** @brief 만들기 전의 서술을 적습니다. 만들 때는 돌리지 않는다(강제 회전은 뒤의 `resize` 가 받는다). 네이티브 스왑체인이 없어도 크기 · 포맷은 남는다. */
        void describe( RHILogicalExtent extent, RHIFormat sdrFormat, RHIColorSpace colorSpace )
        {
            _rotation   = RHISurfaceRotation{ RHISurfaceTransform::Identity, extent };
            _sdrFormat  = sdrFormat;
            _colorSpace = colorSpace;
        }
        /** @brief 만든 네이티브 스왑체인을 붙이고 모니터 출력 능력을 묻습니다. @p swapChainFlags 는 생성에 쓴 DXGI 플래그다(`ResizeBuffers` 가 같은 값을 다시 넘긴다). */
        void attachNative( TNative* pSwapChain, uint32 swapChainFlags )
        {
            _swapChain      = pSwapChain;
            _swapChainFlags = swapChainFlags;
            refreshDisplayOutputSupport();
        }
        /** @brief 네이티브 스왑체인을 놓고 크기를 비웁니다. */
        void releaseNative()
        {
            _swapChain.Reset();
            _rotation = RHISurfaceRotation{};
        }
        TNative* getNative() const { return _swapChain.Get(); }
        /** @brief 개발 강제 HDR 출력(`RenderDiagnosticsPolicy::_bForcedHDROutput`)이면 true 입니다. 정책을 그때그때 읽어 다시 만든 장치도 따로 넘겨받을 값이 없다. 배포는 늘 false 다. */
        static bool isForcedHDROutput() { return RenderDiagnostics::get()._bForcedHDROutput != SW_FALSE; }

    private:
        /** @brief 버퍼 수 · 플래그는 그대로 두고 크기 @p image · 포맷 @p format 으로 버퍼를 다시 만듭니다. */
        HRESULT resizeBuffers( RHIPhysicalExtent image, DXGI_FORMAT format ) const { return _swapChain->ResizeBuffers( 0, image._width, image._height, format, _swapChainFlags ); }

        /**
         * @brief 버퍼를 놓은 스왑체인(`ResizeBuffers` 뒤)에 색 공간 @p colorSpace 와 마스터링 값 @p metadata 를 다시 알리고 지금 색 공간을 돌려줍니다.
         * @details `ResizeBuffers` 가 HDR 메타데이터를 잃을 수 있어 크기 바꿈마다 다시 알린다. 알리지 못하면 SDR 포맷으로 다시 만들고 SDR 이다. 포맷과 알린 색 공간이 어긋난 채 남지 않는다.
         */
        [[nodiscard]] RHIColorSpace reapplyColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata ) const
        {
            if ( colorSpace == RHIColorSpace::SRGBNonLinear || DXGIDisplayOutputSupport::applyDXGIColorSpace( _swapChain.Get(), colorSpace, metadata, isForcedHDROutput() ) )
                return colorSpace;
            (void)D3DInfoQueueUtil::isHrSuccess( resizeBuffers( getImageExtent(), DXGIFormatRow::toNative( _sdrFormat ) ), "ResizeBuffers (fall back to SDR)" );
            return RHIColorSpace::SRGBNonLinear;
        }

        /**
         * @brief 버퍼를 놓은 스왑체인의 색 공간을 @p from 에서 @p to 로 바꿉니다. 그 색 공간의 포맷으로 `ResizeBuffers` 한 뒤 알린다. 지금 색 공간을 돌려줍니다(성공이면 @p to).
         * @details 알리지 못하면 옛 포맷 · 옛 색 공간(@p fromMetadata)으로 되돌리고, 그것도 못 하면 SDR 이다. `ResizeBuffers` 가 실패하면 버퍼가 그대로라 @p from 이다.
         */
        [[nodiscard]] RHIColorSpace changeColorSpace( RHIColorSpace from, const RHIDisplayMetadata& fromMetadata, RHIColorSpace to, const RHIDisplayMetadata& toMetadata ) const
        {
            const RHIFormat format   = RHISwapChainDesc::getFormatFor( to, _sdrFormat );
            const HRESULT   resizeHr = resizeBuffers( getImageExtent(), DXGIFormatRow::toNative( format ) );
            if ( FAILED( resizeHr ) )
            {
                SW_LOG_ERROR_ID( "DXGI.ColorSpaceResizeBuffersFailed", "ResizeBuffers to %# failed (HRESULT 0x%#)", EnumNameCache::getEnumName( format ), static_cast<uint32>( resizeHr ) );
                return from;
            }
            if ( DXGIDisplayOutputSupport::applyDXGIColorSpace( _swapChain.Get(), to, toMetadata, isForcedHDROutput() ) )
                return to;
            (void)D3DInfoQueueUtil::isHrSuccess( resizeBuffers( getImageExtent(), DXGIFormatRow::toNative( RHISwapChainDesc::getFormatFor( from, _sdrFormat ) ) ), "ResizeBuffers (color space revert)" );
            return reapplyColorSpace( from, fromMetadata );
        }

    private:
        Microsoft::WRL::ComPtr<TNative> _swapChain;
        /// @brief 생성할 때 쓴 DXGI 플래그입니다. `ResizeBuffers` 가 같은 값을 다시 넘겨야 하고, 티어링 플래그는 Present 플래그와 짝이다.
        uint32 _swapChainFlags{ 0 };
        /// @brief SDR 일 때의 백버퍼 포맷입니다(요청값 = 실제값). 지금 포맷은 색 공간과 함께 정한다(`getFormat`).
        RHIFormat _sdrFormat{ constant::render::kBackBufferFormat };
        /// @brief 지금 화면에 내는 색 공간입니다. `describe` · `setColorSpace` · 실패한 다시 알리기만 바꾼다.
        RHIColorSpace _colorSpace{ RHIColorSpace::SRGBNonLinear };
        /// @brief 창이 놓인 모니터가 받는 출력입니다.
        DXGIDisplayOutputSupport _displayOutputSupport{};
        /// @brief 마지막으로 알린 HDR10 마스터링 값입니다. `ResizeBuffers` 뒤에 다시 알린다.
        RHIDisplayMetadata _displayMetadata{};
    };
} // namespace sw
#endif
