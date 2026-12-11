/**
 * @file IFrameCapture.h
 * @brief 렌더러가 그린 이미지를 CPU 로 읽어 내는 창구입니다. Present 결과 캡처 텍스처, 트랜지언트 첨부, 임의 2D 텍스처를 읽습니다.
 * @details 구현(`FrameCapture`)은 개발 도구(`Dev/Tools/Client/Capture`)가 정적 등록자(`Registrar`)로 만들기 함수를 건다. 읽는 쪽(사진 개발 명령 · 자동화 `<Screenshot>` ·
 *          에디터 사진 · 썸네일 · 반사 프로브 굽기)이 모두 개발 · 에디터 기능이라 배포 구성 · 전용 서버는 그 소스를 짓지 않고 `create` 가 nullptr 이다.
 *          그때 렌더러는 캡처 없이 그리고 사진 요청은 "쓰지 못함" 으로 끝난다(`Screenshot.NoPresentCapture`). 언리얼이 스크린샷 · 프레임 그랩(`FScreenshotRequest` ·
 *          `FFrameGrabber`)을 장면 렌더러 밖에 두는 것과 같은 구조이고, 등록 틀은 렌더 디버그 검사(`IRenderDebugChecks`)와 같다.
 *          디버그 검사에 합치지 않는다. 이쪽은 그리기 경로(Present 대상 고르기 · 출력 RT 복사)에 끼고 트랜지언트와 함께 놓여, 부르는 곳과 수명이 다르다.
 *
 *          Present 캡처: 백버퍼는 핸들이 없어 읽을 수 없고 트랜지언트만 읽을 수 있다. Present 가 읽는 첨부를 캡처하면 톤맵과 Present 에 합친 후처리가 빠지므로
 *          Present 결과를 받아 둔다. 어디에 그릴지(백버퍼 대신 캡처, 출력 RT 를 캡처로 복사)는 `FrameRecorder::resolvePresentTarget` 이 정하고, 이 창구는 캡처 텍스처의
 *          수명과 복사, 읽기만 맡는다. 바이트를 파일로 바꾸는 일은 `RenderTargetImageFile` 이 맡는다.
 *          읽기는 프레임 경로가 아니다. 모두 GPU 를 기다리므로(`readbackTexture2DAndWait`) 프레임 안에서 부르면 파이프라인이 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RenderPipelineAsset;
    class TransientAttachmentPool;

    /**
     * @class IFrameCapture
     * @brief 렌더러 하나의 캡처와 되읽기입니다. 렌더러가 하나를 만들어 들고(`FrameRenderer::findCapture`), 개발 도구가 없는 구성은 nullptr 입니다.
     * @details Present 캡처의 형식은 계약값 `constant::render::kBackBufferFormat` 이고, 장치가 그 형식을 블릿 상대(화면 대상 · 출력 RT)와 옮기지 못하면 상대 형식이다
     *          (`RHICheckedTextureBlit::findCopyableFormat`). 읽은 바이트(`readbackPresent`)는 늘 계약 배치다.
     */
    class SW_API IFrameCapture
    {
    public:
        virtual ~IFrameCapture() = default;

        // ------------------------------------------------------------------------------
        // Present 캡처
        // ------------------------------------------------------------------------------
        /**
         * @brief Present 결과를 텍스처로도 받아 둘지 정합니다. 사진을 찍는 프레임만 켠다(`RenderThread::executeFrameBody`).
         * @details 켜면 Present 가 백버퍼 대신 캡처 텍스처에 그리고 그 텍스처를 백버퍼로 복사한다. 전체 화면 복사가 한 번 더 들어간다.
         *          켤 때는 텍스처를 만들지 않는다. 그린 프레임마다 `ensurePresent` 가 그 프레임의 출력 크기 · 형식으로 맞춘다. 끄면 텍스처를 놓는다.
         */
        virtual void setPresentEnabled( bool bEnabled ) = 0;
        /** @brief 켜져 있고 텍스처도 있으면 true 입니다. 이때만 Present 가 캡처에 그리거나 복사합니다. */
        [[nodiscard]] virtual bool isPresentActive() const = 0;
        /** @brief 캡처 텍스처입니다. 없으면 0 입니다. */
        [[nodiscard]] virtual RHITextureHandle getPresentTexture() const = 0;
        /**
         * @brief 켜져 있으면 캡처 텍스처를 이번 프레임의 주 출력 크기와 블릿 상대의 형식에 맞춥니다. 그린 프레임마다 부릅니다(`FrameRenderer::ensureTransientResources`).
         * @details 캡처는 주 출력과 크기가 같아야 한다(주 시점과 화면 사각형 뷰가 그 안에 그린다). 0 이면 기본 트랜지언트 크기를 쓴다.
         * @param exchangeFormat 주 출력이 화면이면 화면 대상의 형식(`IRHIDevice::getUITargetFormat`), 출력 RT 면 그 RT 의 형식입니다. 모르면(`RHIFormat::Unknown`) 계약 형식입니다.
         */
        virtual void ensurePresent( uint32 outputWidth, uint32 outputHeight, RHIFormat exchangeFormat ) = 0;
        /** @brief 캡처 텍스처를 놓습니다(트랜지언트와 함께 — `FrameRenderer::releaseTransientResources`). 디바이스가 없으면 핸들만 잊습니다. 켬 여부는 그대로입니다. */
        virtual void releasePresent() = 0;
        /**
         * @brief 출력 RT(에디터 게임 뷰)를 캡처로 복사합니다. 크기나 포맷이 다르면 한 번 경고하고 건너뜁니다.
         * @details RT 출력은 그 RT 가 곧 읽을 수 있는 텍스처라 그린 뒤에 복사한다. RT 에 그린 이미지가 게임 뷰에 그대로 나가야 하므로 대상을 캡처로 바꾸지 않는다.
         *          패스 실행(태스크 워커) 중에 불린다.
         */
        virtual void copyPresentFromOutput( IRHIPassCommandList& cmd, RHITextureHandle output, uint32 width, uint32 height, RHIFormat format ) = 0;
        /**
         * @brief 화면 출력이 끝난 주 스왑체인 이미지(실제 방향 · 이미지 크기)를 사본으로 복사합니다(`-gv_screenshotBackBuffer`). 표시 앞에 부릅니다.
         * @details Present 캡처는 논리 방향 그림이라 화면 쓰기가 돌린 결과를 보지 못한다. 표시 뒤의 백버퍼는 FLIP_DISCARD 가 버려 표시 앞에 복사해 둔다(언리얼 `FFrameGrabber`).
         */
        virtual void recordBackBufferCopy( IRHICommandList& cmd ) = 0;

        // ------------------------------------------------------------------------------
        // 되읽기: GPU 를 기다린다
        // ------------------------------------------------------------------------------
        /**
         * @brief `recordBackBufferCopy` 의 사본을 CPU 로 읽습니다. 사본이 없으면 false 입니다.
         * @details @p outFormat 은 바이트의 형식이다. SDR(RGBA8 · BGRA8)은 계약 배치로 되돌려 계약 형식이고, HDR 백버퍼는 그 형식 그대로다.
         */
        [[nodiscard]] virtual bool readbackBackBuffer( vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const = 0;
        /** @brief 받아 둔 Present 결과(화면에 나간 이미지)를 CPU 로 읽습니다. 꺼져 있거나 텍스처가 없으면 false 입니다. 바이트 배치는 늘 계약 형식입니다. */
        [[nodiscard]] virtual bool readbackPresent( vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const = 0;
        /**
         * @brief 주 시점의 트랜지언트 첨부를 CPU 로 읽어 옵니다(밉 0). 반사 프로브 굽기가 첨부를 읽는다(`SceneCapture`).
         * @param outFormat 첨부의 RHIFormat 입니다. 깊이 첨부는 `kRHIDepthReadbackFormat` 입니다.
         */
        [[nodiscard]] virtual bool readbackTransient( string_view attachmentName, vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat ) const = 0;
        /**
         * @brief 임의의 2D 텍스처(첫 밉)를 CPU 로 읽습니다. 읽지 못했거나 크기가 0 이면 false 입니다(까닭은 로그로 남긴다).
         * @details 에디터 씬 뷰 RT 처럼 주 출력이 아닌 렌더 타깃을 저장할 때 쓴다. 파일 쓰기는 부른 쪽이 워커에 맡긴다(`RenderThread::writeRequestedScreenshot`).
         */
        [[nodiscard]] virtual bool readbackTexture( RHITextureHandle texture, vector<uint8>& outBytes, RHITextureMipSpan& outLayout ) const = 0;

        // ------------------------------------------------------------------------------
        // 등록
        // ------------------------------------------------------------------------------
        /**
         * @brief 만드는 함수입니다(등록 칸에 거는 값). 렌더러의 디바이스 변수, 주 시점 트랜지언트 풀, 파이프라인 에셋을 빌려 둔다. 셋 다 렌더러가 소유하고 캡처보다 오래 산다.
         * @details 디바이스는 포인터 변수를 참조로 받는다. 렌더러는 `initialize` · `shutdown` 뿐 아니라 `execute` 마다 디바이스를 다시 받으므로 사본을 들면 어긋난다.
         */
        struct Factory
        {
            unique_ptr<IFrameCapture> ( *_pCreate )( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline );
        };
        /** @brief 걸린 만들기 함수로 하나 만듭니다. 걸린 것이 없으면(배포 · 전용 서버) nullptr 입니다. */
        [[nodiscard]] static unique_ptr<IFrameCapture> create( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline );
        /** @brief 만들기 함수를 겁니다(정적 등록자가 부른다). 이미 다른 것이 걸려 있으면 공용 거절 로그를 남기고 false 입니다. 이미지에 하나다. */
        [[nodiscard]] static bool attach( const Factory* pFactory );
        /** @brief 걸린 만들기 함수를 뗍니다(건 이미지가 내려갈 때). */
        static void detach( const Factory* pFactory );

        /** @struct Registrar @brief 개발 도구가 정적 객체로 만들기 함수를 겁니다. 공통 틀 `StaticRegistrar` 라 건 이미지가 내려가면 뗀다. */
        struct Registrar final : StaticRegistrar<const Factory*>
        {
            explicit Registrar( const Factory& factory )
                : StaticRegistrar{ &factory, &IFrameCapture::attach, &IFrameCapture::detach }
            {
            }
        };
    };
} // namespace sw
