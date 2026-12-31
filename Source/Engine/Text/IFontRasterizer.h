/**
 * @file IFontRasterizer.h
 * @brief 폰트 래스터라이저 계약을 정의합니다. 폰트 바이트를 면으로 열고, 메트릭, 글리프 번호, 커닝을 답하고, 글리프를 SDF 로 래스터화합니다.
 * @details 구현은 FreeType 하나(`Text/Backend/FreeTypeRasterizer.cpp`)이고, 테스트는 결정적인 가짜 구현을 쓴다. 스레드: 게임 스레드 또는 합류까지 독점하는 UI 그리기 태스크에서만 부른다(면 하나는 한 번에
 *          한 스레드만 쓴다). 떼어 낸 윤곽(`IGlyphOutline`)의 굽기만 워커에서 나눠 돈다. 셰이핑은 이 계약이 아니라 `ITextShaper` 가 한다(HarfBuzz 를 그 자리에 끼운다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/MappedFile.h"
#include "Core/Memory/Memory.h"

#include "Engine/Text/FontFaceMetrics.h"

namespace sw
{
    class ITextShaper;

    /**
     * @brief 면을 연 파일 바이트와 그 파일 안의 면 번호입니다. 셰이퍼가 래스터라이저와 같은 면을 열려면 둘이 함께 있어야 한다
     *        (컬렉션 `.ttc` 에서 번호를 빠뜨리면 면 0 을 열어 글리프 번호가 다른 면의 것이 된다).
     */
    struct FontFaceBytes
    {
        vector<uint8> _bytes{};        ///< 읽어 온 파일 바이트(팩 · 메모리 글꼴). 비면 `_mappedFile` 이 바이트다
        MappedFile    _mappedFile{};   ///< 비춘 시스템 글꼴 파일(10 MB 를 넘는 CJK 글꼴을 힙에 들지 않는다)
        uint32        _faceIndex{ 0 }; ///< 컬렉션 안 면 번호(보통 0)

        /** @brief 파일 바이트입니다. 이 값이 사는 동안(옮겨도) 주소가 그대로입니다. */
        span<const uint8> getBytes() const { return _bytes.empty() ? _mappedFile.getBytes() : span<const uint8>{ _bytes.data(), _bytes.size() }; }
    };

    /**
     * @class IGlyphOutline
     * @brief 면에서 떼어 낸 글리프 윤곽 하나입니다(`IFontRasterizer::loadOutline`). 거리장 굽기가 글리프 값의 거의 전부라, 면을 만지는 짧은 읽기와 나눠 굽기만 워커로 보낸다.
     */
    class IGlyphOutline
    {
    public:
        IGlyphOutline()          = default;
        virtual ~IGlyphOutline() = default;

        IGlyphOutline( const IGlyphOutline& )            = delete;
        IGlyphOutline& operator=( const IGlyphOutline& ) = delete;

        /**
         * @brief 거리장을 굽습니다. 한 번만 부르며, 서로 다른 윤곽은 여러 스레드에서 함께 구워도 됩니다(면을 열고 닫거나 `loadOutline` 을 부르는 동안은 안 된다).
         * @return 실패면 false 를 반환하고 로그를 남깁니다. 공백처럼 윤곽이 빈 글리프는 true 이며 크기가 0 입니다.
         */
        [[nodiscard]] virtual bool rasterize( SDFGlyphBitmap& outBitmap ) = 0;
    };

    /**
     * @class IFontRasterizer
     * @brief 폰트 면과 글리프 래스터화를 담당하는 인터페이스입니다(언리얼 `FFreeTypeFace`, 유니티 `FontEngine` 에 해당).
     * @details const 조회(`find…` · `getKerning`)는 여러 스레드에서 함께 불러도 된다. 면을 열고 닫거나 래스터화하는 비 const 함수와는 겹치지 않게 부른다.
     */
    class SW_API IFontRasterizer
    {
    public:
        /** @brief 모든 폰트의 0 번 글리프(.notdef, 상자)입니다. 대체 연쇄 어디에도 없는 문자를 경고와 함께 이것으로 그린다. */
        static constexpr uint32 kNotdefGlyphIndex = 0;

        /** @brief 기본 구현(FreeType)을 만듭니다. 초기화에 실패하면 nullptr 입니다(이유는 로그). */
        static unique_ptr<IFontRasterizer> createDefault();

        IFontRasterizer()          = default;
        virtual ~IFontRasterizer() = default;

        IFontRasterizer( const IFontRasterizer& )            = delete;
        IFontRasterizer& operator=( const IFontRasterizer& ) = delete;
        IFontRasterizer( IFontRasterizer&& )                 = delete;
        IFontRasterizer& operator=( IFontRasterizer&& )      = delete;

        /**
         * @brief 폰트 파일 바이트에서 면 하나를 엽니다. 바이트는 면이 사는 동안 래스터라이저가 보관합니다.
         * @return 면 번호입니다. 열지 못하면 `kInvalidFontFaceID` 이며, 이유는 @p debugName 과 함께 로그에 남깁니다. 번호는 닫은 면의 것을 다시 주지 않습니다(셰이퍼의 커닝 캐시가 번호를 키로 씁니다).
         */
        [[nodiscard]] virtual FontFaceID loadFace( FontFaceBytes source, string_view debugName ) = 0;
        /** @brief 면을 닫습니다. 없는 번호면 아무것도 하지 않습니다. */
        virtual void unloadFace( FontFaceID face ) = 0;

        /** @brief 면의 세로 메트릭입니다. 없는 면이면 false. */
        [[nodiscard]] virtual bool tryGetFaceMetrics( FontFaceID face, FontFaceMetrics& outMetrics ) const = 0;
        /** @brief 코드 포인트의 글리프 번호입니다. 그 면에 없으면(.notdef 뿐) 비어 있으며, 대체 연쇄가 다음 면을 묻는 근거입니다. */
        [[nodiscard]] virtual optional<uint32> findGlyphIndex( FontFaceID face, uint32 codepoint ) const = 0;
        /** @brief 글리프 메트릭입니다. 없는 면이거나 없는 글리프면 false 입니다. */
        [[nodiscard]] virtual bool tryGetGlyphMetrics( FontFaceID face, uint32 glyphIndex, GlyphMetrics& outMetrics ) const = 0;
        /**
         * @brief 글리프의 윤곽 상자(거리 폭 · 여백 @p marginPx 포함)가 한 변 @p maxSidePx 래스터 픽셀을 넘으면 그 래스터 크기입니다. 들어가거나 메트릭을 못 읽으면 nullopt 입니다.
         * @details 글꼴 파일은 바깥 입력(콘텐츠 · 모드 팩 · 시스템 글꼴)이라 윤곽 상자가 얼마든 클 수 있고, 굽기는 그 넓이만큼 메모리와 시간을 쓴다(MSDF 는 텍셀 × 곡선) — 굽기 전에 본다.
         */
        [[nodiscard]] optional<float2> findOversizedOutline( FontFaceID face, uint32 glyphIndex, uint32 pixelSize, uint32 marginPx, uint32 maxSidePx ) const
        {
            GlyphMetrics metrics{};
            if ( tryGetGlyphMetrics( face, glyphIndex, metrics ) == false )
                return nullopt; // 굽기가 실패를 낸다
            const float2  size{ metrics._size._x * static_cast<float32>( pixelSize ) + static_cast<float32>( marginPx ),
                                metrics._size._y * static_cast<float32>( pixelSize ) + static_cast<float32>( marginPx ) };
            const float32 limit = static_cast<float32>( maxSidePx );
            const bool    bFits = size._x <= limit && size._y <= limit; // NaN(em 이 0 인 깨진 글꼴)은 거짓이다
            if ( bFits )
                return nullopt;
            return size;
        }
        /** @brief 면에 커닝 테이블이 있으면 true 입니다. 없으면 `getKerning` 은 늘 0 입니다. */
        [[nodiscard]] virtual bool hasKerning( FontFaceID face ) const = 0;
        /** @brief 두 글리프 사이 커닝(em 비율, 보통 음수)입니다. 테이블이 없으면 0 입니다. 잠금을 잡을 수 있으니 부르는 쪽이 쌍을 캐시합니다. */
        virtual float32 getKerning( FontFaceID face, uint32 leftGlyph, uint32 rightGlyph ) const = 0;
        /**
         * @brief 이 래스터라이저의 면을 셰이핑할 셰이퍼를 만듭니다. 셰이퍼는 면 바이트(`findFaceBytes`)로 자기 면을 만들기 때문에 바이트를 주는 래스터라이저가 고른다 —
         *        FreeType 은 이 빌드의 기본 셰이퍼(`ITextShaper::createDefault`, 복합 문자 빌드는 HarfBuzz)이고, 폰트 바이트가 없는 테스트의 가짜는 단순 셰이퍼다.
         */
        [[nodiscard]] virtual unique_ptr<ITextShaper> createShaper() const = 0;
        /** @brief 면을 열 때 받은 파일 바이트와 면 번호입니다(셰이퍼가 같은 면을 만듭니다). 없는 면이면 nullptr 입니다. */
        virtual const FontFaceBytes* findFaceBytes( FontFaceID face ) const = 0;

        /**
         * @brief 글리프의 윤곽을 면에서 떼어 냅니다. 굽기는 돌려준 값의 `rasterize` 가 합니다. 면보다 오래 두지 않습니다.
         * @details MSDF 는 RGBA8(RGB 멀티채널, A 일반 SDF)이고, 크기 · 베어링 · 전진은 SDF 와 같은 규약이라 같은 아틀라스 자리 계산을 쓴다.
         * @return 실패(없는 면, 윤곽 없는 비트맵 폰트)면 nullptr 이고 로그를 남깁니다.
         */
        [[nodiscard]] virtual unique_ptr<IGlyphOutline> loadOutline( FontFaceID face, uint32 glyphIndex, GlyphFieldType type, const SDFRasterParams& params ) = 0;
        /** @brief 글리프 하나를 이 스레드에서 SDF 로 굽습니다(`loadOutline` + `rasterize`). 실패면 false 입니다. */
        [[nodiscard]] bool rasterizeSDF( FontFaceID face, uint32 glyphIndex, const SDFRasterParams& params, SDFGlyphBitmap& outBitmap )
        {
            const unique_ptr<IGlyphOutline> outline = loadOutline( face, glyphIndex, GlyphFieldType::Sdf, params );
            return outline != nullptr && outline->rasterize( outBitmap );
        }
    };
} // namespace sw
