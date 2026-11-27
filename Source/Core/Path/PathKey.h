/**
 * @file PathKey.h
 * @brief 비교용으로 접은 경로 글의 형식 둘입니다. 에셋 id · 맵 키(`PathKey`, 늘 소문자)와 디스크 경로(`ComparableDiskPath`, 이 OS 의 대소문자 규칙)이고 `PathText` 만 만듭니다.
 * @details 접은 글로 디스크 경로의 포함 · 같음을 보면 리눅스에서 대소문자만 다른 바깥 폴더가 안으로 보인다(자동화 쓰기 문이 `Content/SCRATCH` 를
 *          사본으로 보고 열어 줬다). 그래서 이 형식은 어떤 글로도 암시적으로 바뀌지 않는다 — 디스크 판정(`PathText::isPathAtOrUnderRoot` 등, `string_view` 를 받는다)에도,
 *          `string x = normalizePath( … )` 같은 지역 변수에도 그대로 들어가지 않는다. 키 · id 로 꺼낼 때는 `str()` · `view()` 를 눈에 보이게 적는다
 *          (rvalue 의 `str()` 은 옮기므로 복사가 늘지 않는다). 디스크 경로끼리는 `PathText::makeComparableDiskPath`(OS 규칙)를 쓴다.
 *          언리얼은 패키지 이름을 대소문자 무시 `FName` 으로, 디스크 경로는 `FString` 으로 갈라 둔다. 여기서는 같은 가름을 형식으로 둔다.
 *          경로 구간 판정(`isAtOrUnderComponent` · `getSuffixAfterComponent`)은 이 두 형식의 멤버다 — 범용 `toLower` 글이나 키에서 꺼낸 `str()` 은
 *          `string` 이라 판정에 들어가지 않는다(컴파일 오류). 디스크 경로는 `ComparableDiskPath` 끼리, 에셋 id 는 `PathKey` 와 id 구간 상수로 견준다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Macros.h"

namespace sw
{
    namespace internal
    {
        /** @brief 글 @p path 가 @p component 자체이거나 `component/`(또는 `component\\`)로 시작하는지 봅니다 — 형식 있는 경로 구간 판정 둘이 함께 쓴다. */
        [[nodiscard]] inline bool isPathAtOrUnderComponentText( string_view path, string_view component ) noexcept
        {
            if ( path.size() < component.size() || path.compare( 0, component.size(), component ) != 0 )
                return false;
            return path.size() == component.size() || path[component.size()] == '/' || path[component.size()] == '\\';
        }
    } // namespace internal

    /**
     * @class PathKey
     * @brief 소문자 · `/` 로 접은 경로 키입니다. 만드는 길은 `PathText::normalizePath` 하나입니다.
     */
    class PathKey
    {
    public:
        /** @brief 빈 키입니다. */
        PathKey() = default;

        /** @brief 키 글입니다. 맵 키 · 에셋 id 로 쓰고 디스크 판정에는 넘기지 않는다. */
        [[nodiscard]] const string& str() const& noexcept { return _text; }
        /** @brief 임시 키의 글을 옮겨 꺼냅니다(복사하지 않는다). */
        [[nodiscard]] string str() && noexcept { return std::move( _text ); }
        /** @brief 키 글의 뷰입니다. */
        [[nodiscard]] string_view view() const noexcept { return _text; }
        /** @brief 널로 끝나는 키 글입니다. */
        [[nodiscard]] const utf8* c_str() const noexcept { return _text.c_str(); }
        /** @brief 비었는지 봅니다. */
        [[nodiscard]] bool empty() const noexcept { return _text.empty(); }
        /** @brief 이 에셋 id 가 id 구간 @p component(늘 소문자 상수 — `AssetPaths::kScratchDomain` 등) 자체이거나 `component/` 로 시작하는지 봅니다. */
        [[nodiscard]] bool isAtOrUnderComponent( string_view component ) const noexcept { return internal::isPathAtOrUnderComponentText( _text, component ); }
        /** @brief `component/` 뒤 부분입니다(`component` 만 있으면 빈 글). 앞이 `component` 인지는 `isAtOrUnderComponent` 로 먼저 본다. */
        [[nodiscard]] string getSuffixAfterComponent( string_view component ) const
        {
            const string_view text = _text;
            return text.size() <= component.size() ? string{} : string{ text.substr( component.size() + 1 ) }; // "component/" 를 건너뛴다
        }

        [[nodiscard]] bool operator==( const PathKey& other ) const noexcept { return _text == other._text; }
        [[nodiscard]] bool operator!=( const PathKey& other ) const noexcept { return _text != other._text; }

    private:
        friend struct PathText;

        explicit PathKey( string text ) noexcept
            : _text{ std::move( text ) }
        {
        }

    private:
        string _text;
    };

    /**
     * @class ComparableDiskPath
     * @brief 디스크 경로를 이 OS 의 비교 규칙으로 접은 글입니다 — 구분자 `/`, 끝 구분자 없음, 대소문자는 Windows 만 소문자로 접는다. 만드는 길은 `PathText::makeComparableDiskPath` 하나입니다.
     * @details 같은 형식끼리 `==` · `isAtOrUnderComponent` 로 견주면 포함 · 같음 판정이 OS 규칙을 따른다(감시 접두사처럼 미리 만들어 두는 자리).
     *          `PathKey`(늘 소문자)와 섞이지 않으므로 리눅스에서 대소문자만 다른 바깥 폴더를 안으로 보지 않는다. 집합 · 맵 키로 꺼낼 때는 `str()` 을 적는다.
     */
    class ComparableDiskPath
    {
    public:
        /** @brief 빈 경로입니다. */
        ComparableDiskPath() = default;

        /** @brief 비교 글입니다. 집합 · 맵 키로 쓰고, 경로 구간 판정에는 형식째 넘긴다. */
        [[nodiscard]] const string& str() const& noexcept { return _text; }
        /** @brief 임시 값의 글을 옮겨 꺼냅니다(복사하지 않는다). */
        [[nodiscard]] string str() && noexcept { return std::move( _text ); }
        /** @brief 비교 글의 뷰입니다. */
        [[nodiscard]] string_view view() const noexcept { return _text; }
        /** @brief 비었는지 봅니다. */
        [[nodiscard]] bool empty() const noexcept { return _text.empty(); }
        /** @brief 글 길이(바이트)입니다. 구분자만 바꾸고 대소문자만 접으므로 끝 구분자를 뗀 원래 경로와 길이가 같다. */
        [[nodiscard]] size_t size() const noexcept { return _text.size(); }
        /**
         * @brief 이 디스크 경로가 @p root 자체이거나 그 아래인지 봅니다(경로 구간 경계 기준 — `games` 와 `gamesfoo` 는 다르다). 둘 다 이 OS 의 규칙으로 접은 형식이다.
         * @note 접은 글을 `string` 으로 받지 않는다 — 범용 `toLower` 글 · `PathKey` 는 리눅스에서 대소문자를 잃어 바깥 폴더를 안으로 본다(컴파일 오류로 막는다).
         *       형식을 만들어 두지 않은 한 번의 판정은 `PathText::isPathAtOrUnderRoot` 를 쓴다.
         */
        [[nodiscard]] bool isAtOrUnderComponent( const ComparableDiskPath& root ) const noexcept { return internal::isPathAtOrUnderComponentText( _text, root._text ); }

        [[nodiscard]] bool operator==( const ComparableDiskPath& other ) const noexcept { return _text == other._text; }
        [[nodiscard]] bool operator!=( const ComparableDiskPath& other ) const noexcept { return _text != other._text; }

    private:
        friend struct PathText;

        explicit ComparableDiskPath( string text ) noexcept
            : _text{ std::move( text ) }
        {
        }

    private:
        string _text;
    };
} // namespace sw
