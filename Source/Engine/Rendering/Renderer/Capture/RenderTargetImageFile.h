/**
 * @file RenderTargetImageFile.h
 * @brief GPU 에서 읽어 온 렌더 타깃 바이트를 이미지 파일(PNG 또는 PPM)로 씁니다. 트랜지언트, 임의 텍스처, Present 캡처 덤프가 함께 씁니다.
 * @details GPU 를 부르지 않는 순수 변환이라 테스트가 GPU 없이 부를 수 있습니다. 읽어 오는 쪽은 `IFrameCapture` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/PackedValues.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct LocalCalendarTime;

    /**
     * @struct RenderTargetImageFile
     * @brief 읽어 온 픽셀을 RGBA8 로 풀고 파일로 쓰는 정적 함수 모음입니다. 실행 중 스크린샷(`RenderThread::requestScreenshot`)의 기본 경로도 여기서 짓는다.
     */
    REFLECT( DevReflect )
    struct SW_API RenderTargetImageFile
    {
        REFLECT_BODY( DevReflect );

        /** @brief 지금 지역 시각의 스크린샷 기본 경로를 빈 파일로 잡아 돌려줍니다(같은 초면 `-2` …). 잡지 못하면 빈 글입니다(이유는 로그). */
        static AbsolutePath reserveScreenshotPath();

        /**
         * @brief 읽어 온 픽셀을 빈틈없는 RGBA8(위 행부터, 알파 255)로 풉니다. PPM 과 PNG 가 같이 씁니다.
         *        텍셀 풀기는 `RenderTargetReadback::findTexelDecoder` 이고, 풀 수 없는 포맷(D24 · 블록 압축 · Unknown)이면 false 입니다.
         *        단일 채널(깊이 읽기 레이아웃 `kRHIDepthReadbackFormat` = R32_FLOAT, R8)은 회색, 없는 채널은 0 입니다.
         *        @p bytes 가 @p layout 의 행 간격 · 크기보다 짧아도 false 입니다(아무것도 쓰지 않는다).
         * @details half 첨부를 바이트로 읽으면 안 됩니다. HDR 첨부(R16G16B16A16_FLOAT)를 8비트로 가정하고 앞 세 바이트를 집으면
         *          가수 하위 바이트가 색이 되어 무의미한 이미지가 나옵니다(bytesPerPixel 은 8 이라 크기 검사도 통과합니다). 디퍼드 파이프라인은
         *          LitColor 부터 TAAColor 까지 넷이 이 포맷입니다. HDR 은 [0,1] 로 자르고 톤매핑은 하지 않습니다. "무엇이 들어 있나"를 보는 덤프입니다.
         */
        static bool unpackRGBA8( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, vector<uint8>& outRGBABytes );
        /** @brief 읽어 온 바이트를 RGBA8 로 풀어(`unpackRGBA8`) 파일로 씁니다(`writeRGBA8File`). */
        [[nodiscard]] static bool writeImageFile( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, const AbsolutePath& outFilePath );
        /**
         * @brief 이미 푼 RGBA8(`unpackRGBA8` 의 결과)을 파일로 씁니다. 확장자가 `.png` 면 PNG, 아니면 PPM(P6)입니다.
         * @details 픽셀을 먼저 들여다보는 쪽(편집기 UI 캡처의 마젠타 비율)이 푼 결과를 그대로 넘긴다 - 예전에는 `writeImageFile` 이 같은 그림을 한 번 더 풀었다.
         */
        [[nodiscard]] static bool writeRGBA8File( const vector<uint8>& rgbaBytes, uint32 width, uint32 height, const AbsolutePath& outFilePath );

    private:
        /** @brief @p localTime 의 스크린샷 기본 경로 `Screenshots/<yyyyMMdd-HHmmss>.png` 입니다(언리얼 HighResShot, 유니티 Game view 스크린샷과 같은 PNG). */
        FUNCTION( TestCallable )
        static AbsolutePath makeScreenshotPath( const LocalCalendarTime& localTime );
    };
} // namespace sw
