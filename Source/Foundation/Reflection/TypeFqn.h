/**
 * @file TypeFqn.h
 * @brief 형식의 정규 이름(FQN)을 컴파일러 함수 시그니처에서 상수 평가로 잘라 냅니다(`ReflectTypeName` · `typeFqn<T>`). 레지스트리 없이 쓰는 잎 헤더입니다.
 * @details `ReflectedValue.h` 처럼 `TypeRegistry.h` 를 끌지 않는 헤더의 템플릿도 부른다 — 템플릿이 부르는 이름은 정의 앞에 선언돼 있어야 한다
 *          (Linux clang 의 2단계 이름 찾기, Windows 는 같은 규칙을 컴파일러 플래그로 지킨다).
 *          시그니처는 `__PRETTY_FUNCTION__` 하나다. 컴파일러는 clang 하나(clang-cl 포함)라 Windows · Linux 가 같은 꼴(`[E = sw::Foo]`)을 준다(`Clang.cmake`).
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @brief 함수 시그니처에서 자른 형식의 정규 이름(`sw::Foo`)을 담습니다. 자르기는 상수 평가라 시그니처 모양이 다르면 컴파일 오류다(빈 이름으로 조용히 지나지 않는다).
     * @details 두 입구가 같은 자르기를 쓴다.
     *          - `REFLECT_BODY` 의 `swStaticTypeName()`(생성자): `StaticType()` 의 놓친 경로가 이 이름으로 레지스트리를 찾아 헤더 인라인으로 끝난다. 생성 .cpp 의
     *            함수로 두면 형식에 모듈 API 매크로가 없을 때 다른 모듈에서 링크가 진다(언리얼은 UHT 가 `StaticClass` 에 모듈 API 를 붙여 막는 자리). 생성 코드가
     *            이 이름이 파서의 FQN 과 같은지 `static_assert` 로 본다.
     *          - `typeFqn<E>()`(`fromTemplateArgument`): 템플릿 인자 `[E = …]` 의 이름.
     *          이름 없는 이름공간 마디(`(anonymous namespace)::`)는 파서 FQN 처럼 빼고 나머지 글(템플릿 인자 · 함수 형식)은 그대로 옮긴다.
     */
    struct ReflectTypeName
    {
        static constexpr size_t kCapacity = 512;

        utf8   _text[kCapacity]{};
        size_t _length{ 0 };

        /** @brief `swStaticTypeName()` 의 시그니처에서 그 함수를 품은 형식의 이름을 자릅니다. */
        constexpr explicit ReflectTypeName( const utf8* pSignature )
        {
            constexpr utf8   kMarker[]           = "::swStaticTypeName(";
            constexpr utf8   kAnonymousScope[]   = "(anonymous ";
            constexpr size_t kAnonymousScopeSize = sizeof( kAnonymousScope ) - 1;
            const size_t     markerAt            = find( pSignature, kMarker );
            size_t           begin               = markerAt;
            while ( begin > 0 )
            {
                const utf8 character = pSignature[begin - 1];
                // 이름 없는 이름공간 마디만 띄어쓰기를 품는다
                const bool bAnonymousSpace =
                    character == ' ' && begin >= kAnonymousScopeSize && startsWith( pSignature + begin - kAnonymousScopeSize, kAnonymousScope );
                const bool bPlainSpace         = character == ' ' && bAnonymousSpace == false;
                const bool bPointerOrReference = character == '*' || character == '&';
                if ( bPlainSpace || bPointerOrReference )
                    break;
                --begin;
            }
            appendScopes( pSignature, begin, markerAt );
        }

        /** @brief 함수 템플릿 시그니처 끝의 템플릿 인자(`… [E = sw::Foo]`)에서 그 형식의 이름을 자릅니다(`typeFqn<E>`). */
        static constexpr ReflectTypeName fromTemplateArgument( const utf8* pSignature )
        {
            constexpr utf8  kMarker[] = "[E = ";
            ReflectTypeName name{};
            const size_t    begin = find( pSignature, kMarker ) + sizeof( kMarker ) - 1;
            size_t          end   = begin;
            while ( pSignature[end] != '\0' )
            {
                ++end;
            }
            // 템플릿 인자 목록은 시그니처 맨 끝의 `]` 로 닫힌다 — 형식 이름 안의 `]`(배열)를 끝으로 읽지 않는다.
            if ( end == begin || pSignature[end - 1] != ']' )
                failMalformedSignature();
            name.appendScopes( pSignature, begin, end - 1 );
            return name;
        }

        constexpr const utf8* c_str() const noexcept { return _text; }
        constexpr size_t      size() const noexcept { return _length; }

        constexpr bool isSame( const utf8* pText ) const noexcept
        {
            for ( size_t index = 0; index < _length; ++index )
            {
                if ( pText[index] != _text[index] )
                    return false;
            }
            return pText[_length] == '\0';
        }

        /** @brief 상수가 아닌 함수입니다. 시그니처 모양이 다르거나 이름이 너무 길면 상수 평가가 멈추고 컴파일 오류에 이 이름이 보인다. */
        static void failMalformedSignature() noexcept {}

    private:
        constexpr ReflectTypeName() = default;

        /**
         * @brief 시그니처 `[begin, end)` 를 이름으로 옮깁니다. 이름 없는 이름공간 마디(`(anonymous namespace)::`)만 빼고 나머지는 그대로다.
         * @details 괄호를 모두 마디로 읽어 빼면 함수 형식 인자(`Delegate<void (int)>`)가 잘려 다른 형식과 같은 이름이 된다.
         */
        constexpr void appendScopes( const utf8* pSignature, const size_t begin, const size_t end )
        {
            constexpr utf8   kAnonymousScope[]   = "(anonymous namespace)::";
            constexpr size_t kAnonymousScopeSize = sizeof( kAnonymousScope ) - 1;
            for ( size_t index = begin; index < end; )
            {
                if ( index + kAnonymousScopeSize <= end && startsWith( pSignature + index, kAnonymousScope ) )
                {
                    index += kAnonymousScopeSize;
                    continue;
                }
                const utf8 character = pSignature[index];
                if ( _length + 1 >= kCapacity )
                    failMalformedSignature();
                _text[_length++] = character;
                ++index;
            }
            if ( _length == 0 )
                failMalformedSignature();
        }

        static constexpr bool startsWith( const utf8* pText, const utf8* pPrefix ) noexcept
        {
            for ( ; *pPrefix != '\0'; ++pText, ++pPrefix )
            {
                if ( *pText != *pPrefix )
                    return false;
            }
            return true;
        }

        static constexpr size_t find( const utf8* pText, const utf8* pNeedle )
        {
            for ( size_t index = 0; pText[index] != '\0'; ++index )
            {
                if ( startsWith( pText + index, pNeedle ) )
                    return index;
            }
            failMalformedSignature();
            return 0;
        }
    };

    /** @brief 형식 @p E 의 정규 이름(FQN)입니다. 파서 FQN · `swStaticTypeName()` 과 같은 자르기다. */
    template <typename E>
    hashed_string typeFqn()
    {
        constexpr ReflectTypeName  kName = ReflectTypeName::fromTemplateArgument( __PRETTY_FUNCTION__ );
        static const hashed_string kFqn( kName.c_str(), static_cast<uint32>( kName.size() ) );
        return kFqn;
    }
} // namespace sw
