/**
 * @file ImageFileWriter.h
 * @brief RGBA8 그림을 파일로 씁니다 — DDS(엔진이 텍스처로 다시 읽는다)와 PNG(사람이 본다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/EngineMinimal.h"

namespace sw
{
    /**
     * @struct ImageFileWriter
     * @brief 빈틈없이 이어진 RGBA8 픽셀(행 = 너비 × 4 바이트, 위 행부터)을 씁니다. 썸네일 · 초상화 베이크가 씁니다.
     * @details DDS 는 압축하지 않은 `DXGI_FORMAT_R8G8B8A8_UNORM`(DX10 머리말)이라 `DDSLoader` · `Texture2D` 가 그대로 읽습니다. PNG 는 필터 0 의 줄을
     *          엔진의 zlib 코덱(`ZlibCompressionCodec`, 속도 우선 레벨)으로 압축합니다.
     */
    struct SW_API ImageFileWriter
    {
        /** @brief RGBA8 을 DDS 로 씁니다. 실패하면 false 입니다. */
        [[nodiscard]] static bool writeDDSRGBA8( const AbsolutePath& path, const vector<uint8>& rgbaBytes, uint32 width, uint32 height );
        /**
         * @brief 이미 형식대로 놓인 밉 사슬(@p payload, 밉 0 부터 빈틈없이)을 DX10 머리말의 DDS 로 씁니다(쿠킹한 형식 변형). 실패하면 false 입니다.
         * @details 행 · 밉 0 바이트는 형식 표(`DDSFormat`)로 셈해 적는다. 표에 없는 형식이거나 @p payload 길이가 밉 사슬과 다르면 쓰지 않는다(로더가 거절할 파일이다).
         * @param dxgiFormat 머리의 형식 번호입니다(`DDSFormat`).
         */
        [[nodiscard]] static bool writeDDS( const AbsolutePath& path, const vector<uint8>& payload, uint32 width, uint32 height, uint32 mipCount, uint32 dxgiFormat );
        /** @brief RGBA8 을 PNG 로 씁니다. 실패하면 false 입니다. */
        [[nodiscard]] static bool writePNGRGBA8( const AbsolutePath& path, const vector<uint8>& rgbaBytes, uint32 width, uint32 height );
        /** @brief RGBA8 의 PNG 바이트입니다(파일 없이 — 테스트 · 업로드). */
        static void encodePNGRGBA8( const vector<uint8>& rgbaBytes, uint32 width, uint32 height, vector<uint8>& outBytes );
    };
} // namespace sw
