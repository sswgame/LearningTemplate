#include "pch.h"

#include "Engine/Platform/Window/Linux/Wayland/WaylandTextPainter.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/SystemFontLocator.h"

namespace sw
{
    namespace
    {
        struct WaylandTextPainterInternal
        {
            static constexpr uint32 kMaxAlpha = 255u;

            /** @brief 윤곽 둘레로 거리값을 담는 픽셀 수입니다(덮임 비율을 구하는 데 1 픽셀이면 된다). */
            static constexpr uint32 kSpreadPx = 2;
            /** @brief SDF 바이트에서 윤곽(거리 0)의 값과 거리 한 칸(spread 픽셀)이 바이트 몇을 움직이는지입니다(`SDFGlyphBitmap`: 128 = 윤곽, 큰 값 = 안쪽). */
            static constexpr float32 kSDFEdgeValue    = 128.0f;
            static constexpr float32 kSDFValueSpan    = 127.0f;
            static constexpr float32 kCoverageMaxByte = 255.0f;
        };
    } // namespace

    WaylandTextPainter::WaylandTextPainter()
        : _pRasterizer{ nullptr }
        , _latinFace{ kInvalidFontFaceID }
        , _fallbackFace{ kInvalidFontFaceID }
        , _kanaFace{ kInvalidFontFaceID }
        , _pixelSize{ 0 }
        , _mapGlyph{}
        , _systemFontLocator{}
    {
    }

    WaylandTextPainter::~WaylandTextPainter()
    {
        if ( _pRasterizer != nullptr )
        {
            if ( _kanaFace != kInvalidFontFaceID )
                _pRasterizer->unloadFace( _kanaFace );
            if ( _fallbackFace != kInvalidFontFaceID )
                _pRasterizer->unloadFace( _fallbackFace );
            if ( _latinFace != kInvalidFontFaceID )
                _pRasterizer->unloadFace( _latinFace );
        }
    }

    FontFaceID WaylandTextPainter::openFirstFace( vector_reference<const string_view> listFileName )
    {
        for ( const string_view fileName : listFileName )
        {
            const AbsolutePath path = _systemFontLocator.findSystemFontFile( fileName );
            if ( path.empty() )
                continue;
            vector<uint8> bytes;
            if ( FileUtil::readFile( path, bytes ).has_value() == false )
                continue;
            const FontFaceID face = _pRasterizer->loadFace( FontFaceBytes{ std::move( bytes ) }, fileName );
            if ( face != kInvalidFontFaceID )
                return face;
        }
        return kInvalidFontFaceID;
    }

    bool WaylandTextPainter::initialize( uint32 pixelSize )
    {
        if ( pixelSize == 0 )
            return false;
        _pRasterizer = IFontRasterizer::createDefault();
        if ( _pRasterizer == nullptr )
        {
            SW_LOG_ERROR_ID( "WaylandTextPainter.WaylandTextFontRasterizer", "Wayland text: the font rasterizer could not start" );
            return false;
        }
        _pixelSize = pixelSize;
        _latinFace = openFirstFace( SystemFontCandidates::kBase );
        if ( _latinFace == kInvalidFontFaceID )
        {
            SW_LOG_ERROR_ID( "WaylandTextPainter.WaylandTextNoLatin", "Wayland text: no Latin font from the system font folders (NotoSans, DejaVuSans, LiberationSans ...) - text is not drawn" );
            return false;
        }
        _fallbackFace = openFirstFace( SystemFontCandidates::kKorean ); // 없으면 그 글자는 건너뛴다
        _kanaFace     = openFirstFace( SystemFontCandidates::kJapanese );
        if ( _fallbackFace == kInvalidFontFaceID && _kanaFace == kInvalidFontFaceID )
            SW_LOG_INFO_ID( "WaylandTextPainter.WaylandTextNoKorean", "Wayland text: no Korean/Japanese font was found - those letters are skipped" );
        return true;
    }

    bool WaylandTextPainter::rasterizeGlyph( uint32 codepoint, const uint32 maxSidePx, Glyph& outGlyph )
    {
        FontFaceID       face       = _latinFace;
        optional<uint32> glyphIndex = _pRasterizer->findGlyphIndex( face, codepoint );
        for ( const FontFaceID fallback : { _fallbackFace, _kanaFace } )
        {
            if ( glyphIndex.has_value() || fallback == kInvalidFontFaceID )
                continue;
            face       = fallback;
            glyphIndex = _pRasterizer->findGlyphIndex( face, codepoint );
        }
        if ( glyphIndex.has_value() == false )
            return false; // 라틴 · 한글 · 가나 글꼴 어디에도 없다
        SDFRasterParams params{};
        params._pixelSize = _pixelSize;
        params._spreadPx  = WaylandTextPainterInternal::kSpreadPx;
        // 시스템 글꼴도 바깥 파일이다 — 그리는 버퍼보다 큰 윤곽은 굽지 않는다(굽기는 넓이만큼 메모리를 잡는다).
        if ( _pRasterizer->findOversizedOutline( face, *glyphIndex, params._pixelSize, params._spreadPx * 2, maxSidePx ).has_value() )
        {
            SW_LOG_WARNING_ID( "WaylandTextPainter.GlyphLargerThanBuffer", "Wayland 글: 코드 포인트 %# 의 윤곽이 그리는 버퍼(한 변 %#)보다 크다 - 그리지 않는다", codepoint, maxSidePx );
            return false;
        }
        SDFGlyphBitmap bitmap{};
        if ( _pRasterizer->rasterizeSDF( face, *glyphIndex, params, bitmap ) == false )
            return false;
        outGlyph._advance = MathUtil::roundToInt<int32>( bitmap._advancePx );
        outGlyph._width   = bitmap._width;
        outGlyph._height  = bitmap._height;
        outGlyph._left    = static_cast<int32>( bitmap._bearingPx._x );
        outGlyph._top     = static_cast<int32>( bitmap._bearingPx._y );
        outGlyph._listCoverage.resize( bitmap._bytes.size() );
        // 거리 d(픽셀, 안쪽 +)는 바이트 128 + 127 * d / spread 다 — 가장자리 픽셀의 덮임 비율은 0.5 + d 를 0 ~ 1 로 자른 값이다.
        const float32 slope = static_cast<float32>( WaylandTextPainterInternal::kSpreadPx ) / WaylandTextPainterInternal::kSDFValueSpan;
        for ( size_t index = 0; index < bitmap._bytes.size(); ++index )
        {
            float32 coverage              = 0.5f + ( static_cast<float32>( bitmap._bytes[index] ) - WaylandTextPainterInternal::kSDFEdgeValue ) * slope;
            coverage                      = coverage < 0.0f ? 0.0f : ( coverage > 1.0f ? 1.0f : coverage );
            outGlyph._listCoverage[index] = MathUtil::roundToInt<uint8>( coverage * WaylandTextPainterInternal::kCoverageMaxByte );
        }
        return true;
    }

    const WaylandTextPainter::Glyph& WaylandTextPainter::getOrCreateGlyph( uint32 codepoint, const uint32 maxSidePx )
    {
        const auto found = _mapGlyph.find( codepoint );
        if ( found != _mapGlyph.end() )
            return found->second;
        Glyph glyph{};
        glyph._bAvailable = rasterizeGlyph( codepoint, maxSidePx, glyph );
        Glyph& slot       = _mapGlyph[codepoint];
        slot              = std::move( glyph );
        return slot;
    }

    int32 WaylandTextPainter::drawText( uint32* pPixels, uint32 width, uint32 height, int32 originX, int32 baselineY, string_view text, uint32 rgb )
    {
        const bool bCannotDraw = pPixels == nullptr || _pRasterizer == nullptr || _latinFace == kInvalidFontFaceID;
        if ( bCannotDraw )
            return 0;
        const int32  targetWidth  = static_cast<int32>( width );
        const int32  targetHeight = static_cast<int32>( height );
        const uint32 foreRed      = ( rgb >> 16 ) & 0xFFu;
        const uint32 foreGreen    = ( rgb >> 8 ) & 0xFFu;
        const uint32 foreBlue     = rgb & 0xFFu;

        int32  penX   = originX;
        size_t offset = 0;
        while ( offset < text.size() )
        {
            const uint32 codepoint = StringUtil::decodeUTF8( text, offset );
            const Glyph& glyph     = getOrCreateGlyph( codepoint, MathUtil::max( width, height ) );
            if ( glyph._bAvailable == false )
                continue; // 글꼴에 없는 글자는 건너뛴다
            const int32 boxLeft = penX + glyph._left;
            const int32 boxTop  = baselineY - glyph._top;
            for ( uint32 row = 0; row < glyph._height; ++row )
            {
                const int32 targetY = boxTop + static_cast<int32>( row );
                if ( targetY < 0 || targetY >= targetHeight )
                    continue;
                uint32* pRow = pPixels + static_cast<size_t>( targetY ) * static_cast<size_t>( width );
                for ( uint32 column = 0; column < glyph._width; ++column )
                {
                    const int32 targetX = boxLeft + static_cast<int32>( column );
                    if ( targetX < 0 || targetX >= targetWidth )
                        continue;
                    const uint32 alpha = glyph._listCoverage[static_cast<size_t>( row ) * glyph._width + column];
                    if ( alpha == 0 )
                        continue;
                    const uint32 back      = pRow[targetX];
                    const uint32 backRed   = ( back >> 16 ) & 0xFFu;
                    const uint32 backGreen = ( back >> 8 ) & 0xFFu;
                    const uint32 backBlue  = back & 0xFFu;
                    const uint32 red       = ( foreRed * alpha + backRed * ( WaylandTextPainterInternal::kMaxAlpha - alpha ) ) / WaylandTextPainterInternal::kMaxAlpha;
                    const uint32 green     = ( foreGreen * alpha + backGreen * ( WaylandTextPainterInternal::kMaxAlpha - alpha ) ) / WaylandTextPainterInternal::kMaxAlpha;
                    const uint32 blue      = ( foreBlue * alpha + backBlue * ( WaylandTextPainterInternal::kMaxAlpha - alpha ) ) / WaylandTextPainterInternal::kMaxAlpha;
                    pRow[targetX]          = ( red << 16 ) | ( green << 8 ) | blue;
                }
            }
            penX += glyph._advance;
        }
        return penX - originX;
    }
} // namespace sw
