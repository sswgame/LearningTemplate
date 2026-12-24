/**
 * @file ReflectionIntellisense.h
 * @brief 편집기(clangd)에서만 리플렉션 어노테이션 인자를 C++ 식으로 풀어, 키 완성 · 호버를 줍니다.
 * @details `ReflectionMacros.h` 가 `SW_REFLECT_INTELLISENSE`(`.clangd` 가 정의)일 때만 include 합니다. Visual Studio IntelliSense 는 아직 쓰지 않습니다.
 *          컴파일러 빌드와 ReflectionParser 는 이 파일을 읽지 않으므로 빌드 산출물과 생성 코드는 바뀌지 않습니다.
 *
 *          매크로마다 그 자리에 `static_assert` 하나를 둡니다. 부르지 않는 람다 안의 검사용 구조체이고, 인자를 그 함수 본문의 `use( 인자 )` 로 풉니다.
 *          구조체가 키를 정적 멤버로 가진 `attr::*Keys` 를 상속하므로 인자 위치에서 키가 먼저 찾아집니다(완성 · 호버).
 *          REFLECT · PROPERTY · ENUM · REFLECT_CONTAINER 의 값은 뒤에 선언될 이름(열거자 `Invalid = Unknown`, 메서드 `ReadValidate = validateFoo`)이나
 *          단위 철자(`Units = m`)일 수 있어 모르는 이름은 템플릿 인스턴스화로 미룹니다(MS 호환 모드의 dependent base 찾기). 그래서 이 넷의 키 오타는
 *          편집기가 잡지 않고 ReflectionParser 가 "모르는 키" 로 거절합니다(같은 검사를 두 곳에 두지 않는다).
 *          FUNCTION 은 값에 모르는 이름이 오지 않으므로 미루지 않고(STRICT), 오타는 그 자리의 "undeclared identifier" 오류입니다.
 *          키 목록은 `AnnotationKey.h` 가 정본 표 `PredefinedAnnotationField.xxx` 를 펼쳐 만듭니다.
 *          값 형식은 검사하지 않습니다. 값이 매크로보다 앞에 선언된 메서드 이름이면 그 이름이 식이 될 수 없어 편집기가 오류로 보입니다.
 *          빌드에는 영향이 없습니다.
 */
#pragma once
#include "Foundation/Reflection/AnnotationKey.h"

namespace sw::reflect::attr
{
    /** @brief 인자 식을 받기만 합니다. 부르지 않습니다. */
    template <typename... T>
    constexpr bool use( const T&... ) noexcept
    {
        return true;
    }
} // namespace sw::reflect::attr

// 검사용 구조체는 부르지 않는 제네릭 람다 안의 지역 클래스다. 이름 없는 람다라 같은 범위에 몇 개가 있어도 겹치지 않는다
// (__COUNTER__ 로 지은 이름은 clangd 가 프리앰블과 본 파일을 따로 세어 겹친다).
#define SW_REFLECT_ATTR_STRICT_OPEN( keys ) \
    static_assert( ( (void)[] {                                                                  \
                         struct SwReflectAttributeCheck : ::sw::reflect::attr::keys                   \
                         {                                                                      \
                             [[maybe_unused]] static void check()                                              \
                             {                                                                  \
                                 (void)::sw::reflect::attr::use(
#define SW_REFLECT_ATTR_STRICT_CLOSE \
    );                               \
    }                                \
    }                                \
    ;                                \
    },                               \
                     true ),         \
                   "" );

// 지역 클래스가 람다 인자 타입(dependent)을 상속하므로 모르는 이름은 MS 호환 모드의 dependent base 찾기로 미뤄진다.
// 인자를 사이에 끼우는 여는 · 닫는 조각으로 나눈 것은 빈 인자를 `...` 뒤 자리에 넘기지 않기 위해서다(C++17 에서 경고).
#define SW_REFLECT_ATTR_DEFERRED_OPEN( keys )                                                         \
    _Pragma( "clang diagnostic push" ) _Pragma( "clang diagnostic ignored \"-Wmicrosoft-template\"" )         \
    static_assert( ( (void)[]( auto swDeferred ) {                                                            \
                         struct SwReflectAttributeCheck : ::sw::reflect::attr::keys, decltype( swDeferred )        \
                         {                                                                                    \
                             [[maybe_unused]] static void check()                                                            \
                             {                                                                                \
                                 (void)::sw::reflect::attr::use(
#define SW_REFLECT_ATTR_DEFERRED_CLOSE \
    );                                 \
    }                                  \
    }                                  \
    ;                                  \
    },                                 \
                     true ),           \
                   "" );               \
    _Pragma( "clang diagnostic pop" )

#undef REFLECT
#undef PROPERTY
#undef FUNCTION
#undef ENUM
#undef REFLECT_CONTAINER

#define REFLECT( ... )                           \
    SW_REFLECT_ATTR_DEFERRED_OPEN( ReflectKeys ) \
    __VA_ARGS__ SW_REFLECT_ATTR_DEFERRED_CLOSE
#define ENUM( ... )                           \
    SW_REFLECT_ATTR_DEFERRED_OPEN( EnumKeys ) \
    __VA_ARGS__ SW_REFLECT_ATTR_DEFERRED_CLOSE
// `PROPERTY( Interface = I )` 의 값은 형식 이름이라 식으로 풀 수 없다 — 첫 키가 Interface 면 검사하지 않는다(키 · 값 검사는 ReflectionParser).
#define SW_PROPERTY_FIRST( first, ... )  first
#define SW_PROPERTY_SECOND( a, b, ... )  b
#define SW_PROPERTY_PROBE_Interface      ~, 1,
#define SW_PROPERTY_PASTE_PROBE( first ) SW_PROPERTY_PROBE_##first
#define SW_PROPERTY_PICK( ... )          SW_PROPERTY_SECOND( __VA_ARGS__ )
#define SW_PROPERTY_IS_PORT( first )     SW_PROPERTY_PICK( SW_PROPERTY_PASTE_PROBE( first ), 0, ~)
#define SW_PROPERTY_CHECK_1( ... )
#define SW_PROPERTY_CHECK_0( ... )                \
    SW_REFLECT_ATTR_DEFERRED_OPEN( PropertyKeys ) \
    __VA_ARGS__ SW_REFLECT_ATTR_DEFERRED_CLOSE
#define SW_PROPERTY_CHECK_PASTE( flag ) SW_PROPERTY_CHECK_##flag
#define SW_PROPERTY_CHECK( flag )       SW_PROPERTY_CHECK_PASTE( flag )
#define PROPERTY( ... )                 SW_PROPERTY_CHECK( SW_PROPERTY_IS_PORT( SW_PROPERTY_FIRST( __VA_ARGS__, ~) ) )( __VA_ARGS__ )
// `[[nodiscard]] FUNCTION( … ) bool f();` 처럼 속성이 앞에 온다. `static_assert` 앞의 속성은 구문 오류라 검사를 `bool` 정적 함수 안에 둔다(속성은 그 함수에 붙는다).
#define SW_REFLECT_ATTR_CHECK_NAME_JOIN( line ) swReflectAttributeCheck##line
#define SW_REFLECT_ATTR_CHECK_NAME( line )      SW_REFLECT_ATTR_CHECK_NAME_JOIN( line )
#define FUNCTION( ... )                                       \
    static bool SW_REFLECT_ATTR_CHECK_NAME( __LINE__ )()      \
    {                                                         \
        SW_REFLECT_ATTR_STRICT_OPEN( FunctionKeys )           \
        __VA_ARGS__ SW_REFLECT_ATTR_STRICT_CLOSE return true; \
    }
#define REFLECT_CONTAINER( ... ) SW_REFLECT_ATTR_DEFERRED_OPEN( ContainerKeys ) __VA_ARGS__ SW_REFLECT_ATTR_DEFERRED_CLOSE
