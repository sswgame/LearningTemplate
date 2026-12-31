#include "pch.h"

#include "Engine/Text/TextItemizer.h"

#include "Core/String/StringUtil.h"

#include "Engine/Text/FontSubsystem.h"

namespace sw
{
    namespace
    {
        constexpr TextItemizer::CodepointRange kHebrewArabicSyriacThaana{ 0x0590u, 0x08FFu }; ///< 유니코드 블록의 구간(표준 값)
        constexpr TextItemizer::CodepointRange kPresentationFormsA{ 0xFB1Du, 0xFDFFu };
        constexpr TextItemizer::CodepointRange kPresentationFormsB{ 0xFE70u, 0xFEFFu };
        constexpr TextItemizer::CodepointRange kArabicDigit{ 0x0660u, 0x0669u };
        constexpr TextItemizer::CodepointRange kExtendedArabicDigit{ 0x06F0u, 0x06F9u };
        constexpr TextItemizer::CodepointRange kLatin1Symbol{ 0x00A0u, 0x00BFu };
        constexpr uint32                       kMultiplySign = 0x00D7u; ///< ×
        constexpr uint32                       kDivideSign   = 0x00F7u; ///< ÷
        constexpr TextItemizer::CodepointRange kGeneralPunctuation{ 0x2000u, 0x206Fu };
        constexpr TextItemizer::CodepointRange kCjkSymbol{ 0x3000u, 0x303Fu };
        constexpr TextItemizer::CodepointRange kFullwidthPunctuationLow{ 0xFF00u, 0xFF20u }; ///< 전각 구두점 — 사이의 전각 영문자 · 숫자는 뺀다
        constexpr TextItemizer::CodepointRange kFullwidthPunctuationMiddle{ 0xFF3Bu, 0xFF40u };
        constexpr TextItemizer::CodepointRange kFullwidthPunctuationHigh{ 0xFF5Bu, 0xFF65u };
        constexpr TextItemizer::CodepointRange kFormatControl{ 0x200Bu, 0x200Fu };  ///< 폭 없는 공백 · 결합자 · 방향 표시
        constexpr TextItemizer::CodepointRange kSeparatorEmbed{ 0x2028u, 0x202Eu }; ///< 줄 · 단락 구분과 방향 끼워 넣기 · 덮어쓰기
        constexpr TextItemizer::CodepointRange kVariationSelector{ 0xFE00u, 0xFE0Fu };
        constexpr uint32                       kByteOrderMark = 0xFEFFu; ///< 폭 없는 줄 바꿈 없는 공백(BOM)
        constexpr TextItemizer::CodepointRange kCombiningMark{ 0x0300u, 0x036Fu };
    } // namespace

    bool TextItemizer::isStrongRightToLeft( uint32 codepoint )
    {
        const bool bHebrewArabicSyriacThaana = kHebrewArabicSyriacThaana.contains( codepoint );
        const bool bPresentationFormsA       = kPresentationFormsA.contains( codepoint );
        const bool bPresentationFormsB       = kPresentationFormsB.contains( codepoint );
        return ( bHebrewArabicSyriacThaana || bPresentationFormsA || bPresentationFormsB ) && isArabicDigit( codepoint ) == false;
    }

    bool TextItemizer::isArabicDigit( uint32 codepoint )
    {
        return kArabicDigit.contains( codepoint ) || kExtendedArabicDigit.contains( codepoint );
    }

    bool TextItemizer::isNeutral( uint32 codepoint )
    {
        if ( CharUtil::isASCII( codepoint ) )
            return CharUtil::isAlpha( codepoint ) == false;
        const bool bLatin1Symbol         = kLatin1Symbol.contains( codepoint ) || codepoint == kMultiplySign || codepoint == kDivideSign;
        const bool bGeneralPunctuation   = kGeneralPunctuation.contains( codepoint );
        const bool bCjkSymbol            = kCjkSymbol.contains( codepoint );
        const bool bFullwidthPunctuation = kFullwidthPunctuationLow.contains( codepoint ) || kFullwidthPunctuationMiddle.contains( codepoint ) ||
                                           kFullwidthPunctuationHigh.contains( codepoint );
        return bLatin1Symbol || bGeneralPunctuation || bCjkSymbol || bFullwidthPunctuation || isArabicDigit( codepoint ) || isZeroWidth( codepoint );
    }

    bool TextItemizer::isFormatControl( uint32 codepoint )
    {
        const bool bFormatControl     = kFormatControl.contains( codepoint );
        const bool bSeparatorEmbed    = kSeparatorEmbed.contains( codepoint );
        const bool bVariationSelector = kVariationSelector.contains( codepoint );
        return bFormatControl || bSeparatorEmbed || bVariationSelector || codepoint == kByteOrderMark;
    }

    bool TextItemizer::isLineTerminator( uint32 codepoint )
    {
        constexpr uint32 kLineFeed       = 0x0Au;
        constexpr uint32 kCarriageReturn = 0x0Du;
        return codepoint == kLineFeed || codepoint == kCarriageReturn;
    }

    bool TextItemizer::isZeroWidth( uint32 codepoint )
    {
        const bool bCombiningMark = kCombiningMark.contains( codepoint );
        return isFormatControl( codepoint ) || bCombiningMark;
    }

    bool TextItemizer::isPrivateUse( uint32 codepoint )
    {
        constexpr uint32 kFirstPrivateUse = 0xE000u;
        constexpr uint32 kLastPrivateUse  = 0xF8FFu;
        return kFirstPrivateUse <= codepoint && codepoint <= kLastPrivateUse;
    }

    void TextItemizer::itemize( FontSubsystem& fontService, const FontFallbackChain& chain, string_view text, vector<ShapingRun>& outListRun,
                                unordered_set<uint32>& inoutReportedMissing )
    {
        outListRun.clear();
        if ( chain._faceCount == 0 )
            return;
        IFontRasterizer& rasterizer = fontService.getRasterizer();
        bool             bHasRun    = false;
        ShapingRun       current{};
        size_t           offset = 0;
        while ( offset < text.size() )
        {
            const size_t  start     = offset;
            const uint32  codepoint = StringUtil::decodeUTF8( text, offset );
            FontFaceID    face      = kInvalidFontFaceID;
            TextDirection direction = bHasRun ? current._direction : TextDirection::LeftToRight;
            const bool    bNeutral  = isNeutral( codepoint );
            if ( bNeutral && bHasRun )
            {
                // 중립 문자는 지금 런을 이어 간다. 그 면에 글리프가 있거나 폭이 없으면 면도 그대로 둔다.
                const bool bCurrentFaceHasIt = isZeroWidth( codepoint ) || rasterizer.findGlyphIndex( current._face, codepoint ).has_value();
                if ( bCurrentFaceHasIt )
                    face = current._face;
            }
            if ( face == kInvalidFontFaceID )
            {
                uint32 glyphIndex = 0;
                face              = fontService.findFaceForCodepoint( chain, codepoint, glyphIndex, inoutReportedMissing );
            }
            if ( bNeutral == false )
                direction = isStrongRightToLeft( codepoint ) ? TextDirection::RightToLeft : TextDirection::LeftToRight;

            const bool bContinues = bHasRun && face == current._face && direction == current._direction;
            if ( bContinues )
            {
                current._text = text.substr( current._byteOffset, offset - current._byteOffset );
                continue;
            }
            if ( bHasRun )
                outListRun.push_back( current );
            current._byteOffset = static_cast<uint32>( start );
            current._text       = text.substr( start, offset - start );
            current._face       = face;
            current._direction  = direction;
            bHasRun             = true;
        }
        if ( bHasRun )
            outListRun.push_back( current );
    }
} // namespace sw
