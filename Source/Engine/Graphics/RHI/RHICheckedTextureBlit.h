/**
 * @file RHICheckedTextureBlit.h
 * @brief 공용 입구가 허용 조합을 본 텍스처 블릿입니다. 백엔드의 블릿(`IRHICommandContext::blitTextureNative`)은 이 값만 받습니다.
 */
#pragma once
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"

namespace sw
{
    /**
     * @class RHICheckedTextureBlit
     * @brief 다섯 백엔드가 같은 결과를 내는 텍스처 복사입니다(`IRHIPassCommandList::blitTexture`). `check` 만 만듭니다.
     * @details 허용 조합은 하나다. 원본 · 대상 모두 컬러 렌더 타깃(백버퍼 포함)인 Texture2D 이고, 형식과 크기가 같다. 복사는 밉 0 · 면 0 이다.
     *          크기가 같아 필터가 결과를 바꾸지 않으므로 필터를 쓰는 백엔드(Vulkan `vkCmdBlitImage` · GL `glBlitFramebuffer`)는 NEAREST 를 쓴다. 정수 형식은 LINEAR 를
     *          받지 않는다(GL `GL_INVALID_OPERATION` · Vulkan VUID-vkCmdBlitImage-filter-02001, 정수 형식에는 선형 필터 기능이 없다).
     *          원본이 렌더 타깃이어야 하는 것은 GL 이 원본을 FBO 로 읽기 때문이다. 언리얼 `RHICopyTexture` · Godot `texture_copy` 도 같은 형식만 받는다.
     *          https://registry.khronos.org/OpenGL-Refpages/gl4/html/glBlitFramebuffer.xhtml · https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html
     */
    class SW_API RHICheckedTextureBlit
    {
    public:
        /**
         * @brief @p src → @p dst 가 허용 조합이면 블릿을 만듭니다. 아니면 @p pCaller 이름과 까닭을 `RHI.BlitNotAllowed` 로 남기고 빈 블릿입니다(대신 할 길로 바꾸지 않는다).
         * @param pSrcInfo 원본 서술입니다. 산 텍스처가 아니면 nullptr 입니다(백버퍼는 `makeBackBufferInfo`).
         */
        [[nodiscard]] static RHICheckedTextureBlit check( RHITextureHandle src, const RHITextureInfo* pSrcInfo, RHITextureHandle dst, const RHITextureInfo* pDstInfo, const utf8* pCaller );
        /** @brief 백버퍼(`kRHIBackBufferTexture`)의 서술입니다. 장치가 채택한 형식과 크기를 갖는 컬러 렌더 타깃이다. */
        [[nodiscard]] static RHITextureInfo makeBackBufferInfo( RHIFormat format, uint32 width, uint32 height );

        bool             isEmpty() const { return _src == 0; }
        RHITextureHandle getSource() const { return _src; }
        RHITextureHandle getDestination() const { return _dst; }
        RHIFormat        getFormat() const { return _format; }
        uint32           getWidth() const { return _width; }
        uint32           getHeight() const { return _height; }

    private:
        RHICheckedTextureBlit() = default;

    private:
        RHITextureHandle _src{ 0 };
        RHITextureHandle _dst{ 0 };
        RHIFormat        _format{ RHIFormat::Unknown };
        uint32           _width{ 0 };
        uint32           _height{ 0 };
    };
} // namespace sw
