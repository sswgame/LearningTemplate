#include "pch.h"

#include "Engine/Text/GlyphCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"

namespace sw
{
    GlyphCache::GlyphCache( IFontRasterizer& rasterizer, GlyphFieldKind kind, const GlyphAtlasLayout& atlasLayout )
        : _rasterizer{ rasterizer }
        , _atlas{ kind, atlasLayout }
        , _mapGlyph{}
        , _rasterParams{}
        , _scratchBitmap{}
        , _listCompactPage{}
        , _listRetainKey{}
        , _retainBytes{}
        , _retainFrameCount{ atlasLayout._retainFrameCount }
        , _rasterBudgetNanoseconds{ 0 }
        , _rasterBudget{}
        , _budgetFrameIndex{ constant::invalid_index::kUint64 }
        , _frameIndex{ 0 }
        , _bCompactRequested{ SW_FALSE }
        , _bAtlasFullWarned{ SW_FALSE }
    {
    }

    void GlyphCache::beginFrame()
    {
        ++_frameIndex;
        // 프레임 첫머리라 이번 프레임에 쓴 글리프가 아직 없다 — 옮겨도 이번 프레임에 이미 그린 사각형이 어긋나지 않는다(UI 는 바뀐 세대를 보고 다시 칠한다).
        if ( _bCompactRequested == SW_TRUE )
        {
            _bCompactRequested = SW_FALSE;
            compactStaleGlyphs( _frameIndex );
        }
    }

    GlyphLookup GlyphCache::getOrCreateGlyph( FontFaceID face, uint32 glyphIndex, uint64 frameIndex )
    {
        const uint64 key  = makeKey( face, glyphIndex );
        const auto   iter = _mapGlyph.find( key );
        if ( iter != _mapGlyph.end() )
        {
            if ( iter->second._bFailed == SW_TRUE )
                return GlyphLookup{ nullptr, GlyphLookupStatus::Failed };
            iter->second._lastUsedFrame = frameIndex;
            if ( iter->second._rect._width > 0 )
                _atlas.markPageUsed( iter->second._rect._page, frameIndex );
            return GlyphLookup{ &iter->second, GlyphLookupStatus::Ready };
        }
        // 이번 프레임에 이미 자리가 없었다 — 압축(다음 `beginFrame`)까지 래스터화해 봐야 버린다.
        if ( _bCompactRequested == SW_TRUE )
            return GlyphLookup{ nullptr, GlyphLookupStatus::Deferred };

        if ( frameIndex != _budgetFrameIndex )
        {
            _budgetFrameIndex = frameIndex;
            _rasterBudget     = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( _rasterBudgetNanoseconds ) );
        }
        if ( _rasterBudget.isExhausted() )
            return GlyphLookup{ nullptr, GlyphLookupStatus::Deferred };

        _rasterBudget.start();
        const GlyphLookup lookup = rasterizeAndAdd( face, glyphIndex, frameIndex );
        _rasterBudget.stop();
        return lookup;
    }

    GlyphLookup GlyphCache::findGlyph( FontFaceID face, uint32 glyphIndex ) const
    {
        const auto iter = _mapGlyph.find( makeKey( face, glyphIndex ) );
        if ( iter == _mapGlyph.end() )
            return GlyphLookup{ nullptr, GlyphLookupStatus::Deferred };
        if ( iter->second._bFailed == SW_TRUE )
            return GlyphLookup{ nullptr, GlyphLookupStatus::Failed };
        return GlyphLookup{ &iter->second, GlyphLookupStatus::Ready };
    }

    GlyphLookup GlyphCache::rasterizeAndAdd( FontFaceID face, uint32 glyphIndex, uint64 frameIndex )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const uint64          key = makeKey( face, glyphIndex );
        // 같은 면 · 글리프 · 래스터 인자로 다시 해도 같은 실패다. 사각형 없는 항목으로 남겨 프레임마다 다시 굽고 경고하지 않게 한다
        // (사각형이 없어 페이지 비우기 · 압축은 건드리지 않고, 면을 닫는 `removeFace` 만 지운다).
        const auto rememberFailure = [this, key]
        {
            CachedGlyph failed{};
            failed._bFailed = SW_TRUE;
            _mapGlyph.emplace( key, failed );
            return GlyphLookup{ nullptr, GlyphLookupStatus::Failed };
        };

        // 글꼴 파일은 바깥 입력(콘텐츠 · 모드 팩)이라 윤곽 상자가 얼마든 클 수 있고, 굽기는 그 넓이만큼 메모리와 시간을 쓴다(MSDF 는 텍셀 × 곡선).
        // 페이지에 들어가지 못할 윤곽은 굽기 전에 거른다. 윤곽 상자 + 거리 폭은 구운 비트맵보다 크지 않으므로(굽기는 화소로 올림한다) 여기서 걸리는 글리프는 아래 검사에서도 걸린다.
        GlyphMetrics metrics{};
        if ( _rasterizer.tryGetGlyphMetrics( face, glyphIndex, metrics ) )
        {
            const float32 margin        = static_cast<float32>( ( _rasterParams._spreadPx + GlyphAtlas::kPadding ) * 2 );
            const float32 pageSize      = static_cast<float32>( _atlas.getPageSize() );
            const float32 outlineWidth  = metrics._size._x * static_cast<float32>( _rasterParams._pixelSize ) + margin;
            const float32 outlineHeight = metrics._size._y * static_cast<float32>( _rasterParams._pixelSize ) + margin;
            const bool    bFitsPage     = outlineWidth <= pageSize && outlineHeight <= pageSize; // NaN(em 이 0 인 깨진 글꼴)은 거짓이다
            if ( bFitsPage == false )
            {
                SW_LOG_WARNING_ID( "GlyphCache.GlyphOutlineLargerThanAtlasPage", "[Text] 면 %# 의 글리프 %# 는 윤곽(%# x %# 래스터 픽셀)이 글리프 아틀라스 페이지(%#)보다 크다 - 굽지 않고 그리지 않는다",
                                   face.getValue(), glyphIndex, outlineWidth, outlineHeight, _atlas.getPageSize() );
                return rememberFailure();
            }
        }

        const bool bRasterized = _atlas.getFieldKind() == GlyphFieldKind::MSDF ? _rasterizer.rasterizeMSDF( face, glyphIndex, _rasterParams, _scratchBitmap )
                                                                               : _rasterizer.rasterizeSDF( face, glyphIndex, _rasterParams, _scratchBitmap );
        if ( bRasterized == false )
            return rememberFailure();
        SW_PROFILE_COUNT( "Text.GlyphsRasterized", 1 );

        CachedGlyph glyph{};
        glyph._bearingPx       = _scratchBitmap._bearingPx;
        glyph._advancePx       = _scratchBitmap._advancePx;
        glyph._atlasGeneration = _atlas.getGeneration();
        glyph._lastUsedFrame   = frameIndex;
        const bool bHasBitmap  = _scratchBitmap._width > 0 && _scratchBitmap._height > 0;
        if ( bHasBitmap )
        {
            const uint32 paddedWidth  = _scratchBitmap._width + GlyphAtlas::kPadding * 2;
            const uint32 paddedHeight = _scratchBitmap._height + GlyphAtlas::kPadding * 2;
            if ( paddedWidth > _atlas.getPageSize() || paddedHeight > _atlas.getPageSize() )
            {
                SW_LOG_WARNING_ID( "GlyphCache.GlyphLargerThanAtlasPage", "[Text] Glyph %# of face %# (%#x%#) is larger than a glyph atlas page (%#) - it is not drawn", glyphIndex, face.getValue(),
                                   _scratchBitmap._width, _scratchBitmap._height, _atlas.getPageSize() );
                return rememberFailure();
            }
            if ( allocateOrEvictStalePage( _scratchBitmap._width, _scratchBitmap._height, frameIndex, glyph._rect ) == false )
            {
                _bCompactRequested = SW_TRUE;
                return GlyphLookup{ nullptr, GlyphLookupStatus::Deferred };
            }
            glyph._atlasGeneration = _atlas.getGeneration();
            _atlas.write( glyph._rect, _scratchBitmap._bytes.data() );
            _atlas.markPageUsed( glyph._rect._page, frameIndex );
        }
        const auto inserted = _mapGlyph.emplace( key, glyph );
        return GlyphLookup{ &inserted.first->second, GlyphLookupStatus::Ready };
    }

    void GlyphCache::removeFace( FontFaceID face )
    {
        ContainerUtil::removeIf( _mapGlyph, [face]( const auto& entry )
        { return FontFaceID{ entry.first >> 32 } == face; } );
    }

    bool GlyphCache::allocateOrEvictStalePage( uint32 width, uint32 height, uint64 frameIndex, GlyphAtlasRect& outRect )
    {
        if ( _atlas.allocate( width, height, outRect ) )
            return true;
        // 페이지의 사용 프레임은 그 페이지 글리프의 가장 늦은 사용이다 — 이보다 이르면 페이지의 모든 글리프가 최근 창 밖이라 통째로 비워도 최근 글리프를 잃지 않는다.
        const uint64           staleBefore = frameIndex > _retainFrameCount ? frameIndex - _retainFrameCount : 0;
        const optional<uint32> stalePage   = _atlas.findOldestEvictablePage( staleBefore );
        if ( stalePage.has_value() == false )
            return false;
        removePage( *stalePage );
        return _atlas.allocate( width, height, outRect );
    }

    bool GlyphCache::isStale( const CachedGlyph& glyph, uint64 frameIndex ) const
    {
        return glyph._lastUsedFrame + _retainFrameCount < frameIndex;
    }

    void GlyphCache::compactStaleGlyphs( uint64 frameIndex )
    {
        // 오래된 글리프가 하나라도 있는 페이지만 비운다 — 나머지 페이지는 업로드도 없다.
        _listCompactPage.assign( _atlas.getPageCount(), SW_FALSE );
        bool bAnyStale = false;
        for ( [[maybe_unused]] const auto& [key, glyph] : _mapGlyph )
        {
            if ( glyph._rect._width > 0 && isStale( glyph, frameIndex ) )
            {
                _listCompactPage[glyph._rect._page] = SW_TRUE;
                bAnyStale                           = true;
            }
        }
        if ( bAnyStale == false )
        {
            if ( _bAtlasFullWarned == SW_FALSE )
            {
                SW_LOG_WARNING_ID( "GlyphCache.GlyphAtlasFullGlyphs",
                                   "[Text] Glyph atlas is full with glyphs used in the last %# frames - new glyphs are deferred. Raise _glyphAtlasMaxPageCount or _glyphAtlasPageSize in the font catalog",
                                   _retainFrameCount );
            }
            _bAtlasFullWarned = SW_TRUE;
            return;
        }
        _bAtlasFullWarned = SW_FALSE;

        _listRetainKey.clear();
        _retainBytes.clear();
        const auto isOnCompactPage = [this]( const CachedGlyph& glyph )
        { return glyph._rect._width > 0 && _listCompactPage[glyph._rect._page] == SW_TRUE; };
        ContainerUtil::removeIf( _mapGlyph, [this, frameIndex, &isOnCompactPage]( const auto& entry )
        { return isOnCompactPage( entry.second ) && isStale( entry.second, frameIndex ); } );
        for ( const auto& [key, glyph] : _mapGlyph )
        {
            if ( isOnCompactPage( glyph ) )
                _listRetainKey.push_back( key );
        }
        // 표 순서는 결정적이지 않다 — 높이 큰 것부터, 같으면 키 순으로 다시 잡는다(스카이라인이 덜 조각나고 결과가 기계마다 같다).
        VectorUtil::sort( _listRetainKey, [this]( uint64 a, uint64 b )
        {
            const uint16 heightA = _mapGlyph.find( a )->second._rect._height;
            const uint16 heightB = _mapGlyph.find( b )->second._rect._height;
            return heightA != heightB ? heightA > heightB : a < b;
        } );
        const size_t texelBytes = _atlas.getBytesPerTexel();
        for ( const uint64 key : _listRetainKey )
        {
            const GlyphAtlasRect& rect   = _mapGlyph.find( key )->second._rect;
            const size_t          offset = _retainBytes.size();
            _retainBytes.resize( offset + static_cast<size_t>( rect._width ) * rect._height * texelBytes );
            _atlas.read( rect, _retainBytes.data() + offset );
        }
        for ( uint32 page = 0; page < static_cast<uint32>( _listCompactPage.size() ); ++page )
        {
            if ( _listCompactPage[page] == SW_TRUE )
                _atlas.clearPage( page );
        }

        size_t offset = 0;
        for ( const uint64 key : _listRetainKey )
        {
            CachedGlyph&   glyph     = _mapGlyph.find( key )->second;
            const size_t   byteCount = static_cast<size_t>( glyph._rect._width ) * glyph._rect._height * texelBytes;
            const uint8*   pBytes    = _retainBytes.data() + offset;
            GlyphAtlasRect moved{};
            offset += byteCount;
            if ( _atlas.allocate( glyph._rect._width, glyph._rect._height, moved ) == false )
            {
                _mapGlyph.erase( key ); // 다시 잡은 자리가 앞보다 덜 촘촘하다 — 프레임 첫머리라 이번 프레임 글리프가 아니고, 다음 조회가 다시 래스터화한다
                continue;
            }
            _atlas.write( moved, pBytes ); // 다시 래스터화하지 않고 바이트를 옮긴다 — 업로드는 비운 페이지 전체나 새 자리의 구간으로 나간다
            _atlas.markPageUsed( moved._page, glyph._lastUsedFrame );
            glyph._rect            = moved;
            glyph._atlasGeneration = _atlas.getGeneration();
            SW_PROFILE_COUNT( "Text.GlyphsRelocated", 1 );
        }
    }

    void GlyphCache::removePage( uint32 page )
    {
        ContainerUtil::removeIf( _mapGlyph, [page]( const auto& entry )
        { return entry.second._rect._width > 0 && entry.second._rect._page == page; } );
        _atlas.clearPage( page );
    }
} // namespace sw
