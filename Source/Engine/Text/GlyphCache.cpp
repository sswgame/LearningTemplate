#include "pch.h"

#include "Engine/Text/GlyphCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"

namespace sw
{
    /** @brief 함께 굽는 글리프 묶음입니다. 태스크를 낸 뒤 태스크 그룹이 끝날 때까지는 워커만 만진다. */
    struct GlyphCache::RasterBatch
    {
        /** @brief 굽는 글리프 하나입니다. 윤곽은 캐시를 쓰는 스레드가 채우고, 비트맵과 결과는 그 칸을 맡은 워커 하나만 쓴다. */
        struct Glyph
        {
            uint64                    _key{ 0 };
            unique_ptr<IGlyphOutline> _outline{}; ///< 읽지 못했거나 페이지보다 크면 없습니다.
            SDFGlyphBitmap            _bitmap{};
            bool                      _bRasterized{ false };

            void rasterize() { _bRasterized = _outline != nullptr && _outline->rasterize( _bitmap ); }

            /** @brief 배경 태스크의 몸입니다. */
            void rasterizeInBackground()
            {
                SW_PROFILE_SCOPE( "Job.Text.RasterizeGlyphs" );
                const ScopedMemoryTag memoryScope{ kMemoryTag };
                rasterize();
            }
        };

        vector<Glyph>   _listGlyph{};
        TaskGroupHandle _taskGroup{};      ///< 굽는 태스크들입니다. 부른 스레드가 구웠으면 비어 있다.
        uint32          _storedCount{ 0 }; ///< 앞에서부터 아틀라스 · 표에 넣은 글리프 수입니다. 프레임 상한에 걸리면 다음 `beginFrame` 이 여기서 잇는다.
    };

    GlyphCache::GlyphCache( IFontRasterizer& rasterizer, GlyphFieldType type, const GlyphAtlasLayout& atlasLayout )
        : _rasterizer{ rasterizer }
        , _atlas{ type, atlasLayout }
        , _mapGlyph{}
        , _rasterParams{}
        , _listStaleTexelCount{}
        , _listRetainKey{}
        , _retainBytes{}
        , _rasterBudgetNanoseconds{ 0 }
        , _rasterBudget{}
        , _budgetFrameIndex{ constant::InvalidIndex::kUint64 }
        , _frameIndex{ 0 }
        , _pPreparedBatch{}
        , _listRasterBatch{}
        , _uniquePending{}
        , _uploadLimit{}
        , _retainFrameCount{ atlasLayout._retainFrameCount }
        , _bCompactRequested{ SW_FALSE }
        , _bAtlasFullWarned{ SW_FALSE }
    {
    }

    GlyphCache::~GlyphCache()
    {
        waitRasterize(); // 태스크가 묶음을 쓴다
    }

    void GlyphCache::waitRasterize() const
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return; // 작업 풀이 없으면 태스크도 없다
        for ( const unique_ptr<RasterBatch>& batch : _listRasterBatch )
        {
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( batch->_taskGroup, "GlyphRasterize" );
        }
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
        launchPreparedBatch();
        storeFinishedBatches();
    }

    void GlyphCache::launchPreparedBatch()
    {
        if ( _pPreparedBatch == nullptr )
            return;
        TaskSubsystem* const pTasks = findRasterizeTasks();
        if ( pTasks != nullptr )
        {
            // 글리프마다 태스크 하나이고 앞 글리프 뒤에 돈다. 묶음을 태스크 하나로 내면 `waitTaskGroup` 으로 기다리는 워커나 `waitAll` 을 부른 스레드(둘 다 Low 줄도 돕는다)가 묶음을 통째로 집어 40 ms 넘게 묶인다.
            // 잇지 않으면 1 ms 를 넘는 굽기가 워커를 모두 묶어 프레임의 병렬 일이 그만큼 기다린다.
            TaskHandle previous{};
            for ( RasterBatch::Glyph& glyph : _pPreparedBatch->_listGlyph )
            {
                TaskHandle task = pTasks->emplaceTask( "GlyphRasterize", SW_DELEGATE_METHOD( TaskDelegate, &RasterBatch::Glyph::rasterizeInBackground, &glyph ) );
                if ( task.isValid() == false )
                    break; // 종료 중이다
                task.setPriority( Priority::Low );
                if ( previous.isValid() )
                    (void)task.runAfter( previous ); // 잇지 못해도 윤곽은 서로 독립이라 결과가 같다
                pTasks->addToTaskGroup( _pPreparedBatch->_taskGroup, task, "GlyphRasterize" );
                task.submit();
                previous = std::move( task );
            }
        }
        _listRasterBatch.push_back( std::move( _pPreparedBatch ) );
    }

    void GlyphCache::storeFinishedBatches()
    {
        uint32 uploadCount = _uploadLimit.getMaxCount();
        VectorUtil::removeIf( _listRasterBatch, [this, &uploadCount]( const unique_ptr<RasterBatch>& batch )
        {
            if ( batch->_taskGroup.isValid() && engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().isTaskGroupComplete( batch->_taskGroup ) == false )
                return false;
            if ( storeBatch( *batch, _frameIndex, uploadCount ) == false )
                return false;
            for ( const RasterBatch::Glyph& glyph : batch->_listGlyph )
            {
                _uniquePending.erase( glyph._key );
            }
            return true;
        } );
    }

    TaskSubsystem* GlyphCache::findRasterizeTasks()
    {
        TaskSubsystem* const pTasks = EngineThreadAccess::findTaskPool();
        return pTasks != nullptr && pTasks->getWorkerCount() > 0 ? pTasks : nullptr;
    }

    GlyphCache::Lookup GlyphCache::getOrCreateGlyph( FontFaceID face, uint32 glyphIndex, uint64 frameIndex )
    {
        const uint64             key    = makeKey( face, glyphIndex );
        const CachedGlyph* const pGlyph = markUsed( key, frameIndex );
        if ( pGlyph != nullptr )
            return makeLookup( *pGlyph );
        createMissing( span<const uint64>{ &key, 1 }, frameIndex );
        return findGlyph( face, glyphIndex );
    }

    void GlyphCache::createGlyphs( span<const Request> listRequest, uint64 frameIndex, vector<const CachedGlyph*>& outListGlyph )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        outListGlyph.clear();
        outListGlyph.reserve( listRequest.size() );
        vector<uint64>        listMissing;
        unordered_set<uint64> uniqueMissing;
        for ( const Request& request : listRequest )
        {
            const uint64             key    = makeKey( request._face, request._glyphIndex );
            const CachedGlyph* const pGlyph = markUsed( key, frameIndex );
            outListGlyph.push_back( pGlyph );
            if ( pGlyph == nullptr && uniqueMissing.insert( key ).second )
                listMissing.push_back( key );
        }
        if ( listMissing.empty() )
            return;
        createMissing( span<const uint64>{ listMissing.data(), listMissing.size() }, frameIndex );
        // 표가 자라면 앞에서 찾은 줄도 옮겨진다 — 모두 다시 찾는다.
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            outListGlyph[index] = findEntry( makeKey( listRequest[index]._face, listRequest[index]._glyphIndex ) );
        }
    }

    const CachedGlyph* GlyphCache::findEntry( uint64 key ) const
    {
        const auto iter = _mapGlyph.find( key );
        return iter != _mapGlyph.end() ? &iter->second : nullptr;
    }

    GlyphCache::Lookup GlyphCache::findGlyph( FontFaceID face, uint32 glyphIndex ) const
    {
        const CachedGlyph* const pGlyph = findEntry( makeKey( face, glyphIndex ) );
        return pGlyph != nullptr ? makeLookup( *pGlyph ) : Lookup{ nullptr, GlyphLookupStatus::Deferred };
    }

    GlyphCache::Lookup GlyphCache::makeLookup( const CachedGlyph& glyph )
    {
        return glyph._bFailed == SW_TRUE ? Lookup{ nullptr, GlyphLookupStatus::Failed } : Lookup{ &glyph, GlyphLookupStatus::Ready };
    }

    const CachedGlyph* GlyphCache::markUsed( uint64 key, uint64 frameIndex )
    {
        const auto iter = _mapGlyph.find( key );
        if ( iter == _mapGlyph.end() )
            return nullptr;
        CachedGlyph& glyph   = iter->second;
        glyph._lastUsedFrame = frameIndex;
        if ( glyph._rect._width > 0 )
            _atlas.markPageUsed( glyph._rect._page, frameIndex );
        return &glyph;
    }

    void GlyphCache::createMissing( span<const uint64> listKey, uint64 frameIndex )
    {
        // 이번 프레임에 이미 자리가 없었으면 압축(다음 `beginFrame`)까지 래스터화해 봐야 버린다.
        if ( listKey.empty() || _bCompactRequested == SW_TRUE )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( frameIndex != _budgetFrameIndex )
        {
            _budgetFrameIndex = frameIndex;
            _rasterBudget     = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( _rasterBudgetNanoseconds ) );
        }
        if ( _rasterBudget.isUnlimited() )
            rasterizeNow( listKey, frameIndex );
        else
            prepareRasterize( listKey );
    }

    void GlyphCache::rasterizeNow( span<const uint64> listKey, uint64 frameIndex )
    {
        RasterBatch batch{};
        batch._listGlyph.resize( listKey.size() );
        for ( size_t index = 0; index < listKey.size(); ++index )
        {
            batch._listGlyph[index]._key     = listKey[index];
            batch._listGlyph[index]._outline = loadOutline( listKey[index] );
        }
        // 본문은 제 칸의 윤곽을 읽고 제 칸에만 쓴다. 아틀라스와 표는 끝난 뒤 목록 순서로 고친다.
        EngineThreadAccess::parallelFor( span<RasterBatch::Glyph>( batch._listGlyph ), ParallelSchedule::byCost(), []( uint32 /*index*/, RasterBatch::Glyph& glyph )
        { glyph.rasterize(); } );
        uint32 uploadCount = FrameCountLimit{}.getMaxCount(); // 이 프레임이 바로 쓴다
        (void)storeBatch( batch, frameIndex, uploadCount );   // 상한이 없어 남지 않는다
    }

    void GlyphCache::prepareRasterize( span<const uint64> listKey )
    {
        const bool bHasWorker = findRasterizeTasks() != nullptr;
        for ( const uint64 key : listKey )
        {
            if ( _rasterBudget.isExhausted() )
                return;
            if ( ContainerUtil::contains( _uniquePending, key ) )
                continue;
            _rasterBudget.start();
            RasterBatch::Glyph glyph{};
            glyph._key     = key;
            glyph._outline = loadOutline( key );
            if ( glyph._outline == nullptr )
            {
                rememberFailure( key );
            }
            else
            {
                if ( bHasWorker == false )
                    glyph.rasterize(); // 맡길 워커가 없다 — 굽는 시간도 예산에 센다
                if ( _pPreparedBatch == nullptr )
                    _pPreparedBatch = make_unique<RasterBatch>();
                _pPreparedBatch->_listGlyph.push_back( std::move( glyph ) );
                _uniquePending.insert( key );
            }
            _rasterBudget.stop();
        }
    }

    unique_ptr<IGlyphOutline> GlyphCache::loadOutline( uint64 key )
    {
        const FontFaceID face{ static_cast<uint32>( key >> 32 ) };
        const uint32     glyphIndex = static_cast<uint32>( key );
        const uint32     margin     = ( _rasterParams._spreadPx + GlyphAtlas::kPadding ) * 2;
        // 페이지에 들어가지 못할 윤곽은 굽기 전에 거른다. 윤곽 상자 + 거리 폭은 구운 비트맵보다 크지 않으므로(굽기는 화소로 올림한다) 여기서 걸리는 글리프는 `addRasterized` 의 검사에서도 걸린다.
        const optional<float2> oversized = _rasterizer.findOversizedOutline( face, glyphIndex, _rasterParams._pixelSize, margin, _atlas.getPageSize() );
        if ( oversized.has_value() )
        {
            SW_LOG_WARNING_ID( "GlyphCache.GlyphOutlineLargerThanAtlasPage", "[Text] 면 %# 의 글리프 %# 는 윤곽(%# x %# 래스터 픽셀)이 글리프 아틀라스 페이지(%#)보다 크다 - 굽지 않고 그리지 않는다",
                               face.getValue(), glyphIndex, oversized->_x, oversized->_y, _atlas.getPageSize() );
            return nullptr;
        }
        return _rasterizer.loadOutline( face, glyphIndex, _atlas.getFieldType(), _rasterParams );
    }

    bool GlyphCache::storeBatch( RasterBatch& batch, uint64 frameIndex, uint32& inoutUploadCount )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        for ( ; batch._storedCount < batch._listGlyph.size(); ++batch._storedCount )
        {
            const RasterBatch::Glyph& glyph = batch._listGlyph[batch._storedCount];
            if ( ContainerUtil::contains( _mapGlyph, glyph._key ) )
                continue; // 굽는 사이에 예산이 풀려(결정적 실행) 그 자리에서 만들었다
            if ( glyph._bRasterized == false )
            {
                rememberFailure( glyph._key );
                continue;
            }
            if ( inoutUploadCount == 0 )
                return false;
            --inoutUploadCount;
            SW_PROFILE_COUNT( "Text.GlyphsRasterized", 1 );
            if ( addRasterized( glyph._key, glyph._bitmap, frameIndex ) == false )
            {
                _bCompactRequested = SW_TRUE;
                return true; // 남은 글리프는 버린다. 압축 뒤의 조회가 다시 굽는다
            }
        }
        return true;
    }

    bool GlyphCache::addRasterized( uint64 key, const SDFGlyphBitmap& bitmap, uint64 frameIndex )
    {
        CachedGlyph glyph{};
        glyph._bearingPx       = bitmap._bearingPx;
        glyph._advancePx       = bitmap._advancePx;
        glyph._atlasGeneration = _atlas.getGeneration();
        glyph._lastUsedFrame   = frameIndex;
        const bool bHasBitmap  = bitmap._width > 0 && bitmap._height > 0;
        if ( bHasBitmap )
        {
            const uint32 paddedWidth  = bitmap._width + GlyphAtlas::kPadding * 2;
            const uint32 paddedHeight = bitmap._height + GlyphAtlas::kPadding * 2;
            if ( paddedWidth > _atlas.getPageSize() || paddedHeight > _atlas.getPageSize() )
            {
                SW_LOG_WARNING_ID( "GlyphCache.GlyphLargerThanAtlasPage", "[Text] Glyph %# of face %# (%#x%#) is larger than a glyph atlas page (%#) - it is not drawn", static_cast<uint32>( key ),
                                   static_cast<uint32>( key >> 32 ), bitmap._width, bitmap._height, _atlas.getPageSize() );
                rememberFailure( key );
                return true;
            }
            if ( allocateOrEvictStalePage( bitmap._width, bitmap._height, frameIndex, glyph._rect ) == false )
                return false;
            glyph._atlasGeneration = _atlas.getGeneration();
            _atlas.write( glyph._rect, bitmap._bytes.data() );
            _atlas.markPageUsed( glyph._rect._page, frameIndex );
        }
        _mapGlyph.emplace( key, glyph );
        return true;
    }

    void GlyphCache::rememberFailure( uint64 key )
    {
        CachedGlyph failed{};
        failed._bFailed = SW_TRUE;
        _mapGlyph.emplace( key, failed );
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
        // 버릴 텍셀이 가장 많은 페이지 하나만 비운다. 비운 페이지는 통째로 다시 올라가(SDF 1 MB · MSDF 4 MB 를 게임 스레드가 복사하고 렌더 스레드가 올린다)
        // 모두 비우면 한 프레임에 페이지 수만큼 든다. 자리가 또 모자라면 다음 압축이 다음 페이지를 비운다.
        _listStaleTexelCount.assign( _atlas.getPageCount(), 0u );
        for ( [[maybe_unused]] const auto& [key, glyph] : _mapGlyph )
        {
            if ( glyph._rect._width > 0 && isStale( glyph, frameIndex ) )
                _listStaleTexelCount[glyph._rect._page] += static_cast<uint32>( glyph._rect._width ) * glyph._rect._height;
        }
        uint32 compactPage    = 0;
        uint32 mostStaleTexel = 0;
        for ( uint32 page = 0; page < static_cast<uint32>( _listStaleTexelCount.size() ); ++page )
        {
            if ( _listStaleTexelCount[page] > mostStaleTexel )
            {
                compactPage    = page;
                mostStaleTexel = _listStaleTexelCount[page];
            }
        }
        if ( mostStaleTexel == 0 )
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
        const auto isOnCompactPage = [compactPage]( const CachedGlyph& glyph )
        { return glyph._rect._width > 0 && glyph._rect._page == compactPage; };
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
        _atlas.clearPage( compactPage );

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
