/**
 * @file FrameCapture.h
 * @brief 렌더러가 그린 이미지를 CPU 로 읽어 내는 함수 모음입니다. Present 결과 캡처 텍스처, 트랜지언트 첨부, 임의 2D 텍스처를 읽고 파일로 씁니다.
 * @details 테스트의 픽셀 비교, `-gv_screenshot` 덤프, 실행 중 스크린샷(`RenderThread::requestScreenshot`)이 씁니다. 언리얼이 스크린샷과 프레임 그랩
 *          (`FScreenshotRequest`, `FFrameGrabber`)을 장면 렌더러 밖에 두는 것과 같은 구조입니다.
 *          읽기는 프레임 경로가 아닙니다. 모두 GPU 를 기다리므로(`readbackTexture2DAndWait`) 프레임 안에서 부르면 파이프라인이 멈춥니다.
 *          창 캡처는 백엔드마다 되고 안 되고가 갈려서, 네 백엔드를 같은 기준으로 비교하려면 이쪽을 씁니다(Graphics/README "백엔드 시각 검증").
 *
 *          Present 캡처: 백버퍼는 핸들이 없어 읽을 수 없고 트랜지언트만 읽을 수 있다. 주의: Present 가 읽는 첨부를 캡처하면 톤맵과 Present 에 합친
 *          후처리가 스크린샷에서 빠진다. Present 결과를 받아 두면 둘 다 담긴다. 어디에 그릴지(백버퍼 대신 캡처, 출력 RT 를 캡처로 복사)는
 *          `FrameRecorder::resolvePresentTarget` 이 정하고, 이 클래스는 캡처 텍스처의 수명과 복사, 읽기만 맡는다.
 *          캡처 크기는 주 출력을 따르므로 트랜지언트와 함께 놓인다(`FrameRenderer::releaseTransientResources`).
 *          바이트를 파일로 바꾸는 일은 `RenderTargetImageFile` 이 맡는다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/RHI/RHITextureSlot.h"

namespace sw
{
    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RenderPipelineAsset;
    class TransientAttachmentPool;

    /**
     * @class FrameCapture
     * @brief 렌더러 하나의 캡처와 되읽기입니다. Present 캡처 텍스처를 소유하고, 트랜지언트는 렌더러의 주 시점 풀에서 빌려 읽습니다.
     * @details Present 캡처의 형식은 계약값 `constant::render::kBackBufferFormat` 이고, 장치가 그 형식을 블릿 상대(화면 대상 · 출력 RT)와 옮기지 못하면 상대 형식입니다
     *          (`RHICheckedTextureBlit::findCopyableFormat`).
     *          읽은 바이트(`readbackPresent`)는 늘 계약 배치입니다.
     */
    class SW_API FrameCapture
    {
    public:
        /**
         * @brief 렌더러의 디바이스 포인터, 주 시점 트랜지언트 풀, 파이프라인 에셋을 빌려 둡니다. 셋 다 렌더러가 소유하며 이 객체보다 오래 삽니다.
         * @details 디바이스는 포인터 변수를 참조로 보관합니다. 렌더러는 `initialize`, `shutdown` 뿐 아니라 `execute` 마다 디바이스를 다시 받으므로 사본을 보관하면 어긋납니다.
         */
        FrameCapture( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline );

        FrameCapture( const FrameCapture& )            = delete;
        FrameCapture& operator=( const FrameCapture& ) = delete;

        // ------------------------------------------------------------------------------
        // Present 캡처
        // ------------------------------------------------------------------------------
        /**
         * @brief Present 결과를 텍스처로도 받아 둘지 정합니다. `-gv_screenshot` 으로 실행할 때와 테스트만 켭니다.
         * @details 켜면 Present 가 백버퍼 대신 캡처 텍스처에 그리고, 그 텍스처를 백버퍼로 복사합니다. 전체 화면 복사가 한 번 더 들어가므로 평소에는 꺼 둡니다.
         *          켜는 즉시 마지막 출력 크기로 텍스처를 만든다. 트랜지언트 할당은 크기가 그대로면 통째로 건너뛰므로, 켜는 시점이 그 뒤면
         *          (커맨드라인은 프레임이 돌기 시작한 뒤에야 반영된다) 다음 할당을 기다려서는 영영 만들어지지 않는다. 끄면 텍스처를 놓는다.
         */
        void setPresentEnabled( bool bEnabled );
        /** @brief 켜져 있으면 true 입니다. 텍스처가 아직 없을 수 있습니다. */
        bool isPresentEnabled() const { return _bEnabled != SW_FALSE; }
        /** @brief 켜져 있고 텍스처도 있으면 true 입니다. 이때만 Present 가 캡처에 그리거나 복사합니다. */
        bool isPresentActive() const { return _bEnabled != SW_FALSE && _texture.isValid(); }
        /** @brief 캡처 텍스처입니다. 없으면 0 입니다. */
        RHITextureHandle getPresentTexture() const { return _texture._texture; }
        /**
         * @brief 주 출력 크기와 캡처가 블릿을 주고받을 상대의 형식을 받아 두고, 켜져 있으면 캡처 텍스처를 맞춥니다. 같으면 그대로 두고, 다르면 놓고 다시 만듭니다.
         * @details 캡처는 주 출력과 크기가 같아야 합니다(주 시점과 화면 사각형 뷰가 그 안에 그립니다). 0 이면 기본 트랜지언트 크기를 씁니다.
         * @param exchangeFormat 주 출력이 화면이면 화면 대상의 형식(`IRHIDevice::getUITargetFormat` — 백버퍼 · HDR 의 UI RT 가 모두 이 형식), 출력 RT 면 그 RT 의
         *        형식입니다. 캡처는 앞의 것으로는 블릿되어 나가고 뒤의 것에서는 블릿되어 들어온다. 모르면(`RHIFormat::Unknown`) 계약 형식입니다.
         */
        void ensurePresent( uint32 outputWidth, uint32 outputHeight, RHIFormat exchangeFormat );
        /** @brief 캡처 텍스처를 놓습니다. 디바이스가 없으면 핸들만 잊습니다. 켬 여부는 그대로입니다. */
        void releasePresent();
        /**
         * @brief 출력 RT(에디터 게임 뷰)가 캡처와 크기, 포맷이 같으면 true 입니다. 다르면 한 번만 경고하고 false 입니다.
         * @details 패스 실행(태스크 워커) 중에 불리므로 경고 래치는 원자적입니다.
         */
        bool matchesOutput( uint32 width, uint32 height, RHIFormat format );
        /**
         * @brief 출력 RT(에디터 게임 뷰)를 캡처로 복사합니다. 크기나 포맷이 다르면(`matchesOutput`) 건너뜁니다.
         * @details 백버퍼 출력은 캡처에 그린 뒤 백버퍼로 복사합니다(백버퍼는 읽을 핸들이 없습니다). RT 출력은 그 RT 가 곧 읽을 수 있는 텍스처라
         *          그린 뒤에 복사합니다. RT 에 그린 이미지가 에디터 게임 뷰에 그대로 나가야 하므로 대상을 캡처로 바꾸지 않습니다.
         */
        void copyPresentFromOutput( IRHIPassCommandList& cmd, RHITextureHandle output, uint32 width, uint32 height, RHIFormat format );
#if !defined( SW_SHIPPING )
        /**
         * @brief 화면 출력이 끝난 주 스왑체인 이미지(실제 방향 · 이미지 크기)를 개발용 사본으로 복사합니다(`-gv_screenshotBackBuffer`, 배포에는 없다). 표시 앞에 부릅니다.
         * @details Present 캡처는 논리 방향 그림이라 화면 쓰기가 돌린 결과를 보지 못한다. 표시 뒤의 백버퍼는 FLIP_DISCARD 가 버려 읽을 수 없어 표시 앞에 복사해 둔다.
         *          언리얼 `FFrameGrabber` 가 백버퍼를 표시 앞에 복사해 읽는 자리다.
         */
        void recordBackBufferCopy( IRHICommandList& cmd );
        /**
         * @brief `recordBackBufferCopy` 의 사본을 CPU 로 읽습니다(GPU 를 기다린다). 사본이 없으면 false 입니다.
         * @details @p outFormat 은 바이트의 형식이다. SDR(RGBA8 · BGRA8)은 `readbackPresent` 와 같은 계약 배치로 되돌려 계약 형식이고, HDR 백버퍼는 그 형식 그대로다.
         */
        [[nodiscard]] bool readbackBackBuffer( vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const;
#endif

        // ------------------------------------------------------------------------------
        // 되읽기와 파일: GPU 를 기다린다
        // ------------------------------------------------------------------------------
        /**
         * @brief 받아 둔 Present 결과, 즉 화면에 나간 이미지를 CPU 로 읽습니다. 꺼져 있거나 텍스처가 없으면 false 입니다.
         * @details 바이트 배치는 늘 `constant::render::kBackBufferFormat` 입니다(화면 형식 BGRA8 로 만든 캡처는 채널을 되돌린다). 테스트가 최종 화면을 픽셀로 비교하는 유일한 경로입니다.
         */
        bool readbackPresent( vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const;
        /**
         * @brief 주 시점의 트랜지언트 첨부를 CPU 로 읽어 옵니다(밉 0). 테스트가 백엔드 사이의 픽셀을 비교할 때 씁니다.
         * @param outFormat 첨부의 RHIFormat 입니다. 채널 순서를 해석할 때 씁니다. 깊이 첨부는 `kRHIDepthReadbackFormat` 입니다.
         */
        bool readbackTransient( string_view attachmentName, vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const;
        /**
         * @brief 임의의 2D 텍스처(첫 밉)를 CPU 로 읽습니다. 읽지 못했거나 크기가 0 이면 false 입니다(까닭은 로그로 남긴다).
         * @details 에디터 씬 뷰 RT 처럼 주 출력이 아닌 렌더 타깃을 저장할 때 씁니다. 파일 쓰기는 부른 쪽이 워커에 맡긴다(`RenderThread::writeRequestedScreenshot`).
         */
        [[nodiscard]] bool readbackTexture( RHITextureHandle texture, vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const;

    private:
        IRHIDevice* const&             _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다(생성자 참고).
        const TransientAttachmentPool& _mainPool;
        const RenderPipelineAsset&     _pipeline;
        RHITextureSlot                 _texture;
        /// @brief 마지막으로 받은 주 출력 크기입니다(`ensurePresent`). 켜는 순간(`setPresentEnabled`) 이 크기로 만듭니다.
        uint32    _outputWidth;
        uint32    _outputHeight;
        RHIFormat _exchangeFormat;  ///< 마지막으로 받은 블릿 상대의 형식(`ensurePresent`)
        RHIFormat _format;          ///< 캡처 텍스처의 형식(`ensurePresent` 가 고른다)
        uint8     _bEnabled;        ///< `-gv_screenshot` 실행과 테스트에서만 켭니다(전체 화면 복사가 한 번 더 들어갑니다).
        uint8     _bChannelSwizzle; ///< 장치가 RGBA8 ↔ BGRA8 를 블릿한다(`RHICapabilities::_bBlitChannelSwizzle`) — 게임 뷰 RT 복사가 받는다
        /// @brief 출력 RT 와 캡처의 크기나 포맷이 달라 복사를 건너뛴다는 것을 한 번만 알리기 위한 래치입니다.
        atomic<uint8> _bMismatchLogged;
#if !defined( SW_SHIPPING )
        RHITextureSlot _backBufferCopy{}; ///< 스왑체인 이미지 사본(이미지 크기 · 백버퍼 형식, `recordBackBufferCopy`)
#endif
    };
} // namespace sw
