#include "pch.h"

#if defined( SW_TEXT_COMPLEX_SHAPING )
    #include "Core/Container/unordered_map.h"
    #include "Core/Log/Logger.h"
    #include "Core/String/StringUtil.h"

    #include "Engine/Text/HarfBuzz/ComplexTextShaperUtil.h"
    #include "Engine/Text/IFontRasterizer.h"

    #include <hb.h> // 할당을 바꾸는 길이 빌드 매크로(`hb_malloc_impl`)뿐이라 vcpkg 바이너리는 CRT 힙을 쓴다(https://github.com/harfbuzz/harfbuzz/blob/15.1.0/src/hb.hh)

namespace sw
{
    namespace
    {
        /**
         * @class HarfBuzzTextShaper
         * @brief `ITextShaper` 의 HarfBuzz 구현입니다. 면마다 `hb_font` 하나를 캐시합니다(게임 스레드 — 래스터라이저와 같은 규칙).
         * @details 결과는 `ITextShaper` 계약대로 논리 순서다. HarfBuzz 는 RTL 런을 눈에 보이는 순서로 내므로 뒤집어 붙인다(배치가 다시 뒤집는다).
         *          길이는 em 비율이다 — 글꼴 단위(upem)로 셰이핑하고 upem 으로 나눈다. y 오프셋은 `ShapedGlyph::_offset` 계약대로 위가 + 인 HarfBuzz 값 그대로 넘긴다.
         *          출처: https://harfbuzz.github.io/harfbuzz-hb-font.html#hb-glyph-extents-t (위로 자라는 좌표계)
         *          문자 체계 · 언어는 짐작하지 않고 정해 넘긴다(체계는 런 안에서 HarfBuzz 의 유니코드 표로 끊고, 언어는 런이 준다).
         */
        class HarfBuzzTextShaper final : public ITextShaper
        {
        public:
            HarfBuzzTextShaper() = default;
            ~HarfBuzzTextShaper() override
            {
                for ( [[maybe_unused]] auto& [face, entry] : _mapFont )
                {
                    hb_font_destroy( entry._pFont );
                }
            }

            void shape( const IFontRasterizer& rasterizer, const ShapingRun& run, vector<ShapedGlyph>& inoutListGlyph ) const override
            {
                const FontEntry* pEntry = getOrCreateFont( rasterizer, run._face );
                if ( pEntry == nullptr || run._text.empty() )
                    return;

                // 언어는 런이 준다. `hb_buffer_guess_segment_properties` 는 비운 언어를 프로세스 기본 로캘로 채워 기계마다 `locl` 글리프가 갈린다.
                // 출처: https://harfbuzz.github.io/harfbuzz-hb-buffer.html#hb-buffer-guess-segment-properties
                const string_view   languageTag = run._language.empty() ? string_view{ "und" } : run._language;
                const hb_language_t language    = hb_language_from_string( languageTag.data(), static_cast<int32>( languageTag.size() ) );
                // 한 면 · 한 방향의 런에도 문자 체계가 섞일 수 있다(한글 글꼴의 라틴 글자). 문자 체계마다 끊어 셰이핑해야 그 체계의 GSUB · GPOS 가 붙는다.
                // 공통(숫자 · 구두점) · 상속(결합 부호)은 앞 조각에 붙이고, 맨 앞의 공통은 처음 나온 체계를 따른다(UAX #24 의 보통 처리).
                hb_unicode_funcs_t* pUnicode     = hb_unicode_funcs_get_default();
                size_t              segmentStart = 0;
                hb_script_t         script       = HB_SCRIPT_COMMON;
                size_t              offset       = 0;
                while ( offset < run._text.size() )
                {
                    const size_t      start         = offset;
                    const hb_script_t charScript    = hb_unicode_script( pUnicode, StringUtil::decodeUTF8( run._text, offset ) );
                    const bool        bSharedScript = charScript == HB_SCRIPT_COMMON || charScript == HB_SCRIPT_INHERITED || charScript == HB_SCRIPT_UNKNOWN;
                    if ( bSharedScript || charScript == script )
                        continue;
                    if ( script != HB_SCRIPT_COMMON )
                    {
                        shapeSegment( *pEntry, run, segmentStart, start, script, language, inoutListGlyph );
                        segmentStart = start;
                    }
                    script = charScript;
                }
                shapeSegment( *pEntry, run, segmentStart, run._text.size(), script, language, inoutListGlyph );
            }

        private:
            struct FontEntry
            {
                hb_font_t*   _pFont{ nullptr };
                const uint8* _pBytes{ nullptr }; ///< 면을 만든 바이트 — 같은 번호에 다른 바이트가 오면(면을 닫고 다시 열었다) 다시 만든다
                size_t       _byteCount{ 0 };
                uint32       _upem{ 1 };
            };

            /** @brief 런의 [@p segmentStart, @p segmentEnd) 바이트를 문자 체계 @p script 로 셰이핑해 논리 순서로 붙입니다. 앞뒤 글은 문맥(아랍 문자 잇기)으로 준다. */
            static void shapeSegment( const FontEntry& entry, const ShapingRun& run, size_t segmentStart, size_t segmentEnd, hb_script_t script, hb_language_t language,
                                      vector<ShapedGlyph>& inoutListGlyph )
            {
                hb_buffer_t* pBuffer = hb_buffer_create();
                // 클러스터는 넘긴 글 머리부터의 바이트 위치다 — 조각을 잘라 넘기지 않고 런 전체와 조각 범위를 넘겨 런 기준을 지킨다.
                hb_buffer_add_utf8( pBuffer, run._text.data(), static_cast<int32>( run._text.size() ), static_cast<uint32>( segmentStart ), static_cast<int32>( segmentEnd - segmentStart ) );
                hb_buffer_set_direction( pBuffer, run._direction == TextDirection::RightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR );
                hb_buffer_set_script( pBuffer, script );
                hb_buffer_set_language( pBuffer, language );
                hb_shape( entry._pFont, pBuffer, nullptr, 0 );

                uint32                     glyphCount = 0;
                const hb_glyph_info_t*     pInfo      = hb_buffer_get_glyph_infos( pBuffer, &glyphCount );
                const hb_glyph_position_t* pPosition  = hb_buffer_get_glyph_positions( pBuffer, &glyphCount );
                const float32              invUpem    = 1.0f / static_cast<float32>( entry._upem );
                for ( uint32 glyphIndex = 0; glyphIndex < glyphCount; ++glyphIndex )
                {
                    // RTL 은 눈에 보이는 순서로 나왔다 — 끝에서부터 읽어 논리 순서로 붙인다.
                    const uint32 source = run._direction == TextDirection::RightToLeft ? glyphCount - 1 - glyphIndex : glyphIndex;
                    size_t       cursor = pInfo[source].cluster;
                    ShapedGlyph  glyph{};
                    glyph._face       = run._face;
                    glyph._glyphIndex = pInfo[source].codepoint; // 셰이핑 뒤의 codepoint 칸은 글리프 번호다
                    glyph._cluster    = run._byteOffset + pInfo[source].cluster;
                    glyph._codepoint  = cursor < run._text.size() ? StringUtil::decodeUTF8( run._text, cursor ) : 0u;
                    glyph._advance    = static_cast<float32>( pPosition[source].x_advance ) * invUpem;
                    glyph._offset     = float2{ static_cast<float32>( pPosition[source].x_offset ) * invUpem, static_cast<float32>( pPosition[source].y_offset ) * invUpem };
                    inoutListGlyph.push_back( glyph );
                }
                hb_buffer_destroy( pBuffer );
            }

            const FontEntry* getOrCreateFont( const IFontRasterizer& rasterizer, FontFaceID face ) const
            {
                const FontFaceBytes* pSource = rasterizer.findFaceBytes( face );
                if ( pSource == nullptr || pSource->getBytes().empty() )
                {
                    SW_LOG_ERROR_ID( "HarfBuzzTextShaper.TextFaceNoFont", "Text face %# has no font bytes to shape with", face.getValue() );
                    return nullptr;
                }
                const span<const uint8> bytes      = pSource->getBytes();
                const auto              it         = _mapFont.find( face );
                const bool              bSameBytes = it != _mapFont.end() && it->second._pBytes == bytes.data() && it->second._byteCount == bytes.size();
                if ( bSameBytes )
                    return &it->second;
                if ( it != _mapFont.end() )
                {
                    hb_font_destroy( it->second._pFont );
                    _mapFont.erase( it );
                }
                // 바이트는 래스터라이저가 면이 사는 동안 들고 있다 — 읽기 전용으로 빌린다(복사하지 않는다).
                hb_blob_t* pBlob = hb_blob_create( reinterpret_cast<const utf8*>( bytes.data() ), static_cast<uint32>( bytes.size() ), HB_MEMORY_MODE_READONLY,
                                                   nullptr, nullptr );
                // 컬렉션(.ttc)이면 래스터라이저가 연 면 번호로 연다 — 면 0 을 열면 글리프 번호가 FreeType 이 그리는 면과 어긋난다. 컬렉션이 아니면 번호는 무시된다.
                // 출처: https://harfbuzz.github.io/harfbuzz-hb-face.html#hb-face-create
                hb_face_t* pFace = hb_face_create( pBlob, pSource->_faceIndex );
                hb_blob_destroy( pBlob );
                FontEntry entry;
                entry._upem  = hb_face_get_upem( pFace );
                entry._pFont = hb_font_create( pFace );
                hb_face_destroy( pFace );
                if ( entry._upem == 0 )
                {
                    SW_LOG_ERROR_ID( "HarfBuzzTextShaper.TextFaceNoUnits", "Text face %# has no units per em - it cannot be shaped", face.getValue() );
                    hb_font_destroy( entry._pFont );
                    return nullptr;
                }
                hb_font_set_scale( entry._pFont, static_cast<int32>( entry._upem ), static_cast<int32>( entry._upem ) );
                entry._pBytes    = bytes.data();
                entry._byteCount = bytes.size();
                return &_mapFont.emplace( face, entry ).first->second;
            }

        private:
            mutable unordered_map<FontFaceID, FontEntry> _mapFont;
        };
    } // namespace

    unique_ptr<ITextShaper> ComplexTextShaperUtil::create()
    {
        return make_unique<HarfBuzzTextShaper>();
    }
} // namespace sw
#endif
