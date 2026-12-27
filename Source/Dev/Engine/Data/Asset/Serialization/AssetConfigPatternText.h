/**
 * @file AssetConfigPatternText.h
 * @brief 설정 JSON 글에서 키 길이 가리키는 glob 패턴 글을 모읍니다. 어느 파일의 어느 키인지는 규칙 데이터(`AssetReferenceConfigPattern`)가 정해 형식 하나로 읽을 수 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class JSONDocument;

    /** @brief 키 길이 가리키는 객체 하나의 패턴 글입니다. */
    struct AssetConfigPatternValues
    {
        vector<string> _listPattern;
        vector<string> _listWithin; ///< 같은 객체의 담기 패턴(키가 없으면 비어 있다)
    };

    /**
     * @class AssetConfigPatternText
     * @brief 파싱한 설정 글 하나입니다. 여러 키 길을 물어도 한 번만 파싱한다.
     */
    class AssetConfigPatternText
    {
    public:
        /** @brief @p text 를 파싱합니다. JSON 이 아니면 없음입니다(구문 오류는 문서가 알린다). */
        [[nodiscard]] static optional<AssetConfigPatternText> parse( string_view text );
        ~AssetConfigPatternText();

        AssetConfigPatternText( const AssetConfigPatternText& )            = delete;
        AssetConfigPatternText& operator=( const AssetConfigPatternText& ) = delete;
        AssetConfigPatternText( AssetConfigPatternText&& ) noexcept;
        AssetConfigPatternText& operator=( AssetConfigPatternText&& ) noexcept;

        /** @brief 점으로 이은 키 @p keyPath 의 글(하나 또는 배열)을 그것을 든 객체마다 모읍니다. 가는 길의 배열은 원소마다 내려간다. @p withinKey 는 같은 객체의 담기 패턴 키(비면 안 본다)다. */
        vector<AssetConfigPatternValues> collectPatterns( string_view keyPath, string_view withinKey ) const;

    private:
        explicit AssetConfigPatternText( unique_ptr<JSONDocument> document );

    private:
        unique_ptr<JSONDocument> _document;
    };
} // namespace sw
