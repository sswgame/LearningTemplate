#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 픽셀 값으로 본 이미지 내용의 종류입니다(`RawImageData::classifyContent`). 선언한 쓰임(`TextureType`)과 대조한다. */
    ENUM()
    enum class ImageContentType : uint8
    {
        Unknown,   ///< 볼 텍셀이 모자라 가르지 못했다(대부분 투명하거나 검다)
        NormalMap, ///< 탄젠트 공간 노멀 맵 — 텍셀 벡터가 +Z 쪽 단위 길이 둘레에 모인다
        Other,     ///< 노멀 맵이 아니다(색 · 마스크 · 데이터)
    };

    /**
     * @struct RawImageData
     * @brief 소스 이미지 파일(PNG/JPG/TGA/BMP 등)에서 디코딩한 4채널(RGBA) 픽셀 버퍼와 원본의 채널 수입니다.
     * @details 버퍼는 원본이 몇 채널이든 늘 RGBA(`kChannelCount`)로 펼쳐진다. 원본이 몇 채널이었는지(1 회색 · 2 회색+알파 · 3 RGB · 4 RGBA)는
     *          `_sourceChannelCount` 가 따로 들고, 압축 형식(BC4 · BC5 · BC7)과 알파 유무는 그 값으로 고른다. 버퍼 배치와 원본 채널 수를 한 이름에 두지 않는다.
     *          디코드하지 않은 값은 `_sourceChannelCount` 가 0 이라 `isValid()` 가 거짓이다.
     */
    struct SW_EDITOR_API RawImageData
    {
        static constexpr int32 kChannelCount = 4; ///< `_bytes` 의 텍셀당 바이트 수(RGBA)

        vector<uint8> _bytes;
        int32         _width;
        int32         _height;
        int32         _sourceChannelCount; ///< 디코드 전 원본 파일의 채널 수(1..4)

        RawImageData()
            : _bytes{}
            , _width{ 0 }
            , _height{ 0 }
            , _sourceChannelCount{ 0 }
        {
        }

        bool         isValid() const { return _bytes.empty() == false && _width > 0 && _height > 0 && 0 < _sourceChannelCount && _sourceChannelCount <= kChannelCount; }
        bool         hasSourceAlpha() const { return _sourceChannelCount == 2 || _sourceChannelCount == 4; }
        const uint8* getPixels() const { return _bytes.data(); }

        /**
         * @brief 알파 0 칸의 RGB 를 가장 가까운 알파 있는 칸들의 평균으로 채웁니다. 알파와 알파 있는 칸은 바꾸지 않습니다.
         * @details 알파 있는 칸에서 한 겹씩 넓혀 간다(8 이웃). 한 겹의 칸은 앞 겹까지 채운 이웃만 섞으므로 처리 순서와 무관하게 같은 바이트다. 알파 있는 칸이 없으면 그대로다.
         */
        void dilateTransparentColor();

        /** @brief @p source 의 @p sourceChannel(0..3) 을 이 이미지의 @p targetChannel(0..3) 에 넣습니다. 크기가 다르면 false 이고 아무것도 바꾸지 않습니다(채널 팩). */
        [[nodiscard]] bool copyChannelFrom( const RawImageData& source, uint32 sourceChannel, uint32 targetChannel );

        /** @brief 이중 선형으로 @p width × @p height 크기로 바꾼 사본입니다. 채널마다 따로 섞으며(선형 데이터용) 가장자리는 끝 텍셀을 씁니다. 크기가 같으면 그대로 베낍니다. */
        [[nodiscard]] RawImageData makeResized( int32 width, int32 height ) const;

        /**
         * @brief 이 이미지가 탄젠트 공간 노멀 맵인지 픽셀 값으로 가릅니다. 채널 순서는 디코드한 그대로(RGBA)여야 합니다 — 스위즐 · G 반전 앞에 부른다.
         * @details 이미지 전체에 고르게 놓은 격자(한 변 최대 64 칸)의 텍셀을 벡터(색 × 2 - 1)로 푼다. 투명(알파 0) · 검정 텍셀은 아틀라스 여백이라 빼고, 남은 표본이 4 분의 1 에 못 미치면 `Unknown` 이다.
         *          -Z 를 보거나 짧은 벡터가 받은 표본의 3 분의 1 을 넘으면 노멀 맵이 아니고, 아니면 받은 표본의 평균 벡터가 +Z 쪽 단위 길이 둘레일 때 노멀 맵이다.
         *          픽셀 값만 보는 휴리스틱이라 연보라 단색 그림도 노멀 맵으로 본다. 부른 쪽은 결과를 오류가 아니라 알림에 쓴다(`TextureImportRule::isMismatchedContent`).
         */
        [[nodiscard]] ImageContentType classifyContent() const;

        /**
         * @brief 이미지 머리만 읽어 크기를 봅니다(디코드하지 않는다). 아래 디코드 셋이 먼저 부른다.
         * @return 머리를 읽지 못했거나 한 변이 `constant::texture::kMaxDimension2D` 를 넘으면 오류를 남기고 false 입니다. 머리의 크기는 원본이 정하므로 믿지 않는다 —
         *         확인 없이 디코드하면 작은 파일 하나가 수 GB 를 할당한다.
         */
        [[nodiscard]] static bool tryReadImageSize( const uint8* pBuffer, size_t bufferSize, int32& outWidth, int32& outHeight );

        // 에디터에서 소스 이미지(PNG/JPG/TGA/BMP)를 RGBA 버퍼로 디코딩하는 유틸리티입니다(stb_image 를 감쌉니다).
        /**
         * @brief 파일 경로의 이미지를 읽어 4채널(RGBA) 버퍼로 디코딩합니다. 원본 채널 수는 `RawImageData::_sourceChannelCount` 에 채웁니다.
         */
        [[nodiscard]] static bool loadImage( const DiskPath& filePath, RawImageData& outImage );

        /**
         * @brief 메모리 버퍼의 이미지를 4채널(RGBA) 버퍼로 디코딩합니다. 원본 채널 수는 `RawImageData::_sourceChannelCount` 에 채웁니다.
         */
        [[nodiscard]] static bool loadImageFromMemory( const uint8* pBuffer, size_t bufferSize, RawImageData& outImage );

        /**
         * @brief 메모리 버퍼의 이미지를 16 비트 회색 한 채널로 디코딩합니다(높이장 원본). 8 비트 원본은 × 257 로 늘어납니다.
         * @param outListSample 행 우선 너비 × 높이 개입니다.
         */
        [[nodiscard]] static bool loadGray16FromMemory( const uint8* pBuffer, size_t bufferSize, vector<uint16>& outListSample, int32& outWidth, int32& outHeight );

        /**
         * @brief 메모리 버퍼의 이미지를 float4 텍셀(행 우선)로 디코딩합니다. HDR 원본은 값을 그대로, 나머지는 8 비트를 255 로 나눠 0..1 로 채웁니다.
         */
        [[nodiscard]] static bool loadFloat4FromMemory( const uint8* pBuffer, size_t bufferSize, vector<float4>& outListTexel, int32& outWidth, int32& outHeight );
    };
} // namespace sw::editor
