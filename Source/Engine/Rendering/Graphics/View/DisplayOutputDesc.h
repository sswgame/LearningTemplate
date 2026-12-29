/**
 * @file DisplayOutputDesc.h
 * @brief 화면 출력 장치 한 값(`DisplayOutputDesc` — SDR · HDR10 · scRGB, 종이 흰색 · 최대 휘도)과 능력에 맞춰 고르는 함수입니다.
 * @details 언리얼 `r.HDR.Display.OutputDevice` · `r.HDR.UI.Level`, 유니티 `HDROutputSettings`, Godot 4.5 HDR 출력 설정과 같은 자리다. 스왑체인 포맷 · 색 공간 · 셰이더 인코딩은
 *          모두 이 값 하나에서 정한다(따로 받지 않아 맞지 않는 짝을 만들 수 없다). 능력 밖 요청은 정보 로그 한 줄과 SDR 이다 — 능력 표가 정한 길이지 실패의 대체가 아니다.
 *          출력 종류는 스왑체인 색 공간(`RHIColorSpace`) 그대로다. 출력 종류 열거를 따로 두면 1:1 변환 표와 비트 순서 맞추기가 따라붙는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/DisplayEncoding.h"

#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct DisplayOutputDesc
     * @brief 화면 출력 장치 한 값입니다. 파일 머리말 참고.
     */
    REFLECT()
    struct SW_API DisplayOutputDesc
    {
        REFLECT_BODY();

        /// @brief 휘도 칸의 범위(nits)입니다. 편집 범위(PROPERTY)와 콘솔 · 명령줄 변수(`gv_displayPaperWhite` · `gv_displayMaxLuminance`)가 함께 쓴다. 최대 휘도의 상한은 PQ 가 나타내는 끝이다.
        static constexpr float32 kMinPaperWhiteNits   = 80.0f;
        static constexpr float32 kMaxPaperWhiteNits   = 500.0f;
        static constexpr float32 kMinMaxLuminanceNits = 100.0f;
        static constexpr float32 kMaxMaxLuminanceNits = DisplayEncoding::kPQMaxNits;

        PROPERTY( Tooltip = "Output color space: SRGBNonLinear (SDR), HDR10ST2084 (HDR10 PQ) or ExtendedSRGBLinear (scRGB)" )
        RHIColorSpace _colorSpace{ RHIColorSpace::SRGBNonLinear };
        PROPERTY( Min = DisplayOutputDesc::kMinPaperWhiteNits, Max = DisplayOutputDesc::kMaxPaperWhiteNits, Units = nits, Tooltip = "Luminance of scene white and of the UI in HDR" )
        float32 _paperWhiteNits{ 200.0f };
        PROPERTY( Min = DisplayOutputDesc::kMinMaxLuminanceNits, Max = DisplayOutputDesc::kMaxMaxLuminanceNits, Tooltip = "Peak luminance (nits) the tone curve maps to in HDR" )
        float32 _maxLuminanceNits{ 1000.0f };

        /**
         * @brief 요청 @p requested 를 능력 마스크 @p supportedMask(`RHICapabilities::makeColorSpaceBit` 들의 합 — 백엔드 · 모니터가 받는 색 공간)에 맞춥니다.
         * @details 받지 않는 색 공간이면 정보 로그(`Display.OutputUnsupported`) 한 줄과 SDR 이다(휘도 값은 그대로 둔다 — 다시 HDR 을 켤 때 쓴다). SDR 은 늘 받는다.
         *          종이 흰색은 최대 휘도로 자른다.
         */
        [[nodiscard]] static DisplayOutputDesc resolve( const DisplayOutputDesc& requested, uint8 supportedMask );

        /** @brief HDR10 스왑체인에 알릴 마스터링 값입니다 — 최대 휘도는 이 출력의 최대 휘도, 프레임 평균은 종이 흰색이다(언리얼 `HDRSetMetaData` 와 같은 고르기). */
        [[nodiscard]] RHIDisplayMetadata makeDisplayMetadata() const;
        /** @brief 색 공간 · 종이 흰색 · 최대 휘도가 모두 같으면 true 입니다(바뀐 요청만 스왑체인을 다시 만든다). */
        [[nodiscard]] bool isSameOutput( const DisplayOutputDesc& other ) const
        {
            return _colorSpace == other._colorSpace && _paperWhiteNits == other._paperWhiteNits && _maxLuminanceNits == other._maxLuminanceNits;
        }
    };
} // namespace sw
