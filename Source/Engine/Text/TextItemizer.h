/**
 * @file TextItemizer.h
 * @brief 런 나누기(itemization)를 정의합니다. 텍스트를 (면, 방향)이 같은 런으로 끊고, 셰이퍼는 런 하나씩 셰이핑합니다(HarfBuzz 도 같습니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Engine/Text/ITextShaper.h"

namespace sw
{
    struct FontFallbackChain;

    class FontSubsystem;

    /**
     * @struct TextItemizer
     * @brief 런 나누기와 그것이 쓰는 코드 포인트 분류입니다.
     * @details 면은 연쇄에서 코드 포인트마다 고르고(`FontSubsystem::findFaceForCodepoint`), 방향은 강한 RTL 문자(히브리, 아랍 범위)에서 바뀐다.
     *          중립 문자(공백, 숫자, 구두점)는 런을 바꾸지 않는다. 지금 런의 면에 그 글리프가 있으면 그대로 두고 방향도 앞 런을 따른다
     *          (한글 문장의 공백이 라틴 폰트로 튀어 줄 높이가 흔들리지 않게 하기 위해서다). 방향은 기록만 하고, 눈에 보이는 순서로 뒤집는 것은 배치가 한다.
     */
    struct SW_API TextItemizer
    {
        /** @brief 유니코드 구간 [`_first`, `_last`] 입니다. 블록마다 이름 붙은 상수로 두고 `contains` 로 묻는다. */
        struct CodepointRange
        {
            uint32 _first;
            uint32 _last;

            [[nodiscard]] constexpr bool contains( uint32 codepoint ) const { return _first <= codepoint && codepoint <= _last; }
        };

        /** @brief 강한 RTL 문자인지 확인합니다(U+0590..U+08FF, U+FB1D..U+FDFF, U+FE70..U+FEFF). */
        static bool isStrongRightToLeft( uint32 codepoint );
        /** @brief 중립 또는 약한 문자(공백, ASCII 숫자, 구두점, 기호, 일반 구두점 블록, CJK 기호와 구두점)인지 확인합니다. */
        static bool isNeutral( uint32 codepoint );
        /** @brief 아랍 숫자(U+0660..U+0669, 확장 U+06F0..U+06F9)면 true 입니다. 아랍 문자 범위 안의 약한 문자라 방향을 바꾸지 않는다. */
        [[nodiscard]] static bool isArabicDigit( uint32 codepoint );
        /** @brief 형식 문자(방향 · 폭 없는 이음 · 이체 선택자)이면 true 입니다. 글꼴에 글리프가 없는 것이 정상이라 빠졌다고 알리지 않습니다(`FontSubsystem`). */
        [[nodiscard]] static bool isFormatControl( uint32 codepoint );
        /**
         * @brief 줄 끝 문자(LF · CR)면 true 입니다. 글리프가 없다 — 줄 나누기는 강제 끊기(BreakType::Mandatory)로 쓰고 배치는 그리지 않으므로(`TextLayoutEngine`) 대체 연쇄가 "글리프 없음" 으로 경고하지 않는다.
         * @details 폭 0 문자(`isZeroWidth`)에 넣지 않는다 — 폭 0 문자는 끊기 금지로 분류되어 강제 줄바꿈이 사라진다.
         */
        [[nodiscard]] static bool isLineTerminator( uint32 codepoint );
        /** @brief 폭 없는 문자(형식 문자 `isFormatControl` 과 결합 분음 U+0300..U+036F)인지 확인합니다. */
        static bool isZeroWidth( uint32 codepoint );
        /** @brief 사용자 정의 영역(U+E000..U+F8FF)이면 true 입니다. 아이콘 글꼴의 글자라 읽을 말이 없다(`TextWidget::describeAccessible`). */
        [[nodiscard]] static bool isPrivateUse( uint32 codepoint );

        /**
         * @brief @p text 를 런으로 나눠 @p outListRun 을 채웁니다(앞을 비웁니다). 같은 면과 방향이 이어지면 한 런입니다.
         * @details 런의 `_text` 는 @p text 의 부분이라 @p text 가 사는 동안만 유효하다. 연쇄가 비면 런이 없다.
         *          @p inoutReportedMissing 은 `FontSubsystem::findFaceForCodepoint` 에 그대로 넘긴다.
         */
        static void itemize( FontSubsystem& fontService, const FontFallbackChain& chain, string_view text, vector<ShapingRun>& outListRun,
                             unordered_set<uint32>& inoutReportedMissing );
    };
} // namespace sw
