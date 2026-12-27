/**
 * @file PathKey.h
 * @brief 비교용으로 접은 경로 글의 형식 `FoldedPath<TFold>` 와 그 별칭 둘입니다. 에셋 id · 맵 키(`PathKey`, 늘 소문자)와 디스크 경로(`ComparableDiskPath`, 이 OS 의 대소문자 규칙)이고 `PathUtil` 만 만듭니다.
 * @details 접은 글로 디스크 경로의 포함 · 같음을 보면 리눅스에서 대소문자만 다른 바깥 폴더가 안으로 보인다(자동화 쓰기 문이 대소문자만 다른 `SCRATCH` 폴더를
 *          사본으로 보고 열어 줬다). 그래서 이 형식은 어떤 글로도 암시적으로 바뀌지 않는다. 디스크 판정(`PathUtil::isPathUnderRoot` 등, `string_view` 를 받는다)에도,
 *          `string x = normalizePath( … )` 같은 지역 변수에도 그대로 들어가지 않는다. 키 · id 로 꺼낼 때는 `str()` · `view()` 를 눈에 보이게 적는다
 *          (rvalue 의 `str()` 은 옮기므로 복사가 늘지 않는다). 디스크 경로끼리는 `PathUtil::makeComparableDiskPath`(OS 규칙)를 쓴다.
 *          언리얼은 패키지 이름을 대소문자 무시 `FName` 으로, 디스크 경로는 `FString` 으로 갈라 둔다. 여기서는 같은 가름을 접기 태그로 둔다.
 *          몸통은 하나이고, 태그가 다르면 다른 형식이라 서로 바뀌지 않는다(섞으면 컴파일 오류, 아래 static_assert).
 *          경로 구간 판정(`isAtOrUnderComponent` · `getSuffixAfterComponent`)은 멤버다. 범용 `toLower` 글이나 키에서 꺼낸 `str()` 은
 *          `string` 이라 판정에 들어가지 않는다(컴파일 오류). 디스크 경로는 `ComparableDiskPath` 끼리, 에셋 id 는 `PathKey` 와 id 구간 상수로 견준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Path/PathRules.h"

#include <type_traits>

namespace sw
{
    /** @brief 소문자 · `/` 로 접는 규칙입니다(`PathUtil::normalizePath`). id 구간 상수가 늘 소문자라 글 구간과 견줄 수 있다. */
    struct LowercaseFold
    {
        static constexpr bool kTextComponent = true;
    };

    /** @brief 이 OS 의 디스크 비교 규칙입니다(`PathUtil::makeComparableDiskPath`: 구분자 `/`, 끝 구분자 없음, 대소문자는 Windows 만 접는다). 같은 규칙으로 접은 경로끼리만 견준다. */
    struct DiskCaseFold
    {
        static constexpr bool kTextComponent = false;
    };

    /**
     * @class FoldedPath
     * @brief 비교용으로 접은 경로 글입니다. 접는 규칙은 태그 @p TFold 가 정하고, 만드는 길은 `PathUtil` 하나입니다. 파일 머리말 참고.
     * @tparam TFold `LowercaseFold`(`PathKey`) · `DiskCaseFold`(`ComparableDiskPath`)
     */
    template <typename TFold>
    class FoldedPath
    {
    public:
        /** @brief 빈 경로입니다. */
        FoldedPath() = default;

        /** @brief 접은 글입니다. 집합 · 맵 키 · 에셋 id 로 쓰고, 디스크 판정에는 넘기지 않는다. */
        [[nodiscard]] const string& str() const& noexcept { return _text; }
        /** @brief 임시 값의 글을 옮겨 꺼냅니다(복사하지 않는다). */
        [[nodiscard]] string str() && noexcept { return std::move( _text ); }
        /** @brief 접은 글의 뷰입니다. */
        [[nodiscard]] string_view view() const noexcept { return _text; }
        /** @brief 널로 끝나는 접은 글입니다. */
        [[nodiscard]] const utf8* c_str() const noexcept { return _text.c_str(); }
        /** @brief 비었는지 봅니다. */
        [[nodiscard]] bool empty() const noexcept { return _text.empty(); }
        /** @brief 글 길이(바이트)입니다. 구분자만 바꾸고 대소문자만 접으므로 원래 글(디스크 경로는 끝 구분자를 뗀 글)과 길이가 같다. */
        [[nodiscard]] size_t size() const noexcept { return _text.size(); }
        /** @brief 해시 열쇠(`DefaultHash`)입니다. 접힌 글의 해시라 맵 · 집합의 키로 그대로 쓴다(`str()` 로 꺼내 `string` 키를 만들지 않는다). */
        [[nodiscard]] uint64 computeHash() const { return static_cast<uint64>( DefaultHash<string>{}( _text ) ); }

        /**
         * @brief 이 경로가 @p root 자체이거나 그 아래인지 봅니다(경로 구간 경계 기준: `games` 와 `gamesfoo` 는 다르다). 둘 다 같은 규칙으로 접은 형식이다.
         * @note 디스크 경로는 접은 글을 `string` 으로 받지 않는다. 범용 `toLower` 글 · `PathKey` 는 리눅스에서 대소문자를 잃어 바깥 폴더를 안으로 본다(컴파일 오류로 막는다).
         *       형식을 만들어 두지 않은 한 번의 판정은 `PathUtil::isPathUnderRoot` 를 쓴다.
         */
        [[nodiscard]] bool isAtOrUnderComponent( const FoldedPath& root ) const noexcept { return isAtOrUnderText( root._text ); }
        /** @brief 이 에셋 id 가 id 구간 @p component(늘 소문자, `AssetPaths::getDomainName` 등) 자체이거나 `component/` 로 시작하는지 봅니다. `PathKey` 에만 있다. */
        template <typename T = TFold, std::enable_if_t<T::kTextComponent, int> = 0>
        [[nodiscard]] bool isAtOrUnderComponent( string_view component ) const noexcept
        {
            return isAtOrUnderText( component );
        }
        /** @brief `component/` 뒤 부분입니다(`component` 만 있으면 빈 글). 앞이 `component` 인지는 `isAtOrUnderComponent` 로 먼저 본다. `PathKey` 에만 있다. */
        template <typename T = TFold, std::enable_if_t<T::kTextComponent, int> = 0>
        [[nodiscard]] string getSuffixAfterComponent( string_view component ) const
        {
            const string_view text = _text;
            return text.size() <= component.size() ? string{} : string{ text.substr( component.size() + 1 ) }; // "component/" 를 건너뛴다
        }

        [[nodiscard]] bool operator==( const FoldedPath& other ) const noexcept { return _text == other._text; }
        [[nodiscard]] bool operator!=( const FoldedPath& other ) const noexcept { return _text != other._text; }

    private:
        friend struct PathUtil;

        explicit FoldedPath( string text ) noexcept
            : _text{ std::move( text ) }
        {
        }

        /** @brief 글이 @p component 자체이거나 `component/`(또는 `component\\`)로 시작하는지 봅니다. 구분자로 끝나는 루트(`/` · `c:/`)는 그 뒤가 곧 아래다. */
        [[nodiscard]] bool isAtOrUnderText( string_view component ) const noexcept
        {
            const string_view path = _text;
            if ( path.size() < component.size() || path.compare( 0, component.size(), component ) != 0 )
                return false;
            const bool bComponentEndsWithSeparator = component.empty() == false && CharUtil::isPathSeparator( component.back() );
            return path.size() == component.size() || bComponentEndsWithSeparator || CharUtil::isPathSeparator( path[component.size()] );
        }

    private:
        string _text;
    };

    /** @brief 소문자 · `/` 로 접은 경로 키입니다. 만드는 길은 `PathUtil::normalizePath` 하나입니다. */
    using PathKey = FoldedPath<LowercaseFold>;
    /** @brief 디스크 경로를 이 OS 의 비교 규칙으로 접은 글입니다. 만드는 길은 `PathUtil::makeComparableDiskPath` 하나입니다(감시 접두사처럼 미리 만들어 두는 자리). */
    using ComparableDiskPath = FoldedPath<DiskCaseFold>;

    // 규칙이 다른 두 형식이 서로 바뀌면 리눅스에서 대소문자만 다른 바깥 폴더를 안으로 본다.
    static_assert( std::is_convertible_v<PathKey, ComparableDiskPath> == false && std::is_convertible_v<ComparableDiskPath, PathKey> == false &&
                       std::is_convertible_v<string, PathKey> == false && std::is_convertible_v<string_view, ComparableDiskPath> == false,
                   "folded paths are made only by PathUtil and never convert" );
} // namespace sw
