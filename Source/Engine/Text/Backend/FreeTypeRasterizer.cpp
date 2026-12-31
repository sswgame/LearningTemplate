#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/pair.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Text/Backend/MSDFShape.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/ITextShaper.h"

#include <ft2build.h>
#include <freetype/freetype.h>
#include <freetype/ftglyph.h>
#include <freetype/ftmodapi.h>
#include <freetype/ftoutln.h>

namespace sw
{
    namespace
    {
        constexpr float32 kFreeTypeSubpixelScale = 64.0f; ///< FreeType 의 26.6 고정 소수점

        /** @brief FreeType 의 할당을 엔진 할당기로 돌리는 콜백입니다(`FT_MemoryRec_`). */
        struct FreeTypeMemory
        {
            static void* allocate( FT_Memory /*pMemory*/, FT_Long size ) { return Memory::allocate( static_cast<size_t>( size ) ); }
            static void  free( FT_Memory /*pMemory*/, void* pBlock ) { Memory::free( pBlock ); }
            static void* reallocate( FT_Memory /*pMemory*/, FT_Long /*oldSize*/, FT_Long newSize, void* pBlock ) { return Memory::reallocate( pBlock, static_cast<size_t>( newSize ) ); }
        };

        /** @brief 26.6 고정소수점을 픽셀로 바꿉니다. */
        float32 fromFixed26Dot6( FT_Pos value )
        {
            return static_cast<float32>( value ) / kFreeTypeSubpixelScale;
        }

        /** @brief FreeType 윤곽을 훑으며 `MSDFShape` 로 옮기는 상태입니다(`FT_Outline_Decompose` 의 사용자 값). */
        struct FreeTypeOutlineBuilder
        {
            MSDFShape* _pShape{ nullptr };
            float2     _current{};

            static float2 toPoint( const FT_Vector* pVector ) { return float2{ fromFixed26Dot6( pVector->x ), fromFixed26Dot6( pVector->y ) }; }

            static int32 moveTo( const FT_Vector* pTo, void* pUser )
            {
                FreeTypeOutlineBuilder& builder = *static_cast<FreeTypeOutlineBuilder*>( pUser );
                builder._pShape->_listContour.emplace_back();
                builder._current = toPoint( pTo );
                return 0;
            }
            static int32 lineTo( const FT_Vector* pTo, void* pUser )
            {
                FreeTypeOutlineBuilder&  builder = *static_cast<FreeTypeOutlineBuilder*>( pUser );
                MSDFShape::Contour::Edge edge{};
                edge._type        = MSDFEdgeType::Linear;
                edge._arrPoint[0] = builder._current;
                edge._arrPoint[1] = toPoint( pTo );
                builder.appendEdge( edge, edge._arrPoint[1] );
                return 0;
            }
            static int32 conicTo( const FT_Vector* pControl, const FT_Vector* pTo, void* pUser )
            {
                FreeTypeOutlineBuilder&  builder = *static_cast<FreeTypeOutlineBuilder*>( pUser );
                MSDFShape::Contour::Edge edge{};
                edge._type        = MSDFEdgeType::Quadratic;
                edge._arrPoint[0] = builder._current;
                edge._arrPoint[1] = toPoint( pControl );
                edge._arrPoint[2] = toPoint( pTo );
                builder.appendEdge( edge, edge._arrPoint[2] );
                return 0;
            }
            static int32 cubicTo( const FT_Vector* pControl1, const FT_Vector* pControl2, const FT_Vector* pTo, void* pUser )
            {
                FreeTypeOutlineBuilder&  builder = *static_cast<FreeTypeOutlineBuilder*>( pUser );
                MSDFShape::Contour::Edge edge{};
                edge._type        = MSDFEdgeType::Cubic;
                edge._arrPoint[0] = builder._current;
                edge._arrPoint[1] = toPoint( pControl1 );
                edge._arrPoint[2] = toPoint( pControl2 );
                edge._arrPoint[3] = toPoint( pTo );
                builder.appendEdge( edge, edge._arrPoint[3] );
                return 0;
            }
            void appendEdge( const MSDFShape::Contour::Edge& edge, const float2& end )
            {
                _pShape->_listContour.back()._listEdge.push_back( edge );
                _current = end;
            }
        };

        /** @brief 윤곽의 진행 방향을 뒤집습니다(간선 순서와 간선 안의 점 순서). */
        void reverseContour( MSDFShape::Contour& inoutContour )
        {
            VectorUtil::reverse( inoutContour._listEdge );
            for ( MSDFShape::Contour::Edge& edge : inoutContour._listEdge )
            {
                std::reverse( edge._arrPoint, edge._arrPoint + MSDFShape::Contour::Edge::getPointCount( edge._type ) );
            }
        }

        /** @brief 전진만 든 빈 글리프로 되돌립니다(공백은 이대로 끝). */
        void resetBitmap( SDFGlyphBitmap& outBitmap, float32 advancePx )
        {
            outBitmap._bytes.clear();
            outBitmap._bearingPx = float2{};
            outBitmap._advancePx = advancePx;
            outBitmap._width     = 0;
            outBitmap._height    = 0;
        }

        /**
         * @brief FreeType 의 독립 글리프로 든 윤곽입니다. SDF 는 FreeType 의 `sdf` 렌더러가 굽는다.
         * @details `FT_Glyph` 는 면에서 떨어진 사본이라 굽기가 면을 만지지 않는다. 라이브러리 하나를 여러 스레드가 쓰는 것은 면을 열고 닫는 일만 겹치지 않으면 된다.
         *          출처: https://freetype.org/freetype2/docs/reference/ft2-glyph_management.html · https://freetype.org/freetype2/docs/reference/ft2-library_setup.html#ft_library
         */
        class FreeTypeSDFOutline final : public IGlyphOutline
        {
        public:
            /** @param pGlyph 윤곽 글리프(이 객체가 놓는다). 공백이면 nullptr 입니다. */
            FreeTypeSDFOutline( FT_Glyph pGlyph, float32 advancePx, uint32 glyphIndex )
                : _pGlyph{ pGlyph }
                , _advancePx{ advancePx }
                , _glyphIndex{ glyphIndex }
            {
            }

            ~FreeTypeSDFOutline() override { FT_Done_Glyph( _pGlyph ); } // nullptr 는 아무것도 하지 않는다

            [[nodiscard]] bool rasterize( SDFGlyphBitmap& outBitmap ) override
            {
                resetBitmap( outBitmap, _advancePx );
                if ( _pGlyph == nullptr )
                    return true;                                                                       // 공백이라 전진만 있다
                const FT_Error error = FT_Glyph_To_Bitmap( &_pGlyph, FT_RENDER_MODE_SDF, nullptr, 1 ); // 성공하면 윤곽을 놓고 비트맵 글리프로 바꿔 든다
                if ( error != 0 )
                {
                    SW_LOG_ERROR_ID( "FreeTypeRasterizer.FTRenderGlyphSDF", "[Text] FT_Glyph_To_Bitmap(SDF) failed for glyph %# (error %#) - is the FreeType 'sdf' module built?", _glyphIndex, static_cast<int32>( error ) );
                    return false;
                }
                const FT_BitmapGlyph pBitmapGlyph = reinterpret_cast<FT_BitmapGlyph>( _pGlyph );
                const FT_Bitmap&     bitmap       = pBitmapGlyph->bitmap;
                outBitmap._width                  = bitmap.width;
                outBitmap._height                 = bitmap.rows;
                outBitmap._bearingPx              = float2{ static_cast<float32>( pBitmapGlyph->left ), static_cast<float32>( pBitmapGlyph->top ) };
                outBitmap._bytes.resize( static_cast<size_t>( bitmap.width ) * bitmap.rows );
                // pitch 가 음수(아래 → 위 행)여도 맞게 행마다 시작 주소를 계산한다.
                for ( uint32 row = 0; row < bitmap.rows; ++row )
                {
                    const uint8* pSource = bitmap.buffer + static_cast<int64>( row ) * bitmap.pitch;
                    Memory::copy( outBitmap._bytes.data() + static_cast<size_t>( row ) * bitmap.width, pSource, bitmap.width );
                }
                return true;
            }

        private:
            FT_Glyph _pGlyph;
            float32  _advancePx;
            uint32   _glyphIndex;
        };

        /** @brief 간선 목록으로 옮긴 윤곽입니다. MSDF 는 `MSDFShape` 가 굽는다(FreeType 을 부르지 않는다). */
        class MSDFOutline final : public IGlyphOutline
        {
        public:
            /** @param params 폭이 0 이면 공백입니다. */
            MSDFOutline( MSDFShape shape, const MSDFShape::Params& params, float32 advancePx )
                : _shape{ std::move( shape ) }
                , _params{ params }
                , _advancePx{ advancePx }
            {
            }

            [[nodiscard]] bool rasterize( SDFGlyphBitmap& outBitmap ) override
            {
                resetBitmap( outBitmap, _advancePx );
                if ( _params._width == 0 )
                    return true; // 공백이라 전진만 있다
                MSDFShape::computeBitmap( _shape, _params, outBitmap._bytes );
                outBitmap._width     = _params._width;
                outBitmap._height    = _params._height;
                outBitmap._bearingPx = _params._origin;
                return true;
            }

        private:
            MSDFShape         _shape;
            MSDFShape::Params _params;
            float32           _advancePx;
        };
    } // namespace

    /**
     * @class FreeTypeRasterizer
     * @brief FreeType 로 면을 열고 SDF 를 래스터화합니다. SDF 는 FreeType 2.11+ 의 `sdf` 렌더러(윤곽에서 정확한 거리)입니다.
     * @details 헤더가 없다. 밖에서는 `IFontRasterizer::createDefault()` 로만 본다(FreeType 타입이 이 파일 밖으로 새지 않는다).
     */
    class FreeTypeRasterizer final : public IFontRasterizer
    {
    public:
        FreeTypeRasterizer()
            : _faceMutex{}
            , _listFace{}
            , _arrFace{}
            , _faceSlotCount{ 0 }
            , _memory{ nullptr, &FreeTypeMemory::allocate, &FreeTypeMemory::free, &FreeTypeMemory::reallocate }
            , _pLibrary{ nullptr }
            , _spreadPx{ 0 }
        {
        }

        ~FreeTypeRasterizer() override { shutdown(); }

        FreeTypeRasterizer( const FreeTypeRasterizer& )            = delete;
        FreeTypeRasterizer& operator=( const FreeTypeRasterizer& ) = delete;

        [[nodiscard]] bool initialize()
        {
            FT_Library     pLibrary = nullptr;
            const FT_Error error    = FT_New_Library( &_memory, &pLibrary );
            if ( error != 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FreeTypeInitializationFailedError", "[Text] FreeType initialization failed (error %#)", static_cast<int32>( error ) );
                return false;
            }
            // `FT_Init_FreeType` 이 하던 두 단계다. 제 할당기로 만든 라이브러리는 모듈을 스스로 올린다.
            // 출처: https://freetype.org/freetype2/docs/reference/ft2-module_management.html#ft_add_default_modules
            FT_Add_Default_Modules( pLibrary );
            FT_Set_Default_Properties( pLibrary );
            _pLibrary = pLibrary;
            return true;
        }

        void shutdown()
        {
            for ( const unique_ptr<FaceEntry>& pEntry : _listFace )
            {
                if ( pEntry != nullptr )
                    FT_Done_Face( pEntry->_pFace );
            }
            _listFace.clear();
            _arrFace.reset();
            _faceSlotCount = 0;
            if ( _pLibrary != nullptr )
            {
                FT_Done_Library( _pLibrary ); // `FT_New_Library` 의 짝 — `FT_Done_FreeType` 은 할당기 기록까지 풀려 한다
                _pLibrary = nullptr;
            }
        }

        FontFaceID loadFace( FontFaceBytes source, string_view debugName ) override
        {
            unique_ptr<FaceEntry> pEntry      = make_unique<FaceEntry>();
            pEntry->_source                   = std::move( source );
            const uint32            faceIndex = pEntry->_source._faceIndex;
            const span<const uint8> bytes     = pEntry->_source.getBytes();
            FT_Face                 pFace     = nullptr;
            const FT_Error          error     = FT_New_Memory_Face( _pLibrary, bytes.data(), static_cast<FT_Long>( bytes.size() ), static_cast<FT_Long>( faceIndex ), &pFace );
            if ( error != 0 || pFace == nullptr )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FailedOpenFontFace", "[Text] Failed to open font face '%#' (index %#, FreeType error %#)", debugName, faceIndex, static_cast<int32>( error ) );
                return kInvalidFontFaceID;
            }
            if ( FT_IS_SCALABLE( pFace ) == 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FontFaceNoOutlines", "[Text] Font face '%#' has no outlines; only scalable fonts are supported", debugName );
                FT_Done_Face( pFace );
                return kInvalidFontFaceID;
            }
            pEntry->_pFace      = pFace;
            pEntry->_unitsPerEm = static_cast<float32>( pFace->units_per_EM );
            // cmap 은 면을 열 때 표로 옮긴다. 글자마다 면을 만지지 않아 조회가 잠금 없이 여러 스레드에서 돈다.
            vector<pair<uint32, uint32>> listCharGlyph;
            FT_UInt                      charGlyph = 0;
            FT_ULong                     codepoint = FT_Get_First_Char( pFace, &charGlyph );
            while ( charGlyph != 0 )
            {
                listCharGlyph.push_back( { static_cast<uint32>( codepoint ), static_cast<uint32>( charGlyph ) } );
                codepoint = FT_Get_Next_Char( pFace, codepoint, &charGlyph );
            }
            pEntry->buildCharTable( listCharGlyph );
            pEntry->_glyphCount     = static_cast<uint32>( pFace->num_glyphs );
            pEntry->_arrMetricsPage = make_unique<atomic<MetricsPage*>[]>( ( pEntry->_glyphCount + kPageMask ) >> kPageShift );

            _listFace.push_back( std::move( pEntry ) );
            unique_ptr<const FaceEntry*[]> arrGrown = make_unique<const FaceEntry*[]>( _faceSlotCount + 1 );
            for ( uint32 slot = 0; slot <= _faceSlotCount; ++slot )
            {
                arrGrown[slot] = _listFace[slot].get();
            }
            _arrFace = std::move( arrGrown );
            return FontFaceID{ ++_faceSlotCount }; // 번호 = 칸 + 1. 닫은 칸은 비워 두어 번호를 다시 주지 않는다
        }

        unique_ptr<ITextShaper> createShaper() const override { return ITextShaper::createDefault(); }

        unique_ptr<IGlyphOutline> loadOutline( FontFaceID face, uint32 glyphIndex, GlyphFieldType type, const SDFRasterParams& params ) override
        {
            const FT_GlyphSlot pSlot = loadScaledGlyph( face, glyphIndex, params );
            if ( pSlot == nullptr )
                return nullptr;
            if ( pSlot->format != FT_GLYPH_FORMAT_OUTLINE )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.GlyphNoOutline", "[Text] 글리프 %# 에 윤곽이 없다 - 거리장은 벡터 윤곽이 있어야 굽는다", glyphIndex );
                return nullptr;
            }
            const float32 advancePx = fromFixed26Dot6( pSlot->advance.x );
            const bool    bEmpty    = pSlot->outline.n_points == 0;
            if ( type == GlyphFieldType::MSDF )
            {
                if ( bEmpty )
                    return make_unique<MSDFOutline>( MSDFShape{}, MSDFShape::Params{}, advancePx );
                return loadMSDFOutline( pSlot->outline, glyphIndex, params, advancePx );
            }

            FT_Glyph pGlyph = nullptr;
            if ( bEmpty == false && FT_Get_Glyph( pSlot, &pGlyph ) != 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FailedCopyOutline", "[Text] 글리프 %# 의 윤곽을 복사하지 못했다", glyphIndex );
                return nullptr;
            }
            applySpread( params._spreadPx );
            return make_unique<FreeTypeSDFOutline>( pGlyph, advancePx, glyphIndex );
        }

        void unloadFace( FontFaceID face ) override
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr )
                return;
            FT_Done_Face( pEntry->_pFace );
            const uint32 slot = face.getValue() - 1;
            _arrFace[slot]    = nullptr;
            _listFace[slot].reset();
        }

        bool tryGetFaceMetrics( FontFaceID face, FontFaceMetrics& outMetrics ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr )
                return false;
            const FT_Face pFace            = pEntry->_pFace;
            const float32 inverseEm        = 1.0f / pEntry->_unitsPerEm;
            outMetrics._ascender           = static_cast<float32>( pFace->ascender ) * inverseEm;
            outMetrics._descender          = static_cast<float32>( pFace->descender ) * inverseEm;
            outMetrics._lineGap            = static_cast<float32>( pFace->height - pFace->ascender + pFace->descender ) * inverseEm;
            outMetrics._underlinePosition  = static_cast<float32>( pFace->underline_position ) * inverseEm;
            outMetrics._underlineThickness = static_cast<float32>( pFace->underline_thickness ) * inverseEm;
            return true;
        }

        optional<uint32> findGlyphIndex( FontFaceID face, uint32 codepoint ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr )
                return nullopt;
            const uint32 page = codepoint >> kPageShift;
            if ( page >= pEntry->_charPageCount || pEntry->_arrCharPage[page] == 0 )
                return nullopt;
            const uint32 slot       = ( pEntry->_arrCharPage[page] - 1u ) << kPageShift;
            const uint32 glyphIndex = pEntry->_arrCharGlyph[slot + ( codepoint & kPageMask )];
            if ( glyphIndex == kNotdefGlyphIndex )
                return nullopt;
            return glyphIndex;
        }

        bool tryGetGlyphMetrics( FontFaceID face, uint32 glyphIndex, GlyphMetrics& outMetrics ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr || glyphIndex >= pEntry->_glyphCount )
                return false;
            // `FT_Load_Glyph` 는 값 몇 개를 얻으려고 윤곽까지 읽는다. 단순 셰이퍼가 글자마다 부르므로 글리프마다 한 번만 읽고 둔다(Slate 글리프 캐시 · TextMeshPro 글리프 표와 같다).
            atomic<MetricsPage*>& page  = pEntry->_arrMetricsPage[glyphIndex >> kPageShift];
            const uint32          slot  = glyphIndex & kPageMask;
            MetricsPage*          pPage = page.load( std::memory_order_acquire );
            const bool            bRead = pPage != nullptr && pPage->_arrReady[slot].load( std::memory_order_acquire ) == SW_TRUE;
            if ( bRead )
            {
                outMetrics = pPage->_arrMetrics[slot];
                return true;
            }
            // 면은 한 번에 한 스레드만 쓴다. 출처: https://freetype.org/freetype2/docs/reference/ft2-face_creation.html#ft_face
            scoped_lock<mutex> lock{ _faceMutex };
            // 크기 없이 폰트 단위로 읽어 em 비율로 나눈다. 래스터 크기와 무관한 배치 값이다.
            if ( FT_Load_Glyph( pEntry->_pFace, glyphIndex, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING ) != 0 )
                return false;
            const FT_Glyph_Metrics& metrics = pEntry->_pFace->glyph->metrics;
            const float32           inverse = 1.0f / pEntry->_unitsPerEm;
            outMetrics._bearing             = float2{ static_cast<float32>( metrics.horiBearingX ) * inverse, static_cast<float32>( metrics.horiBearingY ) * inverse };
            outMetrics._size                = float2{ static_cast<float32>( metrics.width ) * inverse, static_cast<float32>( metrics.height ) * inverse };
            outMetrics._advance             = static_cast<float32>( metrics.horiAdvance ) * inverse;
            pPage                           = page.load( std::memory_order_relaxed ); // 쪽은 이 잠금 안에서만 만든다
            if ( pPage == nullptr )
            {
                pPage = pEntry->_listMetricsPage.emplace_back( make_unique<MetricsPage>() ).get();
                page.store( pPage, std::memory_order_release );
            }
            if ( pPage->_arrReady[slot].load( std::memory_order_relaxed ) == SW_FALSE ) // 잠금 안에서 한 번만 적는다 — 게시한 값은 다시 쓰지 않는다
            {
                pPage->_arrMetrics[slot] = outMetrics;
                pPage->_arrReady[slot].store( SW_TRUE, std::memory_order_release );
            }
            return true;
        }

        bool hasKerning( FontFaceID face ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            return pEntry != nullptr && FT_HAS_KERNING( pEntry->_pFace ) != 0; // 플래그는 면을 연 뒤 바뀌지 않는다
        }

        float32 getKerning( FontFaceID face, uint32 leftGlyph, uint32 rightGlyph ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr || hasKerning( face ) == false )
                return 0.0f;
            scoped_lock<mutex> lock{ _faceMutex };
            FT_Vector          delta{};
            if ( FT_Get_Kerning( pEntry->_pFace, leftGlyph, rightGlyph, FT_KERNING_UNSCALED, &delta ) != 0 )
                return 0.0f;
            return static_cast<float32>( delta.x ) / pEntry->_unitsPerEm;
        }

        const FontFaceBytes* findFaceBytes( FontFaceID face ) const override
        {
            const FaceEntry* pEntry = findEntry( face );
            return pEntry != nullptr ? &pEntry->_source : nullptr;
        }

    private:
        // 문자 표와 메트릭은 256 칸 쪽으로 나눠 둔다. 한 면에 CJK 2 만 자가 들어 글자 · 글리프마다 칸을 잡으면 면 하나가 0.4 ~ 0.8 MB 를 상주시킨다(쓰는 글자는 수백 자다).
        static constexpr uint32 kPageShift = 8;
        static constexpr uint32 kPageSize  = 1u << kPageShift;
        static constexpr uint32 kPageMask  = kPageSize - 1;

        /** @brief 글리프 번호가 이어진 256 개의 메트릭입니다. 그 가운데 하나를 처음 물을 때 만든다. */
        struct MetricsPage
        {
            GlyphMetrics  _arrMetrics[kPageSize]{};
            atomic<uint8> _arrReady[kPageSize]{}; ///< 그 칸을 게시했으면 SW_TRUE(release 로 올리고 acquire 로 읽는다)
        };

        struct FaceEntry
        {
            FontFaceBytes _source{};           ///< FreeType 가 읽는 동안 살아 있어야 하는 파일 바이트(메모리 면)와 면 번호
            FT_Face       _pFace{ nullptr };   ///< 면 핸들입니다.
            float32       _unitsPerEm{ 1.0f }; ///< 폰트 단위에서 em 비율로 바꾸는 값입니다.
            uint32        _glyphCount{ 0 };    ///< 면의 글리프 수입니다.
            uint32        _charPageCount{ 0 }; ///< `_arrCharPage` 의 길이(가장 큰 코드 포인트의 쪽 + 1)
            // 코드 포인트 → 글리프 두 단 표. `loadFace` 가 채우고 그 뒤에는 읽기만 한다.
            unique_ptr<uint16[]> _arrCharPage{};  ///< 코드 포인트 쪽 → `_arrCharGlyph` 의 쪽 번호 + 1(0 은 글자가 없는 쪽)
            unique_ptr<uint16[]> _arrCharGlyph{}; ///< 글자가 있는 쪽만 이어 둔 글리프 번호(0 은 없는 글자). OpenType 의 글리프 번호는 16 비트다
            // 메트릭 두 단 표. 쪽 포인터는 release 로 게시하고 acquire 로 읽는다.
            unique_ptr<atomic<MetricsPage*>[]>      _arrMetricsPage{};
            mutable vector<unique_ptr<MetricsPage>> _listMetricsPage{}; ///< 위 쪽들의 소유(`_faceMutex` 안에서만 만진다)

            /** @brief (코드 포인트, 글리프) 목록을 두 단 표로 옮깁니다. 목록의 순서는 상관없습니다. */
            void buildCharTable( const vector<pair<uint32, uint32>>& listCharGlyph )
            {
                for ( const pair<uint32, uint32>& charGlyph : listCharGlyph )
                {
                    _charPageCount = MathUtil::max( _charPageCount, ( charGlyph.first >> kPageShift ) + 1 );
                }
                _arrCharPage         = make_unique<uint16[]>( _charPageCount );
                uint16 usedPageCount = 0;
                for ( const pair<uint32, uint32>& charGlyph : listCharGlyph )
                {
                    uint16& page = _arrCharPage[charGlyph.first >> kPageShift];
                    if ( page == 0 )
                        page = ++usedPageCount;
                }
                _arrCharGlyph = make_unique<uint16[]>( static_cast<size_t>( usedPageCount ) << kPageShift );
                for ( const pair<uint32, uint32>& charGlyph : listCharGlyph )
                {
                    const uint32 slot                                     = ( _arrCharPage[charGlyph.first >> kPageShift] - 1u ) << kPageShift;
                    _arrCharGlyph[slot + ( charGlyph.first & kPageMask )] = static_cast<uint16>( charGlyph.second );
                }
            }
        };

        const FaceEntry* findEntry( FontFaceID face ) const
        {
            const uint32 number = face.getValue();
            const bool   bOpen  = face != kInvalidFontFaceID && number <= _faceSlotCount;
            return bOpen ? _arrFace[number - 1] : nullptr;
        }

        /**
         * @brief 면 @p face 의 글리프 @p glyphIndex 를 @p params 의 픽셀 크기로 힌팅 없이 읽은 슬롯입니다.
         * @return 면이 없거나 읽지 못하면 오류를 남기고 nullptr 입니다(`IFontRasterizer` 의 약속. `GlyphCache` 는 실패를 기억해 다시 부르지 않는다).
         */
        FT_GlyphSlot loadScaledGlyph( FontFaceID face, uint32 glyphIndex, const SDFRasterParams& params )
        {
            const FaceEntry* pEntry = findEntry( face );
            if ( pEntry == nullptr )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.UnknownFace", "[Text] 글리프 %# 를 읽지 못했다 - 열지 않은 면이다", glyphIndex );
                return nullptr;
            }
            const FT_Face pFace = pEntry->_pFace;
            if ( FT_Set_Pixel_Sizes( pFace, 0, params._pixelSize ) != 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FailedSetPixelSize", "[Text] 글리프 %# 를 읽지 못했다 - 픽셀 크기 %# 를 정할 수 없다", glyphIndex, params._pixelSize );
                return nullptr;
            }
            if ( FT_Load_Glyph( pFace, glyphIndex, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP ) != 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FailedLoadGlyph", "[Text] 글리프 %# 를 읽지 못했다", glyphIndex );
                return nullptr;
            }
            return pFace->glyph;
        }

        /** @brief 비지 않은 윤곽을 간선 목록으로 옮기고 비트맵 자리를 정합니다. 읽지 못하면 오류를 남기고 nullptr 입니다. */
        static unique_ptr<IGlyphOutline> loadMSDFOutline( FT_Outline& outline, uint32 glyphIndex, const SDFRasterParams& params, float32 advancePx )
        {
            MSDFShape              shape{};
            FreeTypeOutlineBuilder builder{ &shape, float2{} };
            FT_Outline_Funcs       funcs{};
            funcs.move_to  = &FreeTypeOutlineBuilder::moveTo;
            funcs.line_to  = &FreeTypeOutlineBuilder::lineTo;
            funcs.conic_to = &FreeTypeOutlineBuilder::conicTo;
            funcs.cubic_to = &FreeTypeOutlineBuilder::cubicTo;
            if ( FT_Outline_Decompose( &outline, &funcs, &builder ) != 0 )
            {
                SW_LOG_ERROR_ID( "FreeTypeRasterizer.FailedReadOutlineGlyph", "[Text] Failed to read the outline of glyph %# for MSDF", glyphIndex );
                return nullptr;
            }
            // MSDF 는 안쪽이 간선 왼쪽이어야 한다. TrueType 윤곽은 안쪽이 오른쪽(시계 방향)이라 뒤집는다. PostScript 윤곽은 이미 왼쪽이다.
            if ( FT_Outline_Get_Orientation( &outline ) == FT_ORIENTATION_TRUETYPE )
            {
                for ( MSDFShape::Contour& contour : shape._listContour )
                {
                    reverseContour( contour );
                }
            }
            MSDFShape::colorEdges( shape );

            FT_BBox box{};
            FT_Outline_Get_CBox( &outline, &box );
            const int32       spread = static_cast<int32>( params._spreadPx );
            const int32       left   = GridTopology::floorToCoordinate( fromFixed26Dot6( box.xMin ) ) - spread;
            const int32       right  = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( fromFixed26Dot6( box.xMax ) ), -GridTopology::kMaxCoordinate, GridTopology::kMaxCoordinate ) + spread;
            const int32       bottom = GridTopology::floorToCoordinate( fromFixed26Dot6( box.yMin ) ) - spread;
            const int32       top    = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( fromFixed26Dot6( box.yMax ) ), -GridTopology::kMaxCoordinate, GridTopology::kMaxCoordinate ) + spread;
            MSDFShape::Params msdfParams{};
            msdfParams._width   = static_cast<uint32>( right - left );
            msdfParams._height  = static_cast<uint32>( top - bottom );
            msdfParams._origin  = float2{ static_cast<float32>( left ), static_cast<float32>( top ) };
            msdfParams._rangePx = static_cast<float32>( spread );
            return make_unique<MSDFOutline>( std::move( shape ), msdfParams, advancePx );
        }

        /** @brief `sdf` 렌더러의 거리 폭을 @p spreadPx 로 맞춥니다. 라이브러리 전역 속성이라 굽기와 겹치지 않는 `loadOutline` 에서, 값이 바뀔 때만 다시 겁니다. */
        void applySpread( uint32 spreadPx )
        {
            if ( spreadPx == _spreadPx )
                return;
            FT_Int spread = static_cast<FT_Int>( spreadPx );
            (void)FT_Property_Set( _pLibrary, "sdf", "spread", &spread );
            _spreadPx = spreadPx;
        }

    private:
        mutable mutex _faceMutex; ///< const 조회가 면(`FT_Face`)을 만질 때 잡는 잎 잠금
        // 면 표와 문자 표는 `sw` 컨테이너가 아니라 배열이다: 검사 구성의 컨테이너는 읽을 때마다 경합 계수기를 적어, 함께 읽는 워커가 캐시 줄을 주고받는다.
        vector<unique_ptr<FaceEntry>>  _listFace; ///< 면의 소유. 열고 닫을 때만 만진다
        unique_ptr<const FaceEntry*[]> _arrFace;  ///< 번호 - 1 칸(배치 워커가 읽는다). 닫은 칸은 비어 있다
        uint32                         _faceSlotCount;
        FT_MemoryRec_                  _memory; ///< 라이브러리가 끝까지 가리키는 할당 콜백(`FT_New_Library`)
        FT_Library                     _pLibrary;
        uint32                         _spreadPx; ///< 라이브러리에 건 SDF 거리 폭(0 은 아직 걸지 않음)
    };

    unique_ptr<IFontRasterizer> IFontRasterizer::createDefault()
    {
        unique_ptr<FreeTypeRasterizer> rasterizer = make_unique<FreeTypeRasterizer>();
        if ( rasterizer->initialize() == false )
            return nullptr;
        return rasterizer;
    }
} // namespace sw
