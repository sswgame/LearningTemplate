/**
 * @file ContainerKind.h
 * @brief 리플렉션 컨테이너 종류 열거와 식별자 글 변환입니다. 프로퍼티 기술(`PropertyInfo.h`)이 값으로 들어 래퍼 템플릿(`IContainerWrapper.h`)과 나눴다.
 * @details 반사 코드 생성기(ReflectionParser)는 Core 만 링크하므로 생성기와 런타임(Foundation/Reflection)이 함께 읽는 스키마 값은 Core 에 둔다
 *          (C++ 판 언리얼 UHT 가 CoreUObject 를 링크해 `EPropertyFlags` 를 엔진과 함께 쓴 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"

namespace sw
{
    /// @brief 컨테이너 종류입니다. 목록은 PredefinedContainerKind.xxx 에 있습니다.
    enum class ContainerKind : uint8
    {
#define REGISTER_CONTAINER_KIND( Name ) Name,
#include "Core/Predefined/PredefinedContainerKind.xxx"

#undef REGISTER_CONTAINER_KIND
        Count ///< 종류 수(이름 표의 크기). 리플렉션 데이터에 적지 않는다
    };

    /** @brief 식별자 문자열을 ContainerKind로 파싱합니다. */
    [[nodiscard]] inline bool tryParseContainerKind( string_view spelling, ContainerKind& outKind ) noexcept
    {
#define REGISTER_CONTAINER_KIND( Name ) \
    if ( spelling == #Name )            \
    {                                   \
        outKind = ContainerKind::Name;  \
        return true;                    \
    }
#include "Core/Predefined/PredefinedContainerKind.xxx"

#undef REGISTER_CONTAINER_KIND
        return false;
    }

    /** @brief 문자열로 변환합니다. */
    inline const utf8* toString( const ContainerKind kind ) noexcept
    {
        switch ( kind )
        {
#define REGISTER_CONTAINER_KIND( Name ) \
    case ContainerKind::Name:           \
        return #Name;
#include "Core/Predefined/PredefinedContainerKind.xxx"

#undef REGISTER_CONTAINER_KIND
            case ContainerKind::Count:
                break;
        }
        return constant::reflection::kNone;
    }

    /** @brief .gen.cpp 에 넣을 `sw::ContainerKind::X` 표현식 */
    inline const utf8* toCppExpr( const ContainerKind kind ) noexcept
    {
        switch ( kind )
        {
#define REGISTER_CONTAINER_KIND( Name ) \
    case ContainerKind::Name:           \
        return "sw::ContainerKind::" #Name;
#include "Core/Predefined/PredefinedContainerKind.xxx"

#undef REGISTER_CONTAINER_KIND
            case ContainerKind::Count:
                break;
        }
        return "sw::ContainerKind::None";
    }

    /** @brief ContainerKind의 기본 래퍼 stem (Map / Vector). */
    inline const utf8* defaultContainerWrapperStem( const ContainerKind kind ) noexcept
    {
        static constexpr auto kArrWrapperStem = makeKeyedEnumTable<ContainerKind, const utf8*>( {
            {    ContainerKind::None,       ""},
            {ContainerKind::Sequence, "Vector"},
            {     ContainerKind::Map,    "Map"},
        } );
        return kind < ContainerKind::Count ? kArrWrapperStem[kind] : "Vector";
    }

    /** @brief 바깥 컨테이너에서 한 겹 벗길 멤버 이름 (mapped_type / value_type). */
    inline const utf8* containerElementTypeMember( const ContainerKind outerKind ) noexcept
    {
        return ( outerKind == ContainerKind::Map ) ? constant::reflection::kMappedType : constant::reflection::kValueType;
    }
} // namespace sw
