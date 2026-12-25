/**
 * @file RHICheckedTextureBlit.h
 * @brief 공용 입구가 허용 조합을 본 텍스처 블릿입니다. 백엔드의 블릿(`IRHICommandContext::blitTextureNative`)은 이 값만 받습니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    /**
     * @class RHICheckedTextureBlit
     * @brief 다섯 백엔드가 같은 결과를 내는 텍스처 복사입니다(`IRHIPassCommandList::blitTexture`). `check` 만 만듭니다.
     * @details 원본 · 대상 모두 컬러 렌더 타깃(백버퍼 포함)인 Texture2D 이고 크기가 같다. 형식은 같거나, 장치가 채널 순서를 바꿔 옮길 수 있으면(`RHICapabilities::_bBlitChannelSwizzle`)
     *          RGBA8 ↔ BGRA8 UNORM 쌍이다(Vulkan 스왑체인은 BGRA 가 흔하고 캡처는 계약 형식 RGBA8 이다). 복사는 밉 0 · 면 0 이다.
     *          채널 순서 바꾸기는 형식 변환을 하는 길만 한다(Vulkan `vkCmdBlitImage` — 두 형식의 BLIT_SRC · BLIT_DST 기능이 있을 때, GL `glBlitFramebuffer`). 복사 API 가 같은
     *          형식군만 받는 백엔드(D3D `CopyResource` 류 · WebGPU `copyTextureToTexture`)는 능력이 거짓이라 캡처가 백버퍼 형식으로 만들어진다(`findCopyableFormat`).
     *          원본이 멀티샘플이면 리졸브다(`isResolve`). 샘플을 평균 내 단일 샘플 대상에 쓴다. 리졸브 API 가 형식 변환을 하지 않으므로(D3D · Vulkan · WebGPU 모두 두 형식이 같아야 한다)
     *          형식이 정확히 같아야 하고, 멀티샘플 대상으로는 옮기지 않는다.
     *          크기가 같아 필터가 결과를 바꾸지 않으므로 필터를 쓰는 백엔드(Vulkan `vkCmdBlitImage` · GL `glBlitFramebuffer`)는 NEAREST 를 쓴다. 정수 형식은 LINEAR 를
     *          받지 않는다(GL `GL_INVALID_OPERATION` · Vulkan VUID-vkCmdBlitImage-filter-02001, 정수 형식에는 선형 필터 기능이 없다).
     *          원본이 렌더 타깃이어야 하는 것은 GL 이 원본을 FBO 로 읽기 때문이다. 언리얼 `RHICopyTexture` · Godot `texture_copy` 도 같은 형식만 받는다.
     *          https://registry.khronos.org/OpenGL-Refpages/gl4/html/glBlitFramebuffer.xhtml · https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html
     */
    class SW_API RHICheckedTextureBlit
    {
    public:
        /**
         * @brief @p sourceTexture → @p destinationTexture 가 허용 조합이면 블릿을 만듭니다. 아니면 @p pCaller 이름과 까닭을 `RHI.BlitNotAllowed` 로 남기고 빈 블릿입니다(대신 할 길로 바꾸지 않는다).
         * @param pSourceInfo 원본 서술입니다. 산 텍스처가 아니면 nullptr 입니다(백버퍼는 `makeBackBufferInfo`).
         * @param bChannelSwizzle 장치가 RGBA8 ↔ BGRA8 를 옮길 수 있는가(`RHICapabilities::_bBlitChannelSwizzle`)입니다.
         */
        [[nodiscard]] static RHICheckedTextureBlit check( RHITextureHandle sourceTexture, const RHITextureInfo* pSourceInfo, RHITextureHandle destinationTexture, const RHITextureInfo* pDestinationInfo, bool bChannelSwizzle,
                                                          const utf8* pCaller );
        /** @brief 백버퍼(`kRHIBackBufferTexture`)의 서술입니다. 장치가 채택한 형식과 크기를 갖는 컬러 렌더 타깃이다. */
        [[nodiscard]] static RHITextureInfo makeBackBufferInfo( RHIFormat format, uint32 width, uint32 height );
        /** @brief 두 형식이 RGBA8 ↔ BGRA8 UNORM 쌍(채널 순서만 다름)이면 true 입니다. */
        [[nodiscard]] static bool isChannelSwizzlePair( RHIFormat source, RHIFormat destination );
        /** @brief @p source → @p destination 블릿을 형식이 받는가입니다(같은 형식, 또는 @p bChannelSwizzle 이면 채널 순서 쌍). */
        [[nodiscard]] static bool isFormatPairAllowed( RHIFormat source, RHIFormat destination, bool bChannelSwizzle );
        /**
         * @brief @p destination 과 블릿을 주고받을 텍스처를 만들 형식입니다. @p preferred 가 블릿되면 그것, 채널 순서만 달라 못 옮기면 @p destination, 그 밖에는 @p preferred 입니다.
         * @details Present 캡처가 쓴다(`IFrameCapture::ensurePresentCapture`). 캡처는 계약 형식을 바라지만 그 형식을 화면 · 출력 RT 와 옮길 수 없는 장치에서는 상대 형식으로 만들어
         *          블릿이 거절되지 않게 한다. 채널 순서 쌍이 아닌 상대(HDR 형식 등)는 따르지 않는다. 읽는 쪽이 아는 배치는 RGBA8 · BGRA8 둘이고, 그 블릿은 입구가 거절해 로그로 드러난다.
         *          허용 조합은 방향과 무관해서(`isFormatPairAllowed` 는 대칭) 캡처가 원본이든 대상이든 이 형식 하나로 된다.
         */
        [[nodiscard]] static RHIFormat findCopyableFormat( RHIFormat preferred, RHIFormat destination, bool bChannelSwizzle );

        bool isEmpty() const { return _source == nullptr; }
        /** @brief 원본과 대상의 채널 순서가 다르다(RGBA8 ↔ BGRA8) — 백엔드는 형식 변환을 하는 길로 옮긴다. */
        bool isChannelSwizzle() const { return _bChannelSwizzle != SW_FALSE; }
        /** @brief 원본이 멀티샘플이라 샘플을 평균 내 대상에 푼다 — 백엔드는 리졸브 명령으로 옮긴다(GL 은 같은 `glBlitFramebuffer` 가 푼다). */
        bool             isResolve() const { return _bResolve != SW_FALSE; }
        RHITextureHandle getSource() const { return _source; }
        RHITextureHandle getDestination() const { return _destination; }
        RHIFormat        getFormat() const { return _format; }
        uint32           getWidth() const { return _width; }
        uint32           getHeight() const { return _height; }

    private:
        RHICheckedTextureBlit() = default;

    private:
        RHITextureHandle _source{ 0 };
        RHITextureHandle _destination{ 0 };
        RHIFormat        _format{ RHIFormat::Unknown };
        uint32           _width{ 0 };
        uint32           _height{ 0 };
        uint8            _bChannelSwizzle{ SW_FALSE };
        uint8            _bResolve{ SW_FALSE };
    };
} // namespace sw
