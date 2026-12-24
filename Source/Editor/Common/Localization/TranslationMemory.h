/**
 * @file TranslationMemory.h
 * @brief 번역 메모리를 정의합니다. 원문과 번역 쌍을 문화권마다 모아 두고(`tm/<culture>.tm.xml`), 새 원문이나 바뀐 원문에 같거나 비슷한 이전 번역을 미리 채웁니다.
 * @details 수집(`--gather-text`)과 가져오기(`--import-po`)가 지금 원문의 번역(Current)을 쌍으로 넣으므로, 원문이 바뀌거나 키가 사라진 뒤에도 이전 쌍이 남는다.
 *          - 정확히 같은 원문은 그대로 채우고 지금 원문의 번역으로 받는다.
 *          - 정규화(대소문자, 공백, 끝 문장부호)가 같거나 유사도가 `kFuzzyThreshold` 이상이면 채우되 검토 표시(review)를 붙인다(화면에 나오지 않으며, PO 의 `#, fuzzy` 에 해당한다).
 *          유사도는 정규화한 글자열의 편집 거리(레벤슈타인, UTF-8 글자 단위)로 측정한다. 상용 CAT 도구(memoQ, Trados)의 퍼지 일치와 같은 생각이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class DiskPath;
    /** @brief 번역 메모리 파일의 `<entry source text>` 한 줄입니다. */
    REFLECT()
    struct TranslationMemoryEntryShape
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _source{};
        PROPERTY( Required )
        string _text{};
    };

    /** @brief `<entries>` 안에 되풀이하는 줄 원소의 이름입니다. */
    REFLECT()
    struct TranslationMemoryEntryListShape
    {
        REFLECT_BODY();

        PROPERTY( HandRead )
        vector<TranslationMemoryEntryShape> _entry{};
    };

    /** @brief 번역 메모리 파일 루트(`<TranslationMemory culture><entries>`)의 모양입니다. 항목 목록은 원문마다 손으로 읽는다. */
    REFLECT()
    struct TranslationMemoryFileShape
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _culture{};
        PROPERTY( HandRead )
        vector<TranslationMemoryEntryShape> _entries{}; ///< 줄은 `<entry>`(`TranslationMemoryEntryListShape`)다
    };

    /** @brief 번역 메모리에서 찾은 것입니다. */
    struct TranslationMemoryMatch
    {
        string  _text;          ///< 이전 번역입니다.
        string  _matchedSource; ///< 그 번역의 원문입니다.
        float32 _score{ 0.0f }; ///< 1 이면 정확히 같습니다.
        bool    _bExact{ false };
    };
} // namespace sw

namespace sw
{
    /**
     * @class TranslationMemory
     * @brief 문화권 하나의 원문 → 번역 쌍입니다. `<TranslationMemory culture="ko"><entries><entry source="…" text="…" /></entries></TranslationMemory>`
     */
    class SW_EDITOR_API TranslationMemory
    {
    public:
        static constexpr const utf8* kExtension = ".tm.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `TranslationMemory.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDef kAssetType{ "TranslationMemory", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };
        static constexpr const utf8*  kFolderName     = "tm";
        static constexpr float32      kFuzzyThreshold = 0.75f;

        /** @brief 글을 읽습니다. 틀리면 그 까닭이고 내용은 그대로입니다. */
        [[nodiscard]] expected<void> loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 파일을 읽습니다. 못 읽거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFromFile( const DiskPath& absolutePath );
        string                       saveToString() const;
        [[nodiscard]] bool           saveToFile( const AbsolutePath& absolutePath ) const;

        /** @brief 쌍을 넣습니다(같은 원문이면 번역을 바꿉니다). 바뀌었으면 true 입니다. */
        bool addPair( string_view source, string_view text );
        /** @brief 가장 비슷한 쌍을 찾습니다. @p minScore 미만이면 false 입니다. */
        [[nodiscard]] bool findBestMatch( string_view source, TranslationMemoryMatch& outMatch, float32 minScore = kFuzzyThreshold ) const;
        /** @brief 번역이 @p text 인 쌍의 원문을 찾습니다(낡은 번역의 이전 원문이며, PO `#| msgid` 에 씁니다). 없으면 빈 값입니다. */
        string findSourceOfText( string_view text ) const;

        /** @brief 비교용으로 정규화합니다. ASCII 소문자로 바꾸고, 공백 묶음을 하나로 줄이고, 앞뒤 공백과 끝 문장부호(. ! ? : …)를 뗍니다. */
        static string normalizeSource( string_view source );
        /** @brief 0..1 유사도입니다. 1 - 편집 거리 / 긴 쪽 글자 수(UTF-8 글자 단위)로 계산합니다. */
        static float32 computeSimilarity( string_view lhs, string_view rhs );

        const string& getCulture() const { return _culture; }
        void          setCulture( string_view culture );
        size_t        getEntryCount() const { return _mapSourceToText.size(); }

    private:
        /** @brief 원문 하나의 번역과 그 원문의 정규화 글입니다. 정규화는 넣을 때 한 번 한다 — 퍼지 찾기가 키마다 모든 쌍을 다시 정규화하지 않게. */
        struct Entry
        {
            string _text;
            string _normalizedSource;
        };

    private:
        string             _culture;
        map<string, Entry> _mapSourceToText;
    };
} // namespace sw
