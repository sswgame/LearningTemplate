/**
 * @file SimpleTextBidi.cpp
 * @brief 복합 문자를 켜지 않은 빌드의 두 몸통입니다. 양방향 수준(`TextBidi::resolveLevels`, UAX #9 단순 버전 — 지원 범위는 `TextBidi.h`)과 기본 셰이퍼 고르기를 정의합니다.
 * @details 복합 문자 빌드(`SW_ENABLE_COMPLEX_TEXT`)는 이 파일 대신 `Backend/SheenBidiTextBidi.cpp` · `Backend/HarfBuzzTextShaper.cpp` 를 짓는다(고르는 곳은 `Source/Engine/CMakeLists.txt`).
 */
#include "pch.h"

#include "Core/Base/CharUtil.h"

#include "Engine/Text/ITextShaper.h"
#include "Engine/Text/Localization/PseudoLocalizer.h"
#include "Engine/Text/TextBidi.h"
#include "Engine/Text/TextItemizer.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        struct SimpleTextBidiInternal
        {
            static constexpr uint32 kParagraphSeparator = 0x2029u; ///< U+2029 PARAGRAPH SEPARATOR

            /** @brief LRO 는 덮어쓰기(왼쪽에서 오른쪽)의 시작입니다. RLO 와 PDF 는 의사 로컬라이저의 것을 씁니다. */
            static constexpr uint32 kLeftToRightOverride = 0x202D;

            /** @brief 단순 버전의 양방향 분류입니다(UAX #9 의 L, R, EN/AN, NI, BN, B). */
            ENUM()
            enum class BidiClass : uint8
            {
                Left,      ///< 강한 왼쪽에서 오른쪽입니다.
                Right,     ///< 강한 오른쪽에서 왼쪽입니다.
                Number,    ///< 숫자입니다(유럽 숫자와 아랍 숫자를 가르지 않습니다).
                Neutral,   ///< 공백, 구두점, 기호입니다.
                Boundary,  ///< 폭 없는 문자와 방향 제어입니다(앞 글자의 수준을 따릅니다).
                Separator, ///< 단락 구분(문단 수준, 앞뒤를 끊는다)
            };

            static bool isParagraphSeparator( uint32 codepoint ) { return codepoint == '\n' || codepoint == '\r' || codepoint == kParagraphSeparator; }

            static BidiClass classify( uint32 codepoint )
            {
                if ( isParagraphSeparator( codepoint ) )
                    return BidiClass::Separator;
                if ( TextItemizer::isZeroWidth( codepoint ) )
                    return BidiClass::Boundary;
                if ( CharUtil::isDigit( codepoint ) || TextItemizer::isArabicDigit( codepoint ) )
                    return BidiClass::Number;
                if ( TextItemizer::isStrongRightToLeft( codepoint ) )
                    return BidiClass::Right;
                if ( TextItemizer::isNeutral( codepoint ) )
                    return BidiClass::Neutral;
                return BidiClass::Left;
            }

            /** @brief 중립 판정에서 보는 강한 방향입니다. 숫자는 R 처럼 봅니다(N1). L 이면 false 입니다. */
            static bool isRightForNeutrals( BidiClass bidiClass ) { return bidiClass == BidiClass::Right || bidiClass == BidiClass::Number; }

            static bool isStrongOrNumber( BidiClass bidiClass )
            {
                return bidiClass == BidiClass::Left || bidiClass == BidiClass::Right || bidiClass == BidiClass::Number;
            }

            /** @brief 해석이 끝난 분류의 수준입니다(I1, I2). */
            static uint8 computeLevel( BidiClass bidiClass, uint8 paragraphLevel )
            {
                const bool bRightParagraph = TextBidi::isRightToLeftLevel( paragraphLevel );
                switch ( bidiClass )
                {
                    case BidiClass::Left:
                        return bRightParagraph ? 2 : 0;
                    case BidiClass::Right:
                        return 1;
                    case BidiClass::Number:
                        return 2;
                    case BidiClass::Neutral:
                    case BidiClass::Boundary:
                    case BidiClass::Separator:
                        return paragraphLevel;
                }
                return paragraphLevel;
            }
        };
    } // namespace

    unique_ptr<ITextShaper> ITextShaper::createDefault()
    {
        return createSimple();
    }

    void TextBidi::resolveLevels( const vector<uint32>& listCodepoint, TextDirection paragraphDirection, vector<uint8>& outListLevel )
    {
        using Internal          = SimpleTextBidiInternal;
        using BidiClass         = Internal::BidiClass;
        const size_t count      = listCodepoint.size();
        const uint8  paragraph  = TextBidi::getParagraphLevel( paragraphDirection );
        const bool   bRightPara = TextBidi::isRightToLeftLevel( paragraph );
        outListLevel.assign( count, paragraph );

        // 1) 분류 + 덮어쓰기 한 겹(X4, X5 의 단순 버전) + W7(앞 강한 문자가 L 인 숫자는 L). 단락 구분에서 상태를 되돌린다.
        vector<BidiClass> listClass( count, BidiClass::Neutral );
        BidiClass         overrideClass = BidiClass::Neutral; // Neutral 이면 덮어쓰기 없음
        bool              bPreviousLeft = bRightPara == false;
        for ( size_t index = 0; index < count; ++index )
        {
            const uint32 codepoint = listCodepoint[index];
            BidiClass    bidiClass = Internal::classify( codepoint );
            if ( codepoint == PseudoLocalizer::kRightToLeftOverride )
                overrideClass = BidiClass::Right;
            else if ( codepoint == Internal::kLeftToRightOverride )
                overrideClass = BidiClass::Left;
            else if ( codepoint == PseudoLocalizer::kPopDirectionalFormat )
                overrideClass = BidiClass::Neutral;

            if ( bidiClass == BidiClass::Separator )
            {
                overrideClass = BidiClass::Neutral;
                bPreviousLeft = bRightPara == false;
            }
            else if ( bidiClass != BidiClass::Boundary && overrideClass != BidiClass::Neutral )
            {
                bidiClass = overrideClass;
            }

            if ( bidiClass == BidiClass::Left || bidiClass == BidiClass::Right )
                bPreviousLeft = bidiClass == BidiClass::Left;
            else if ( bidiClass == BidiClass::Number && bPreviousLeft )
                bidiClass = BidiClass::Left;
            listClass[index] = bidiClass;
        }

        // 2) 중립 구간(N1, N2): 앞뒤 강한 방향(숫자는 R, 단락 끝과 텍스트 끝은 문단 방향)이 같으면 그 방향, 다르면 문단 방향이다. 폭 없는 문자는 구간을 끊지 않는다.
        size_t index = 0;
        while ( index < count )
        {
            if ( listClass[index] != BidiClass::Neutral )
            {
                ++index;
                continue;
            }
            const size_t runStart = index;
            while ( index < count )
            {
                const bool bNeutral = listClass[index] == BidiClass::Neutral || listClass[index] == BidiClass::Boundary;
                if ( bNeutral == false )
                    break;
                ++index;
            }
            bool bBeforeRight = bRightPara;
            for ( size_t before = runStart; before > 0; --before )
            {
                const BidiClass previous = listClass[before - 1];
                if ( previous == BidiClass::Separator )
                    break;
                if ( Internal::isStrongOrNumber( previous ) )
                {
                    bBeforeRight = Internal::isRightForNeutrals( previous );
                    break;
                }
            }
            const bool      bAfterRight = index < count && Internal::isStrongOrNumber( listClass[index] ) ? Internal::isRightForNeutrals( listClass[index] ) : bRightPara;
            const BidiClass resolved    = bBeforeRight == bAfterRight ? ( bBeforeRight ? BidiClass::Right : BidiClass::Left )
                                                                      : ( bRightPara ? BidiClass::Right : BidiClass::Left );
            for ( size_t neutral = runStart; neutral < index; ++neutral )
            {
                if ( listClass[neutral] == BidiClass::Neutral )
                    listClass[neutral] = resolved;
            }
        }

        // 3) 수준(I1, I2). 폭 없는 문자는 앞 글자의 수준이다(X9 로 지운 것과 같은 효과).
        for ( size_t position = 0; position < count; ++position )
        {
            const BidiClass bidiClass = listClass[position];
            if ( bidiClass == BidiClass::Boundary )
                outListLevel[position] = position > 0 && listClass[position - 1] != BidiClass::Separator ? outListLevel[position - 1] : paragraph;
            else
                outListLevel[position] = Internal::computeLevel( bidiClass, paragraph );
        }
    }
} // namespace sw

#include "SimpleTextBidi.cpp.gen.inl"
