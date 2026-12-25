/**
 * @file PathRules.h
 * @brief 경로 글 규칙의 몸통입니다(구분자 · 뿌리 길이 · 끝 구분자 · 부모 · 파일 이름 · 확장자 점, 이 OS 의 대소문자 · 고유 구분자). 규칙마다 여기 한 곳이다.
 * @details 경로 값 형식(`AbsolutePath` · `DiskPath`, Path 층)과 경로 글 함수(`PathUtil`, File 층)가 같은 규칙을 따로 들면 한쪽만 고쳐 어긋난다(드라이브 루트 ·
 *          UNC 뿌리 · 점으로 시작하는 이름의 확장자가 둘 사이에서 달랐다). Path 층이 File 층보다 아래라 몸통을 이 층에 두고 둘 다 이것을 부른다.
 *          로그 · 디스크를 쓰지 않는 순수 함수다. 언리얼 `FPaths` 의 내부 규칙(`GetPath` · `GetExtension`)을 한 곳에 두는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    /** @brief 경로 글 규칙의 몸통입니다. 받는 글은 `/` · `\` 를 모두 구분자로 본다. */
    struct PathRules
    {
        /** @brief 이 OS 의 파일 시스템이 경로의 대소문자를 가리지 않는지입니다(Windows NTFS 기본). */
        static constexpr bool kPathsAreCaseInsensitive =
#if defined( SW_PLATFORM_WINDOWS )
            true;
#elif defined( SW_PLATFORM_POSIX )
            false;
#else
    #error "Unsupported platform"
#endif
        /** @brief 이 OS 의 고유 구분자입니다. */
        static constexpr utf8 kNativeSeparator =
#if defined( SW_PLATFORM_WINDOWS )
            '\\';
#elif defined( SW_PLATFORM_POSIX )
            '/';
#else
    #error "Unsupported platform"
#endif

        /** @brief 경로 구분자 글자들입니다(`find_first_of` · 나누기용). */
        static constexpr string_view kSeparators{ "/\\" };

        /** @brief 디스크 비교 규칙의 글자 하나입니다(`\` → `/`, 대소문자는 Windows 만 접는다). 글자마다 1:1 이라 접은 글은 길이가 같다. 디스크 경로의 같음 판정과 비교용 글이 모두 이것을 쓴다. */
        [[nodiscard]] static utf8 foldDiskPathChar( utf8 ch ) noexcept
        {
            if ( ch == '\\' )
                return '/';
            return kPathsAreCaseInsensitive ? CharUtil::toLower( ch ) : ch;
        }

        /** @brief 두 글을 `foldDiskPathChar` 로 접어 견줍니다. 접은 글을 만들지 않아 할당이 없습니다. 끝 구분자는 떼지 않으므로 부르는 쪽이 맞춰 넘긴다. */
        [[nodiscard]] static bool isSameFoldedDiskText( string_view lhs, string_view rhs ) noexcept
        {
            if ( lhs.size() != rhs.size() )
                return false;
            for ( size_t index = 0; index < lhs.size(); ++index )
            {
                if ( foldDiskPathChar( lhs[index] ) != foldDiskPathChar( rhs[index] ) )
                    return false;
            }
            return true;
        }

        /** @brief @p path 가 드라이브 표기(`C:`, ASCII 영문자 하나와 `:`)로 시작하는지 봅니다. 뒤가 구분자인지(`C:/` 절대 · `C:foo` 드라이브 상대)는 부르는 쪽이 가른다. */
        [[nodiscard]] static constexpr bool hasDrivePrefix( string_view path ) noexcept { return path.size() >= 2 && CharUtil::isAlpha( path[0] ) && path[1] == ':'; }

        /** @brief @p path 가 UNC 모양(구분자 둘 뒤에 구분자 아닌 글자)으로 시작하는지 봅니다. `//` · `///` 는 서버 이름이 없어 아니다. */
        [[nodiscard]] static constexpr bool hasServerPrefix( string_view path ) noexcept
        {
            return path.size() >= 3 && CharUtil::isPathSeparator( path[0] ) && CharUtil::isPathSeparator( path[1] ) && CharUtil::isPathSeparator( path[2] ) == false;
        }

        /**
         * @brief @p path 를 구분자(`/` · `\`)로 나눈 구간마다 @p callback( string_view component ) 을 부릅니다. 할당하지 않습니다.
         * @details 빈 구간(`a//b` · 앞뒤 구분자)도 넘긴다 — 정규화 · `..` 판정이 빈 구간을 제 규칙으로 다룬다. 나누기는 `StringUtil::forEachToken` 이고
         *          콜백이 `bool` 을 돌려주면 false 에서 멈춘다. 언리얼 `FPathViews::IterateComponents` 자리다.
         */
        template <typename TCallback>
        static void forEachComponent( string_view path, TCallback&& callback )
        {
            StringUtil::forEachToken( path, kSeparators, StringSplitParams{}, std::forward<TCallback>( callback ) );
        }

        /**
         * @brief @p path 의 조상 폴더마다 안쪽부터 @p callback( string_view folder ) 을 부릅니다(`a/b/c.x` → `a/b`, `a`). 할당하지 않습니다.
         * @details 글 맨 앞 구분자는 조상이 아니다(`/a/b` → `/a` 만). 콜백이 `bool` 을 돌려주면 false 에서 멈춘다. 언리얼 `FPathViews::IterateAncestors` 자리다.
         *          뒤에서 오르는 걸음이라 앞에서 나누는 `forEachComponent` 위에 두지 않는다.
         */
        template <typename TCallback>
        static void forEachAncestorFolder( string_view path, TCallback&& callback )
        {
            for ( size_t separator = path.find_last_of( kSeparators ); separator != string_view::npos && separator > 0; separator = path.find_last_of( kSeparators, separator - 1 ) )
            {
                if ( StringUtil::invokeTokenCallback( callback, path.substr( 0, separator ) ) == false )
                    return;
            }
        }

        /**
         * @brief @p path 의 뿌리 길이입니다 — `/`(1) · `C:/`(3) · Windows UNC `//서버/`(서버 이름 뒤 구분자까지, 없으면 글 전체). 상대 경로 · `C:foo` 는 0 입니다.
         * @details POSIX 의 `//x` 는 뿌리 `/` 하나다(UNC 는 Windows 만). UNC 는 서버 이름이 있어야 해서 `//` · `///` 도 뿌리 `/` 하나다.
         */
        [[nodiscard]] static size_t getRootLength( string_view path ) noexcept
        {
            if ( path.empty() )
                return 0;
#if defined( SW_PLATFORM_WINDOWS )
            if ( hasServerPrefix( path ) )
            {
                const size_t serverEnd = path.find_first_of( kSeparators, 2 );
                return serverEnd == string_view::npos ? path.size() : serverEnd + 1;
            }
            const bool bDriveRoot = hasDrivePrefix( path ) && path.size() >= 3 && CharUtil::isPathSeparator( path[2] );
            if ( bDriveRoot )
                return 3;
#endif
            return CharUtil::isPathSeparator( path[0] ) ? 1 : 0;
        }

        /** @brief 끝의 구분자를 뗀 뷰입니다. 뿌리(`/` · `C:/` · UNC 뿌리)는 남긴다 — `C:` 는 그 드라이브의 현재 폴더라 다른 경로다. 여러 구분자는 모두 뗀다(`a//` → `a`). */
        [[nodiscard]] static string_view trimTrailingSlashes( string_view path ) noexcept
        {
            const size_t rootLength = getRootLength( path );
            const size_t floor      = rootLength > 1 ? rootLength : 1;
            while ( path.size() > floor && CharUtil::isPathSeparator( path.back() ) )
            {
                path.remove_suffix( 1 );
            }
            return path;
        }

        /**
         * @brief @p path 의 부모 길이입니다(그 앞부분이 부모다). 끝 구분자는 무시하고, 부모가 뿌리면 뿌리 길이(`/a` → `/`, `C:/a` → `C:/`)입니다.
         * @return 뿌리 자신 · 구분자가 없는 한 구간 · 빈 글은 부모가 없어 `string_view::npos` 입니다.
         */
        [[nodiscard]] static size_t findParentLength( string_view path ) noexcept
        {
            const size_t      rootLength = getRootLength( path );
            const string_view trimmed    = trimTrailingSlashes( path );
            if ( trimmed.size() <= rootLength )
                return string_view::npos; // 뿌리의 부모는 없다 — 위로 오르는 걸음이 빈 글에서 멈춘다
            const size_t separator = trimmed.find_last_of( kSeparators );
            if ( separator == string_view::npos )
                return string_view::npos;
            return separator + 1 <= rootLength ? rootLength : separator;
        }

        /** @brief 파일 이름이 시작하는 자리입니다(마지막 구분자 다음, 없으면 0). */
        [[nodiscard]] static size_t findFileNameStart( string_view path ) noexcept
        {
            const size_t separator = path.find_last_of( kSeparators );
            return separator == string_view::npos ? 0 : separator + 1;
        }

        /**
         * @brief 확장자의 점 자리입니다(마지막 `.` — 파일 이름 안이어야 한다). 없으면 `string_view::npos` 입니다.
         * @details 점으로 시작하는 이름(`.gitignore`)은 이름 전체가 확장자다 — 언리얼 `FPaths::GetExtension` 과 같은 규칙이고, 확장자로 고르는 호출(`hasExtension` 등)이 그 이름을 놓치지 않는다.
         */
        [[nodiscard]] static size_t findExtensionDot( string_view path ) noexcept
        {
            const size_t dot = path.find_last_of( '.' );
            return dot == string_view::npos || dot < findFileNameStart( path ) ? string_view::npos : dot;
        }
    };
} // namespace sw
