/**
 * @file SplashWindow.h
 * @brief 애플리케이션 · 에디터 초기화 중에 띄우는 가벼운 네이티브 스플래시 창입니다. 플랫폼 구현(Win32 · X11 · Wayland)의 기반이고, 기반 자체는 아무것도 띄우지 않는 창입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Asset/Image/DDSLoader.h"

namespace sw
{
    class AssetID;

    /**
     * @class SplashWindow
     * @brief 스플래시 창입니다. 플랫폼 구현이 상속하고, 기반 자체는 띄우지 못한 세션의 빈 창이다(갱신 · 닫기가 값만 바꾼다).
     * @details 언리얼 `FGenericPlatformSplash` 처럼 기반이 아무것도 하지 않는 기본 구현을 든다. 그래서 받는 쪽(App · `SplashSubsystem`)이 띄웠는지 묻지 않고 부른다.
     */
    class SW_API SplashWindow
    {
    public:
        SplashWindow();
        virtual ~SplashWindow();

        SplashWindow( const SplashWindow& )            = delete;
        SplashWindow& operator=( const SplashWindow& ) = delete;

        /**
         * @brief 이 플랫폼의 스플래시 창을 만들어 화면 가운데에 바로 띄웁니다. 띄울 수 없는 세션이면 이유를 한 번 알리고 빈 창(기반)을 돌려줍니다(nullptr 이 아니다).
         * @param imageID 배경 이미지(압축 없는 32bpp `.dds`)입니다. 읽지 못하면 이유를 남기고 빈 배경에 글과 진행 막대를 그립니다.
         * @param pTitle 위쪽 제목 텍스트(예: "SW Engine")
         * @param pInitialStatus 아래쪽 상태 텍스트(예: "Initializing Engine...")
         */
        [[nodiscard]] static unique_ptr<SplashWindow> open( const AssetID& imageID, const utf8* pTitle, const utf8* pInitialStatus, uint32 width = 480, uint32 height = 280 );

        /** @brief 창을 만들어 화면 가운데에 바로 띄웁니다. 이미지는 먼저 읽어 둔다(`open`). 기반은 띄우지 않고 false 입니다. */
        [[nodiscard]] virtual bool initialize( const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height );

        /** @brief 현재 진행 상황 텍스트와 진행률(0.0f ~ 1.0f)을 갱신하고 화면을 바로 다시 그립니다. 기반은 값만 바꾼다. */
        virtual void updateStatus( const utf8* pStatus, float32 progress );

        /** @brief 현재 진행률(0.0f ~ 1.0f)을 설정하고 화면을 바로 다시 그립니다. 기반은 값만 바꾼다. */
        virtual void setProgress( float32 progress );

        /** @brief 스플래시 창을 닫고 리소스를 해제합니다. */
        virtual void dismiss();

        /** @brief 스플래시 창이 지금 열려 있는지 반환합니다. */
        virtual bool isOpen() const { return _bOpen == SW_TRUE; }

        /** @brief 현재 상태 문자열을 반환합니다. */
        const string& getStatus() const { return _status; }

        /** @brief 현재 진행률(0.0f ~ 1.0f)을 반환합니다. */
        float32 getProgress() const { return _progress; }

        /** @brief 로드된 DDS 스플래시 이미지 데이터를 반환합니다. */
        const DDSImageData& getSplashImage() const { return _splashData; }

        /**
         * @brief BGRA 32bpp 이미지를 상자 평균으로 다른 크기에 옮겨 담습니다.
         *
         * @param pSource      원본 픽셀(BGRA, 위에서 아래로).
         * @param sourceWidth  원본 가로. 0 이면 아무것도 하지 않습니다.
         * @param sourceHeight 원본 세로.
         * @param pOutPixel    결과를 담을 곳. `destinationWidth * destinationHeight * 4` 바이트여야 합니다.
         * @param destinationWidth    결과 가로.
         * @param destinationHeight   결과 세로.
         *
         * @details 플랫폼마다 늘리는 방법이 다릅니다. Win32 는 `StretchDIBits`(HALFTONE)가 해 주지만
         *          X11 의 `XPutImage` 는 1:1 로만 찍습니다(줄이지 않으면 1376×768 원본이
         *          480×280 창에 좌상단만 그려집니다). 줄이는 배율이 크므로(약 2.9배) 최근접이
         *          아니라 상자 평균을 씁니다. 글자와 로고 가장자리가 부서지지 않게 하기 위해서입니다.
         *          늘릴 때는 원본 한 픽셀만 들어오므로 자연히 최근접이 됩니다.
         */
        static void scaleBgraImage( const uint8* pSource, uint32 sourceWidth, uint32 sourceHeight,
                                    uint8* pOutPixel, uint32 destinationWidth, uint32 destinationHeight );

        /** @brief 현재 플랫폼에 맞는 SplashWindow 인스턴스를 만들어 반환합니다. */
        static unique_ptr<SplashWindow> createPlatformSplash();

        /**
         * @brief 이 세션에서 스플래시 창을 띄울 수 있는지입니다(능력 질의). Windows 는 항상 true 이고, 리눅스는 메인 창과 같은 계층(`SW_WINDOW_BACKEND`)의 서버가 있어야 한다 —
         *        X11 은 `DISPLAY`, Wayland 는 `WAYLAND_DISPLAY`(와 `SW_ENABLE_WAYLAND` 로 지은 빌드). false 면 호출 쪽이 알리고 스플래시 없이 기동한다.
         */
        [[nodiscard]] static bool isPlatformSupported();

        /**
         * @brief 스플래시 이미지(textures/splash.dds)를 로드합니다. `initialize` 앞에 부른다(`open`). 부르지 않으면 이미지 없는 스플래시다.
         * @details 성공하면 픽셀은 항상 BGRA 32bpp 입니다. 플랫폼 구현이 채널 순서를 다시 묻지
         *          않아도 되도록 여기서 맞춰 줍니다(`normalizeSplashToBgra`).
         *          플랫폼 `initialize` 가 에셋을 읽지 않으므로 창 테스트가 에셋 없이 창만 본다(Win32SplashWindowTest).
         */
        [[nodiscard]] bool loadSplashImage( const AssetID& imageID );

    protected:
        // 플랫폼 구현이 함께 쓰는 색(0xRRGGBB). Win32 는 COLORREF 로, X11 · Wayland 는 그대로 픽셀 값으로 쓴다.
        static constexpr uint32 kBackgroundColor = 0x181C24; ///< 이미지가 없을 때의 바탕(리눅스)
        static constexpr uint32 kTextColor       = 0xBED7F5; ///< 상태 글
        static constexpr uint32 kBarTrackColor   = 0x14181E; ///< 진행 막대 바탕
        static constexpr uint32 kBarFillColor    = 0x4691FF; ///< 진행 막대 채움
        /** @brief `initialize` 가 스플래시 스레드의 창 준비를 기다리는 시한입니다. 창 시스템이 멎어도 기동은 이 뒤에 스플래시 없이 잇는다. */
        static constexpr Duration kStartupTimeout = Duration::fromSeconds( 10 );

        /**
         * @brief 로드한 스플래시 픽셀을 BGRA 순서로 맞춥니다. 이미 BGRA 면 아무것도 하지 않습니다.
         * @details Win32 의 `BI_RGB` 32bpp DIB 와 X11 의 리틀 엔디언 TrueColor 비주얼이 같은 순서
         *          (메모리에서 B,G,R,X)를 원하므로, 플랫폼마다 따로 뒤집을 이유가 없습니다.
         */
        void normalizeSplashToBgra();

        /**
         * @brief 스플래시 이미지를 창 크기(`_width` × `_height`)로 줄여 `_listScaledPixel` 에 담습니다. 이미지가 없으면 비웁니다.
         * @details X11 의 `XPutImage` 와 Wayland 의 공유 메모리 버퍼는 1:1 로만 찍습니다. 줄이지 않으면 1376×768 원본이 480×280 창에 좌상단만 그려집니다.
         *          `loadSplashImage` 와 창 크기를 정한 뒤 부릅니다.
         */
        void createScaledImage();

    protected:
        string                 _status;
        DDSImageData           _splashData;
        vector<uint8>          _listScaledPixel; /**< 창 크기로 줄인 BGRA 픽셀. 비어 있으면 그리지 않음. */
        float32                _progress;
        uint32                 _width;
        uint32                 _height;
        uint8                  _bOpen    : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
