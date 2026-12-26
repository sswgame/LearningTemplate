/**
 * @file source_location.h
 * @brief 부른 자리(파일 · 줄 · 함수)를 값으로 받는 `sw::source_location` 입니다. C++20 `std::source_location` 과 멤버가 같습니다.
 * @details C++17 에는 std 짝이 없어 기본은 자체 구현이고, `SW_ENABLE_STL_SOURCE_LOCATION` 을 켜면 std 형식의 별칭이다(CMake 옵션이 그 구성만 C++20 으로 짓는다).
 *          std 로 바꿔 끼우려고 std 에 없는 멤버 · 생성자(파일 · 줄로 짓기)는 두지 않는다. 자리를 넘기는 함수는 파일 · 줄로 풀지 않고 이 값을 그대로 넘긴다.
 *          `__FILE__` · `__func__` 를 바로 쓰지 않는다(`cpp-style` 규칙 23 강제). `__LINE__` 은 매크로가 이름을 이어 붙일 때(`SW_CONCAT`)만 쓴다 — 전처리기 토큰이 필요하다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#if defined( SW_ENABLE_STL_SOURCE_LOCATION )
    #include <source_location>
    #if !defined( __cpp_lib_source_location )
        #error "SW_ENABLE_STL_SOURCE_LOCATION needs std::source_location (C++20) - configure with the CMake option of the same name"
    #endif
#endif

namespace sw
{
#if defined( SW_ENABLE_STL_SOURCE_LOCATION )
    using source_location = std::source_location;
#else
    /**
     * @class source_location
     * @brief 부른 자리입니다. 기본 생성한 값은 모르는 자리이고 줄이 0 입니다(파일 · 함수는 빈 글).
     * @details 함수의 기본 인자에 `source_location::current()` 를 두면 그 함수를 부른 자리가 들어와, 자리를 넘기려고 매크로로 감싸지 않아도 된다.
     *          `__builtin_FILE` 류는 clang · MSVC(2019 16.6 부터)가 C++17 에서도 부른 자리로 푼다.
     *          로그 매크로(`SW_LOG_*`)는 이것으로 함수가 되지 못한다. 태그(`SW_LOG_TAG`)가 타깃마다 PCH 뒤에 다시 정의돼 헤더의 기본 인자에는 PCH 의 것이 굳고, 함수 인자는 상세도 검사 전에 평가된다.
     */
    class source_location
    {
    public:
        constexpr source_location() noexcept = default;

        /** @brief 부른 자리입니다. 인자는 넘기지 않는다(std 도 구현마다 달라 넘기면 바꿔 끼울 수 없다). 함수 밖에서 부르면 함수 이름은 빈 글입니다. */
        [[nodiscard]] static constexpr source_location current( const utf8* pFile = __builtin_FILE(), const utf8* pFunction = __builtin_FUNCTION(), uint32 line = __builtin_LINE(),
                                                                uint32 column = __builtin_COLUMN() ) noexcept
        {
            source_location location;
            location._pFile     = pFile;
            location._pFunction = pFunction;
            location._line      = line;
            location._column    = column;
            return location;
        }

        [[nodiscard]] constexpr uint32 line() const noexcept { return _line; }
        [[nodiscard]] constexpr uint32 column() const noexcept { return _column; }
        /** @brief 소스 파일 경로입니다. 저장소 루트 기준 상대 경로다(`Clang.cmake` 의 -fmacro-prefix-map). */
        [[nodiscard]] constexpr const utf8* file_name() const noexcept { return _pFile; }
        /** @brief 함수 이름입니다. 글의 꼴은 구현이 정한다 — 자체 구현은 이름만, std 구성은 서명 전체라 글을 견주지 않는다. */
        [[nodiscard]] constexpr const utf8* function_name() const noexcept { return _pFunction; }

    private:
        const utf8* _pFile{ "" };
        const utf8* _pFunction{ "" };
        uint32      _line{ 0 };
        uint32      _column{ 0 };
    };
#endif
} // namespace sw
