/**
 * @file SimpleTextShaper.cpp
 * @brief 단순 셰이퍼를 정의합니다. 코드 포인트에서 글리프(cmap)와 커닝을 구합니다. 합자, 위치 테이블, 결합 문자 겹쳐 그리기는 없습니다.
 * @details 라틴, 한글(완성형 음절), 한자, 가나는 이것으로 맞다. 아랍어 연결형, 인도계 문자, 합자, 결합 분음(U+0300..U+036F)은
 *          HarfBuzz 가 필요한 경계다. 결합 분음과 폭 없는 제어 문자는 글리프를 내지 않고 버린다.
 *          `ITextShaper::createSimple` 만 만들어 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/ITextShaper.h"
#include "Engine/Text/TextItemizer.h"

namespace sw
{
    /**
     * @class SimpleTextShaper
     * @brief cmap + 커닝 셰이퍼입니다(`ITextShaper` 의 기본 구현).
     */
    class SimpleTextShaper final : public ITextShaper
    {
    public:
        void shape( const IFontRasterizer& rasterizer, const ShapingRun& run, vector<ShapedGlyph>& inoutListGlyph ) const override;

    private:
        /** @brief 커닝 쌍의 값입니다. 처음 보는 쌍만 래스터라이저에 묻습니다(`getKerning` 은 면 잠금을 잡습니다). */
        float32 getOrCreateKerning( const IFontRasterizer& rasterizer, FontFaceID face, uint32 leftGlyph, uint32 rightGlyph ) const;

    private:
        // 셰이퍼는 배치 엔진마다 하나라 이 표는 한 스레드만 만진다. 면 번호는 다시 쓰지 않으므로 닫은 면의 칸은 남기만 한다.
        // shortcut: 본 쌍만큼 늘고 버리지 않는다, 커닝 표가 있는 CJK 글꼴에서 메모리가 문제가 되면 `LRUCache` 로 바꾼다
        mutable unordered_map<FontFaceID, unordered_map<uint64, float32>> _mapKerningByFace;
    };

    unique_ptr<ITextShaper> ITextShaper::createSimple()
    {
        return make_unique<SimpleTextShaper>();
    }

    float32 SimpleTextShaper::getOrCreateKerning( const IFontRasterizer& rasterizer, FontFaceID face, uint32 leftGlyph, uint32 rightGlyph ) const
    {
        unordered_map<uint64, float32>& mapKerning = _mapKerningByFace[face];
        const uint64                    pairKey    = MathUtil::packInt32Pair( static_cast<int32>( leftGlyph ), static_cast<int32>( rightGlyph ) );
        const auto                      iter       = mapKerning.find( pairKey );
        if ( iter != mapKerning.end() )
            return iter->second;
        const float32 kerning = rasterizer.getKerning( face, leftGlyph, rightGlyph );
        mapKerning.emplace( pairKey, kerning );
        return kerning;
    }

    void SimpleTextShaper::shape( const IFontRasterizer& rasterizer, const ShapingRun& run, vector<ShapedGlyph>& inoutListGlyph ) const
    {
        const bool bFaceKerns     = rasterizer.hasKerning( run._face );
        size_t     offset         = 0;
        uint32     previousGlyph  = 0;
        size_t     previousOutput = 0;
        bool       bHasPrevious   = false;
        while ( offset < run._text.size() )
        {
            const size_t clusterOffset = offset;
            const uint32 codepoint     = StringUtil::decodeUTF8( run._text, offset );
            // 폭 없는 문자(ZWJ, ZWNJ, 방향 제어, 변이 선택자, 결합 분음)는 단순 셰이퍼에서 글리프를 내지 않는다.
            if ( TextItemizer::isZeroWidth( codepoint ) )
                continue;
            ShapedGlyph glyph{};
            glyph._face = run._face;
            // 런의 면은 대체 연쇄가 골랐다 — 어느 면에도 없는 문자는 고를 때 경고(Text.GlyphMissing)했고 상자(.notdef)로 그린다.
            const optional<uint32> foundGlyph = rasterizer.findGlyphIndex( run._face, codepoint );
            glyph._glyphIndex                 = foundGlyph.has_value() ? *foundGlyph : IFontRasterizer::kNotdefGlyphIndex;
            glyph._cluster                    = run._byteOffset + static_cast<uint32>( clusterOffset );
            glyph._codepoint                  = codepoint;
            GlyphMetrics metrics{};
            if ( rasterizer.tryGetGlyphMetrics( run._face, glyph._glyphIndex, metrics ) )
                glyph._advance = metrics._advance;
            // 커닝 쌍은 눈에 보이는 (왼쪽, 오른쪽)이고 왼쪽 글리프의 전진에 더한다. RTL 런은 배치가 뒤집어 두므로 지금 글리프가 앞 글리프의 왼쪽에 선다.
            const bool bKerns = bFaceKerns && bHasPrevious && previousGlyph != 0 && glyph._glyphIndex != 0;
            if ( bKerns && run._direction == TextDirection::RightToLeft )
                glyph._advance += getOrCreateKerning( rasterizer, run._face, glyph._glyphIndex, previousGlyph );
            else if ( bKerns )
                inoutListGlyph[previousOutput]._advance += getOrCreateKerning( rasterizer, run._face, previousGlyph, glyph._glyphIndex );
            previousGlyph  = glyph._glyphIndex;
            previousOutput = inoutListGlyph.size();
            bHasPrevious   = true;
            inoutListGlyph.push_back( glyph );
        }
    }
} // namespace sw
