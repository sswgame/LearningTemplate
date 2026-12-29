/**
 * @file AnnotationKey.h
 * @brief 리플렉션 어노테이션 키를 편집기 자동완성에 제공합니다.
 * @details 어노테이션 키는 `PredefinedAnnotationField.xxx`에서, 넷 역할 · 컨테이너 종류는 각각 `PredefinedFunctionNetRole.xxx`,
 *          `PredefinedContainerCategory.xxx`의 정본에서 가져옵니다.
 *          이 파일은 `ReflectionIntellisense.h`에서만 포함하며, 빌드와 ReflectionParser는 읽지 않습니다.
 */
#pragma once

namespace sw::reflect::attr
{
    /** @brief 키 하나. `Key = 값` 의 값은 무엇이든 받습니다(값 형식은 ReflectionParser 가 검사합니다). */
    struct AnnotationKey
    {
        /** @brief `Key = 값` 을 식으로 받습니다. */
        template <typename T>
        constexpr const AnnotationKey& operator=( T&& ) const noexcept
        {
            return *this;
        }

        /** @brief 인자 식을 받기만 합니다. 부르지 않습니다(`ReflectionIntellisense.h` 의 검사용 구조체만 씁니다). */
        template <typename... T>
        static constexpr bool use( const T&... ) noexcept
        {
            return true;
        }
    };

    // 표 한 줄 → 스코프 하나의 키. `SW_ATTR_IN_<Scope>` 다섯을 블록마다 고른 스코프만 펼치게 다시 정의한다.
#define REGISTER_ANNOTATION_FIELD( Scope, Key, Member, Emit )        SW_ATTR_IN_##Scope( Key )
#define REGISTER_ANNOTATION_FIELD_FN( Scope, Key, Member, Fn, Emit ) SW_ATTR_IN_##Scope( Key )
#define SW_ATTR_MEMBER( Key )                                        static constexpr AnnotationKey Key{};
#define SW_ATTR_SKIP( Key )

#define SW_ATTR_IN_Reflect    SW_ATTR_MEMBER
#define SW_ATTR_IN_Enum       SW_ATTR_SKIP
#define SW_ATTR_IN_Enumerator SW_ATTR_SKIP
#define SW_ATTR_IN_Property   SW_ATTR_SKIP
#define SW_ATTR_IN_Function   SW_ATTR_SKIP
    /** @brief `REFLECT( … )` 의 키입니다. */
    struct ReflectKeys
    {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };
#undef SW_ATTR_IN_Reflect
#define SW_ATTR_IN_Reflect SW_ATTR_SKIP

#undef SW_ATTR_IN_Enum
#define SW_ATTR_IN_Enum SW_ATTR_MEMBER
    /** @brief `ENUM( … )` 의 키입니다. */
    struct EnumKeys
    {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };
#undef SW_ATTR_IN_Enum
#define SW_ATTR_IN_Enum SW_ATTR_SKIP

#undef SW_ATTR_IN_Property
#define SW_ATTR_IN_Property SW_ATTR_MEMBER
    /** @brief `PROPERTY( … )` 의 키입니다. 단위 철자(`Units = mm`)는 멤버로 두지 않는다. 값 자리의 모르는 이름은 미뤄지고, 철자는 ReflectionParser 가 `kArrReflectUnit` 으로 검사한다. */
    struct PropertyKeys
    {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };
#undef SW_ATTR_IN_Property
#define SW_ATTR_IN_Property SW_ATTR_SKIP

#undef SW_ATTR_IN_Function
#define SW_ATTR_IN_Function SW_ATTR_MEMBER
    /** @brief `FUNCTION( … )` 의 키와 넷 역할 이름(단독 토큰 `Server` 등)입니다. 표의 `NetRole` 줄도 멤버가 되지만 소스에는 역할 이름을 적는다. */
    struct FunctionKeys
    {
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
#define REGISTER_FUNCTION_NET_ROLE( Name ) static constexpr AnnotationKey Name{};
#include "Core/ReflectionSchema/PredefinedFunctionNetRole.xxx"
#undef REGISTER_FUNCTION_NET_ROLE
        static constexpr AnnotationKey Wall{}; // `Clock = Wall` 의 값 철자
    };
#undef SW_ATTR_IN_Function

#undef SW_ATTR_IN_Reflect
#undef SW_ATTR_IN_Enum
#undef SW_ATTR_IN_Enumerator
#undef SW_ATTR_IN_Property

#undef REGISTER_ANNOTATION_FIELD
#undef REGISTER_ANNOTATION_FIELD_FN
#undef SW_ATTR_MEMBER
#undef SW_ATTR_SKIP

    /** @brief `REFLECT_CONTAINER( 종류[, 래퍼] )` 의 종류입니다. 둘째 인자는 래퍼 이름(`Deque` → DequeWrapper)입니다. */
    struct ContainerKeys
    {
#define REGISTER_CONTAINER_CATEGORY( Name ) static constexpr AnnotationKey Name{};
#include "Core/ReflectionSchema/PredefinedContainerCategory.xxx"
#undef REGISTER_CONTAINER_CATEGORY
    };
} // namespace sw::reflect::attr
