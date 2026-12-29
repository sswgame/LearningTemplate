#include "pch.h"

#include "Engine/Platform/Window/SplashWindow.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Window/WindowPlatform.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 현재 플랫폼의 스플래시 백엔드를 만들어 반환합니다. 창이 없는 구성 · 이 세션에서 띄울 수 없는 세션이면 nullptr 입니다.
         * @details 리눅스는 메인 창과 같은 계층(`SW_WINDOW_BACKEND`)의 서버가 있어야 한다 — X11 은 `DISPLAY`, Wayland 는 `WAYLAND_DISPLAY`(와 `SW_ENABLE_WAYLAND` 로 지은 빌드).
         */
        unique_ptr<ISplashBackend> createPlatformSplash()
        {
            const WindowPlatform::Factory* const pFactory = WindowPlatform::find();
            return pFactory != nullptr ? pFactory->_pfnCreateSplash() : nullptr;
        }
    } // namespace

    SplashWindow::SplashWindow( unique_ptr<ISplashBackend> pBackend )
        : _status{}
        , _splashData{}
        , _pBackend{ std::move( pBackend ) }
        , _progress{ 0.0f }
        , _width{ kDefaultWidth }
        , _height{ kDefaultHeight }
        , _bOpen{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SplashWindow::~SplashWindow()
    {
        dismiss();
    }

    unique_ptr<SplashWindow> SplashWindow::open( const AssetID& imageID, const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height )
    {
        // 스플래시가 없는 세션은 폴백 없이 스플래시 없이 기동하는 것이 정상 경로이지만 조용히 지나가지 않고 한 번 알린다.
        unique_ptr<ISplashBackend> pBackend = createPlatformSplash();
        if ( pBackend == nullptr )
        {
            SW_LOG_INFO_ID( "SplashWindow.SplashWindowSessionCannot", "Splash window: this session cannot show one (Linux needs the display server of the chosen window backend - DISPLAY for x11, WAYLAND_DISPLAY for wayland) - starting without it" );
            return make_unique<SplashWindow>();
        }

        unique_ptr<SplashWindow> pSplash = make_unique<SplashWindow>( std::move( pBackend ) );
        if ( pSplash->loadSplashImage( imageID ) == false )
            SW_LOG_WARNING_ID( "SplashWindow.SplashWindowNoImage", "Splash window: the image '%#' could not be used - the status text and progress bar are drawn on the plain background", imageID.view() ); // 로드가 이유를 오류로 알렸다
        if ( pSplash->initialize( pTitle, pInitialStatus, width, height ) == false )
        {
            SW_LOG_INFO_ID( "SplashWindow.SplashWindowCouldNot", "Splash window: could not be opened (no display connection) - starting without it" );
            return make_unique<SplashWindow>();
        }
        return pSplash;
    }

    bool SplashWindow::initialize( const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height )
    {
        _status = StringUtil::isNullOrEmpty( pInitialStatus ) ? "Initializing..." : pInitialStatus;
        _width  = width;
        _height = height;
        if ( _pBackend == nullptr )
            return false;
        const bool bOpened = _pBackend->open( *this, pTitle );
        _bOpen             = bOpened ? SW_TRUE : SW_FALSE;
        return bOpened;
    }

    void SplashWindow::updateStatus( const utf8* pStatus, float32 progress )
    {
        if ( StringUtil::isNullOrEmpty( pStatus ) == false )
            _status = pStatus;
        if ( progress >= 0.0f )
            _progress = MathUtil::min( progress, 1.0f );
        if ( _bOpen == SW_TRUE )
            _pBackend->redraw( *this );
    }

    void SplashWindow::setProgress( float32 progress )
    {
        updateStatus( nullptr, progress );
    }

    void SplashWindow::dismiss()
    {
        if ( _pBackend != nullptr )
            _pBackend->close();
        _bOpen = SW_FALSE;
    }

    vector<uint8> SplashWindow::createScaledImage() const
    {
        vector<uint8> listScaledPixel;
        if ( _splashData.isValid() == false || _splashData.getPixels() == nullptr )
            return listScaledPixel;
        if ( _width == 0 || _height == 0 )
            return listScaledPixel;

        listScaledPixel.assign( static_cast<size_t>( _width ) * static_cast<size_t>( _height ) * 4u, 0 );
        scaleBgraImage( _splashData.getPixels(), _splashData._width, _splashData._height,
                        listScaledPixel.data(), _width, _height );
        return listScaledPixel;
    }

    void SplashWindow::scaleBgraImage( const uint8* pSource, uint32 sourceWidth, uint32 sourceHeight,
                                       uint8* pOutPixel, uint32 destinationWidth, uint32 destinationHeight )
    {
        if ( pSource == nullptr || pOutPixel == nullptr )
            return;
        const bool bEmptyImageSize = sourceWidth == 0 || sourceHeight == 0 || destinationWidth == 0 || destinationHeight == 0;
        if ( bEmptyImageSize )
            return;

        const size_t sourceStride = static_cast<size_t>( sourceWidth ) * 4u;

        for ( uint32 destinationY = 0; destinationY < destinationHeight; ++destinationY )
        {
            // 목적지 한 픽셀이 덮는 원본 구간 [y0, y1). 정수로만 나눠 배율을 따로 들지 않는다.
            const uint32 sourceY0 = ( destinationY * sourceHeight ) / destinationHeight;
            const uint32 sourceY1 = MathUtil::max( sourceY0 + 1u, ( ( destinationY + 1u ) * sourceHeight ) / destinationHeight );

            for ( uint32 destinationX = 0; destinationX < destinationWidth; ++destinationX )
            {
                const uint32 sourceX0 = ( destinationX * sourceWidth ) / destinationWidth;
                const uint32 sourceX1 = MathUtil::max( sourceX0 + 1u, ( ( destinationX + 1u ) * sourceWidth ) / destinationWidth );

                uint32 sumB        = 0;
                uint32 sumG        = 0;
                uint32 sumR        = 0;
                uint32 sumA        = 0;
                uint32 sampleCount = 0;

                for ( uint32 sourceY = sourceY0; sourceY < sourceY1 && sourceY < sourceHeight; ++sourceY )
                {
                    const uint8* pRow = pSource + ( static_cast<size_t>( sourceY ) * sourceStride );
                    for ( uint32 sourceX = sourceX0; sourceX < sourceX1 && sourceX < sourceWidth; ++sourceX )
                    {
                        const uint8* pPixel = pRow + ( static_cast<size_t>( sourceX ) * 4u );
                        sumB += pPixel[0];
                        sumG += pPixel[1];
                        sumR += pPixel[2];
                        sumA += pPixel[3];
                        ++sampleCount;
                    }
                }

                if ( sampleCount == 0 )
                    continue;

                uint8* pDestination = pOutPixel + ( ( static_cast<size_t>( destinationY ) * destinationWidth + destinationX ) * 4u );
                pDestination[0]     = static_cast<uint8>( sumB / sampleCount );
                pDestination[1]     = static_cast<uint8>( sumG / sampleCount );
                pDestination[2]     = static_cast<uint8>( sumR / sampleCount );
                pDestination[3]     = static_cast<uint8>( sumA / sampleCount );
            }
        }
    }

    bool SplashWindow::loadSplashImage( const AssetID& imageID )
    {
        if ( DDSLoader::loadFromAsset( imageID, _splashData ) == false || _splashData.isValid() == false )
            return false; // 이유는 로더가 오류로 남겼다

        // 스플래시를 그리는 두 경로는 압축 없는 32bpp 를 전제한다. Win32 는 StretchDIBits 에
        // biBitCount=32 로, X11 은 XCreateImage 에 depth 32 로 넘기고, 그 전에 아래
        // `normalizeSplashToBgra` 가 폭×높이 개의 픽셀을 4바이트씩 제자리에서 뒤집는다. 압축 텍스처가
        // 들어오면(BC1 은 같은 크기의 1/8 이다) 그 뒤집기 루프가 버퍼 밖을 쓴다. 지금 들어 있는
        // splash.dds 는 B8G8R8A8 이라 맞지만, 아트를 교체하면서 압축으로 저장하는 것은 흔한 일이다.
        const size_t requiredBytes = static_cast<size_t>( _splashData._width ) * static_cast<size_t>( _splashData._height ) * 4u;
        if ( _splashData._bCompressed != SW_FALSE || _splashData._bytes.size() < requiredBytes )
        {
            SW_LOG_ERROR_ID( "SplashWindow.SplashImageMustUncompressed",
                             "Splash image must be uncompressed 32bpp — got %#x%#, %# bytes (need %#), compressed=%#. Skipping splash.",
                             _splashData._width, _splashData._height, _splashData._bytes.size(), requiredBytes,
                             static_cast<uint32>( _splashData._bCompressed ) );
            _splashData = DDSImageData{};
            return false;
        }

        normalizeSplashToBgra();
        return true;
    }

    void SplashWindow::normalizeSplashToBgra()
    {
        // 채널 순서를 여기서 한 번에 맞춘다(모든 플랫폼). 플랫폼 창 안에서 뒤집으면 아트를 `R8G8B8A8` 로 다시 내보낼 때
        // 그 플랫폼만 맞고 나머지는 빨강과 파랑이 뒤바뀐다(지금 `splash.dds` 는 `B8G8R8A8` 이라 뒤집기가 건너뛰어진다).
        //
        // 그리는 두 경로가 모두 BGRA 를 원한다. Win32 의 `BI_RGB` 32bpp DIB 는 메모리에서 B,G,R,X
        // 순서이고, X11 의 리틀 엔디언 TrueColor 비주얼(0x00RRGGBB)도 같은 순서다.
        if ( _splashData._bIsBgra != SW_FALSE || _splashData.getPixels() == nullptr )
            return;

        // 픽셀 수와 바이트 오프셋을 size_t 로 센다. int 로 곱하면 큰 이미지에서 넘치고,
        // 그 값이 포인터 오프셋으로 쓰이므로 버퍼 밖을 가리킨다.
        const size_t totalPixels = static_cast<size_t>( _splashData._width ) * static_cast<size_t>( _splashData._height );
        for ( size_t pixelIndex = 0; pixelIndex < totalPixels; ++pixelIndex )
        {
            uint8* pPixel = _splashData.getPixels() + ( pixelIndex * 4 );
            std::swap( pPixel[0], pPixel[2] );
        }
        _splashData._bIsBgra = SW_TRUE;
    }
} // namespace sw
