/**
 * @file DecodedTextureMip.h
 * @brief DDS 밉 하나를 CPU 가 텍셀로 읽을 수 있는 형식으로 풉니다(텍스처 미리보기 창). 블록 압축은 DirectXTex 가 푼다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

namespace sw
{
    struct DDSImageData;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct DecodedTextureMip
     * @brief 푼 밉 하나입니다. `RenderTargetReadback` 의 텍셀 풀기와 `RenderTargetViewParams::tryMakePreviewImage` 가 그대로 읽는다.
     *        풀기는 상태가 없고 에디터 범위를 찾지 않아 워커에서 부를 수 있다.
     */
    struct DecodedTextureMip
    {
        vector<uint8>     _byte;                         ///< 행 사이 빈틈이 없는 텍셀
        RHITextureMipSpan _layout{};                     ///< 크기와 행 바이트(`_pData` 는 비운다)
        RHIFormat         _format{ RHIFormat::Unknown }; ///< 푼 뒤의 형식

        /**
         * @brief @p image 의 첫 층 · 첫 슬라이스에서 밉 @p mip 을 풉니다. 읽을 수 있는 비압축 형식은 바이트를 그대로 옮긴다.
         * @details BC1 · BC2 · BC3 · BC5 · BC7 은 RGBA8, BC4 는 R8, BC6H 는 RGBA16F 로 푼다. sRGB 형식은 sRGB 짝으로 풀어 저장된 부호 값을 그대로 둔다(곡선을 두 번 걸지 않는다).
         * @return 풀 수 없는 형식(ASTC · ETC2 · 모르는 번호)이거나 밉이 없거나 바이트가 모자라면 false 이고 @p outMip 은 빈 값입니다.
         */
        [[nodiscard]] static bool decode( const DDSImageData& image, uint32 mip, DecodedTextureMip& outMip );
    };
} // namespace sw::editor
