/**
 * @file FakeFontRasterizer.h
 * @brief 글자 테스트가 쓰는 결정적인 가짜 래스터라이저와 그것을 든 FontSubsystem 도우미입니다(케이스 아님 — 텍스트 · 캔버스 · UI 테스트가 함께 쓴다).
 * @details 면은 `loadFace` 의 debugName(= 글꼴 경로)으로 미리 적은 설정을 찾습니다. 글리프 번호 = 코드 포인트(가진 범위 안일 때), 전진 0.5 em
 *          (공백 0.25 em), 상승 0.8 · 하강 -0.2(설정으로 바꾼다), 커닝은 적은 쌍만, SDF 는 4×4 의 128 입니다. 래스터화 횟수를 셉니다.
 *          실제 글꼴 파일 · FreeType 을 읽지 않아 기계마다 같다. 배포 구성은 `Test/` 를 짓지 않으므로 이 하네스도 여기 둔다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Text/FontCatalogDef.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/GlyphCache.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/ITextShaper.h"

#include "Unit/Engine/Text/FontSubsystemTestAccess.h"
#include "Unit/Engine/Text/ITextShaperTestAccess.h"

namespace sw
{
    class LocalizationSubsystem;
} // namespace sw

namespace sw::test
{
    /** @brief 테스트 아틀라스 모양입니다(엔진 카탈로그 `font_catalog.xml` 과 같은 1024² × 8, 최근 2 프레임 — 테스트의 채우기 크기가 이 한 변에 맞춰져 있다). */
    inline constexpr GlyphAtlasLayout kTestGlyphAtlasLayout{ 1024, 8, 2 };

    /** @brief 가짜 면 하나의 설정입니다. */
    struct FakeFontFaceDesc
    {
        struct CodepointRange
        {
            uint32 _first{ 0 };
            uint32 _last{ 0 };
        };

        vector<CodepointRange> _listRange{};        ///< 가진 코드 포인트 범위(비면 모두 가진다)
        float32                _ascender{ 0.8f };   ///< em 비율
        float32                _descender{ -0.2f }; ///< em 비율
        float32                _lineGap{ 0.0f };    ///< em 비율

        /** @brief 가진 범위를 더합니다(체이닝). */
        FakeFontFaceDesc& addRange( uint32 first, uint32 last )
        {
            _listRange.push_back( CodepointRange{ first, last } );
            return *this;
        }

        bool hasCodepoint( uint32 codepoint ) const
        {
            if ( _listRange.empty() )
                return true;
            for ( const CodepointRange& range : _listRange )
            {
                if ( range._first <= codepoint && codepoint <= range._last )
                    return true;
            }
            return false;
        }
    };

    /** @brief 결정적인 가짜 래스터라이저입니다. */
    class FakeFontRasterizer final : public IFontRasterizer
    {
    public:
        static constexpr float32 kGlyphAdvance = 0.5f;  ///< 글자 전진(em)
        static constexpr float32 kSpaceAdvance = 0.25f; ///< 공백 전진(em)
        static constexpr uint32  kSDFSize      = 4;     ///< SDF 한 변의 기본값(래스터 픽셀)

        /** @brief 그 경로로 열릴 면의 설정을 적습니다. 적지 않은 경로는 모든 코드 포인트를 가진 기본 설정입니다. */
        void setFaceConfig( const string& path, const FakeFontFaceDesc& config ) { _mapConfigByPath[path] = config; }
        /** @brief 두 코드 포인트 사이 커닝(em)을 적습니다(모든 면 공통). */
        void setKerning( uint32 leftCodepoint, uint32 rightCodepoint, float32 kerning ) { _mapKerning[makePairKey( leftCodepoint, rightCodepoint )] = kerning; }
        /** @brief SDF 비트맵 한 변을 바꿉니다(아틀라스를 빨리 채우는 테스트). */
        void setSDFSize( uint32 size ) { _sdfSize = size; }
        /** @brief 글리프 메트릭의 그리기 상자 높이(em)를 바꿉니다(윤곽 상자가 터무니없이 큰 꾸민 글꼴 흉내). 비트맵 크기(`setSDFSize`)는 그대로다. */
        void setGlyphHeight( float32 heightEm ) { _glyphHeightEm = heightEm; }
        /** @brief 셰이퍼가 모든 글리프에 줄 위치 조정(em, y 는 위가 +)을 바꿉니다. */
        void setShapingOffset( const float2& offset ) { _shapingOffset = offset; }
        const float2& getShapingOffset() const { return _shapingOffset; }
        /** @brief 지금까지 래스터화한 횟수입니다(SDF · MSDF 합). */
        uint32 getRasterizeCount() const { return _rasterizeCount; }
        /** @brief 지금까지 실제로 구운(`IGlyphOutline::rasterize`) 횟수입니다. 배경 굽기는 윤곽 읽기(`getRasterizeCount`)보다 늦게 오른다. */
        uint32 getBakedCount() const { return _bakedCount.load( std::memory_order_acquire ); }
        /** @brief 지금까지 MSDF 로 래스터화한 횟수입니다. */
        uint32 getMSDFRasterizeCount() const { return _msdfRasterizeCount; }
        /** @brief 지금까지 연 면 수입니다(같은 파일을 두 번 열지 않는지 본다). */
        uint32 getLoadCount() const { return _loadCount; }
        /** @brief 지금까지 커닝 쌍을 물은 횟수입니다(셰이퍼의 캐시를 본다). */
        uint32 getKerningQueryCount() const { return _kerningQueryCount.load( std::memory_order_relaxed ); }

        using IFontRasterizer::loadFace;
        FontFaceID loadFace( FontFaceBytes source, string_view debugName ) override
        {
            if ( source.getBytes().empty() )
                return kInvalidFontFaceID;
            ++_loadCount;
            const auto       iter = _mapConfigByPath.find( string( debugName ) );
            const FontFaceID faceID{ _nextFaceID++ };
            _mapFace[faceID] = iter != _mapConfigByPath.end() ? iter->second : FakeFontFaceDesc{};
            return faceID;
        }

        void unloadFace( FontFaceID face ) override { _mapFace.erase( face ); }

        [[nodiscard]] bool tryGetFaceMetrics( FontFaceID face, FontFaceMetrics& outMetrics ) const override
        {
            const auto iter = _mapFace.find( face );
            if ( iter == _mapFace.end() )
                return false;
            outMetrics            = FontFaceMetrics{};
            outMetrics._ascender  = iter->second._ascender;
            outMetrics._descender = iter->second._descender;
            outMetrics._lineGap   = iter->second._lineGap;
            return true;
        }

        sw::optional<uint32> findGlyphIndex( FontFaceID face, uint32 codepoint ) const override
        {
            const auto iter = _mapFace.find( face );
            if ( iter == _mapFace.end() || iter->second.hasCodepoint( codepoint ) == false )
                return sw::nullopt;
            return codepoint;
        }

        [[nodiscard]] bool tryGetGlyphMetrics( FontFaceID face, uint32 glyphIndex, GlyphMetrics& outMetrics ) const override
        {
            if ( ContainerUtil::contains( _mapFace, face ) == false )
                return false;
            outMetrics          = GlyphMetrics{};
            outMetrics._advance = glyphIndex == ' ' ? kSpaceAdvance : kGlyphAdvance;
            outMetrics._size    = float2{ outMetrics._advance, _glyphHeightEm };
            outMetrics._bearing = float2{ 0.0f, 0.7f };
            return true;
        }

        [[nodiscard]] bool hasKerning( FontFaceID face ) const override { return _mapKerning.empty() == false && ContainerUtil::contains( _mapFace, face ); }

        float32 getKerning( FontFaceID face, uint32 leftGlyph, uint32 rightGlyph ) const override
        {
            (void)face;
            _kerningQueryCount.fetch_add( 1, std::memory_order_relaxed );
            const auto iter = _mapKerning.find( makePairKey( leftGlyph, rightGlyph ) );
            return iter != _mapKerning.end() ? iter->second : 0.0f;
        }

        /** @brief 가짜 면에는 폰트 바이트가 없어 HarfBuzz 가 셰이핑할 수 없다 — cmap 만 보는 단순 셰이퍼에 `setShapingOffset` 을 얹어 낸다(복합 문자 빌드에서도 같다). */
        unique_ptr<ITextShaper> createShaper() const override { return make_unique<OffsetShaper>(); }

        const FontFaceBytes* findFaceBytes( FontFaceID face ) const override
        {
            (void)face;
            return nullptr;
        }

        /** @brief MSDF 도 SDF 와 같은 크기 · 베어링의 128(윤곽 위의 값)이고 텍셀이 네 배다 — 아틀라스 자리 계산만 보는 테스트용이다. 횟수는 여기서(부른 스레드) 센다. */
        unique_ptr<IGlyphOutline> loadOutline( FontFaceID face, uint32 glyphIndex, GlyphFieldType type, const SDFRasterParams& params ) override
        {
            if ( ContainerUtil::contains( _mapFace, face ) == false )
                return nullptr;
            ++_rasterizeCount;
            if ( type == GlyphFieldType::MSDF )
                ++_msdfRasterizeCount;
            const bool    bSpace  = glyphIndex == ' ';
            const float32 advance = bSpace ? kSpaceAdvance : kGlyphAdvance;
            return make_unique<Outline>( bSpace ? 0u : _sdfSize, SDFGlyphBitmap::getFieldBytesPerTexel( type ), advance * static_cast<float32>( params._pixelSize ), _bFillByGlyphIndex ? static_cast<uint8>( glyphIndex ) : kFieldValue, _bakedCount );
        }
        /** @brief 비트맵을 128 대신 글리프 번호의 아래 바이트로 채웁니다(어느 글리프의 바이트가 그 자리에 있는지 보는 테스트). */
        void fillByGlyphIndex() { _bFillByGlyphIndex = true; }

    private:
        static constexpr uint8 kFieldValue = 128; ///< 윤곽 위의 거리값

        /** @brief 한 값으로 채운 비트맵을 내는 가짜 윤곽입니다. */
        class Outline final : public IGlyphOutline
        {
        public:
            Outline( uint32 size, uint32 texelBytes, float32 advancePx, uint8 value, atomic<uint32>& bakedCount )
                : _size{ size }
                , _texelBytes{ texelBytes }
                , _advancePx{ advancePx }
                , _value{ value }
                , _bakedCount{ bakedCount }
            {
            }

            [[nodiscard]] bool rasterize( SDFGlyphBitmap& outBitmap ) override
            {
                outBitmap._bytes.assign( static_cast<size_t>( _size ) * _size * _texelBytes, _value );
                outBitmap._bearingPx = float2{ 0.0f, static_cast<float32>( _size ) };
                outBitmap._advancePx = _advancePx;
                outBitmap._width     = _size;
                outBitmap._height    = _size;
                _bakedCount.fetch_add( 1, std::memory_order_acq_rel );
                return true;
            }

        private:
            uint32          _size;
            uint32          _texelBytes;
            float32         _advancePx;
            uint8           _value;
            atomic<uint32>& _bakedCount; ///< 래스터라이저의 횟수(굽는 워커가 올린다)
        };

        /** @brief 단순 셰이퍼 결과에 래스터라이저의 위치 조정을 얹습니다. */
        class OffsetShaper final : public ITextShaper
        {
        public:
            void shape( const IFontRasterizer& rasterizer, const ShapingRun& run, vector<ShapedGlyph>& inoutListGlyph ) const override
            {
                const size_t first = inoutListGlyph.size();
                _simple->shape( rasterizer, run, inoutListGlyph );
                const float2& offset = static_cast<const FakeFontRasterizer&>( rasterizer ).getShapingOffset();
                for ( size_t index = first; index < inoutListGlyph.size(); ++index )
                {
                    inoutListGlyph[index]._offset = offset;
                }
            }

        private:
            unique_ptr<ITextShaper> _simple{ sw::ITextShaperTestAccess::createSimple() };
        };

        static uint64 makePairKey( uint32 left, uint32 right ) { return ( static_cast<uint64>( left ) << 32 ) | right; }

        unordered_map<string, FakeFontFaceDesc>     _mapConfigByPath{};
        unordered_map<FontFaceID, FakeFontFaceDesc> _mapFace{};
        unordered_map<uint64, float32>              _mapKerning{};
        uint32                                      _nextFaceID{ 1 };
        uint32                                      _rasterizeCount{ 0 };
        uint32                                      _msdfRasterizeCount{ 0 };
        uint32                                      _sdfSize{ kSDFSize };
        float32                                     _glyphHeightEm{ 0.7f };
        uint32                                      _loadCount{ 0 };
        bool                                        _bFillByGlyphIndex{ false }; ///< `fillByGlyphIndex`
        float2                                      _shapingOffset{};
        atomic<uint32>                              _bakedCount{ 0 };        ///< 윤곽들이 굽는 스레드에서 올린다
        mutable atomic<uint32>                      _kerningQueryCount{ 0 }; ///< 배치기 여럿이 함께 묻는다
    };

    /**
     * @brief 가짜 래스터라이저를 든 FontSubsystem 을 세우는 도우미입니다. 카탈로그 면 경로마다 메모리 글꼴 한 바이트를 등록해 "파일" 이 읽히게 합니다.
     * @details 래스터라이저는 FontSubsystem 이 소유하므로, 설정을 고칠 포인터(`_pRasterizer`)를 따로 듭니다. 엔진의 `Fonts` 서브시스템은 건드리지 않는다(별도 인스턴스).
     */
    struct FakeFontSubsystemFixture
    {
        FakeFontRasterizer*       _pRasterizer; ///< FontSubsystem 이 소유한 가짜(설정을 고칠 때)
        unique_ptr<FontSubsystem> _fontService; ///< 테스트 대상

        /**
         * @param pLocalization 대체 목록을 묻는 곳. 기본은 없음(카탈로그 기본 연쇄만) — 엔진 범위의 것을 쓰면 그 문화권의 대체 가족(테스트 카탈로그에 없다)이
         *        경고를 내어 케이스가 실행 기계의 언어에 기댄다. 문화권을 보는 테스트만 자기 매니저를 넘긴다.
         */
        explicit FakeFontSubsystemFixture( const LocalizationSubsystem* pLocalization = nullptr )
            : _pRasterizer{ nullptr }
            , _fontService{}
        {
            unique_ptr<FakeFontRasterizer> rasterizer = make_unique<FakeFontRasterizer>();
            _pRasterizer                              = rasterizer.get();
            _fontService                              = make_unique<FontSubsystem>( std::move( rasterizer ), pLocalization );
        }

        /** @brief 카탈로그의 모든 저장소 면 경로를 메모리 글꼴로 등록하고 시작합니다. */
        [[nodiscard]] bool initialize( const FontCatalogDef& catalog ) const
        {
            for ( const FontFamilyDef& family : catalog._listFamily )
            {
                for ( const FontFaceDef& face : family._listFace )
                {
                    sw::FontSubsystemTestAccess::registerMemoryFontFile( *_fontService, face._path, vector<uint8>( 1, static_cast<uint8>( 1 ) ) );
                }
            }
            return sw::FontSubsystemTestAccess::initializeFromCatalog( *_fontService, catalog );
        }

        /**
         * @brief 엔진 프레임 루프처럼 글리프 캐시의 프레임 시계를 올립니다.
         * @details 엔진 루프 밖에서 UISubsystem 을 돌리는 테스트는 `update` 앞에서 프레임마다 부릅니다. 시계가 멈추면 글리프 래스터화 예산이
         *          되살아나지 않아 첫 예산 뒤의 글리프가 빠집니다.
         */
        void beginFrame() const { _fontService->getGlyphCache().beginFrame(); }

        /** @brief 기본 가족 @p defaultFamily 와 테스트 아틀라스 모양(`kTestGlyphAtlasLayout`)을 둔 빈 카탈로그입니다(가족은 `addFamily` 로 더한다). */
        static FontCatalogDef makeCatalog( const string& defaultFamily )
        {
            FontCatalogDef catalog{};
            catalog._defaultFamily          = defaultFamily;
            catalog._glyphAtlasPageSize     = kTestGlyphAtlasLayout._pageSize;
            catalog._glyphAtlasMaxPageCount = kTestGlyphAtlasLayout._maxPageCount;
            catalog._glyphRetainFrameCount  = kTestGlyphAtlasLayout._retainFrameCount;
            return catalog;
        }

        /** @brief 저장소 가족 하나(면 하나)를 카탈로그에 더합니다. */
        static void addFamily( FontCatalogDef& inoutCatalog, const string& name, const string& path, FontWeight weight = FontWeight::Regular )
        {
            FontFamilyDef family{};
            family._name = name;
            FontFaceDef face{};
            face._path   = path;
            face._weight = weight;
            family._listFace.push_back( face );
            inoutCatalog._listFamily.push_back( family );
        }
    };
} // namespace sw::test
