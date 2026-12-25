#include "pch.h"

#include "Engine/Text/TextItemizer.h"

#include "Core/String/StringUtil.h"

#include "Engine/Text/FontSubsystem.h"

namespace sw
{
    bool TextItemizer::isStrongRightToLeft( uint32 codepoint )
    {
        const bool bHebrewArabicSyriacThaana = 0x0590u <= codepoint && codepoint <= 0x08FFu;
        const bool bPresentationFormsA       = 0xFB1Du <= codepoint && codepoint <= 0xFDFFu;
        const bool bPresentationFormsB       = 0xFE70u <= codepoint && codepoint <= 0xFEFFu;
        return ( bHebrewArabicSyriacThaana || bPresentationFormsA || bPresentationFormsB ) && isArabicDigit( codepoint ) == false;
    }

    bool TextItemizer::isArabicDigit( uint32 codepoint )
    {
        return ( 0x0660u <= codepoint && codepoint <= 0x0669u ) || ( 0x06F0u <= codepoint && codepoint <= 0x06F9u );
    }

    bool TextItemizer::isNeutral( uint32 codepoint )
    {
        if ( CharUtil::isASCII( codepoint ) )
            return CharUtil::isAlpha( codepoint ) == false;
        const bool bLatin1Symbol         = ( 0x00A0u <= codepoint && codepoint <= 0x00BFu ) || codepoint == 0x00D7u || codepoint == 0x00F7u;
        const bool bGeneralPunctuation   = 0x2000u <= codepoint && codepoint <= 0x206Fu;
        const bool bCjkSymbol            = 0x3000u <= codepoint && codepoint <= 0x303Fu;
        const bool bFullwidthPunctuation = ( 0xFF00u <= codepoint && codepoint <= 0xFF20u ) || ( 0xFF3Bu <= codepoint && codepoint <= 0xFF40u ) ||
                                           ( 0xFF5Bu <= codepoint && codepoint <= 0xFF65u );
        return bLatin1Symbol || bGeneralPunctuation || bCjkSymbol || bFullwidthPunctuation || isArabicDigit( codepoint ) || isZeroWidth( codepoint );
    }

    bool TextItemizer::isFormatControl( uint32 codepoint )
    {
        const bool bFormatControl     = 0x200Bu <= codepoint && codepoint <= 0x200Fu;
        const bool bSeparatorEmbed    = 0x2028u <= codepoint && codepoint <= 0x202Eu;
        const bool bVariationSelector = 0xFE00u <= codepoint && codepoint <= 0xFE0Fu;
        return bFormatControl || bSeparatorEmbed || bVariationSelector || codepoint == 0xFEFFu;
    }

    bool TextItemizer::isLineTerminator( uint32 codepoint )
    {
        constexpr uint32 kLineFeed       = 0x0Au;
        constexpr uint32 kCarriageReturn = 0x0Du;
        return codepoint == kLineFeed || codepoint == kCarriageReturn;
    }

    bool TextItemizer::isZeroWidth( uint32 codepoint )
    {
        const bool bCombiningMark = 0x0300u <= codepoint && codepoint <= 0x036Fu;
        return isFormatControl( codepoint ) || bCombiningMark;
    }

    bool TextItemizer::isPrivateUse( uint32 codepoint )
    {
        constexpr uint32 kFirstPrivateUse = 0xE000u;
        constexpr uint32 kLastPrivateUse  = 0xF8FFu;
        return kFirstPrivateUse <= codepoint && codepoint <= kLastPrivateUse;
    }

    void TextItemizer::itemize( FontSubsystem& fontService, const FontFallbackChain& chain, string_view text, vector<ShapingRun>& outListRun )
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
                face              = fontService.findFaceForCodepoint( chain, codepoint, glyphIndex );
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
