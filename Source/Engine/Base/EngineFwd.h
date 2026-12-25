/**
 * @file EngineFwd.h
 * @brief 헤더가 포인터 · 참조 · 선언에만 쓰는 Engine 값 형식(`AssetID`)의 앞 선언입니다. Core 형식은 `Core/CoreFwd.h` 에 있다. 상태 함수 판정(`HasSerializeState`)도 둔다.
 * @details 쓰는 헤더마다 `class X;` 를 손으로 적으면 정의의 class · struct 나 형식 꼴이 바뀔 때 그 줄을 모두 고쳐야 해 여기 한 곳에 둔다.
 *          `HasSerializeState` 는 상태 코덱(`StateIO.h`)과 생성 코드의 공통 머리(`GeneratedCodeIncludes.h`)가 함께 쓰는데, 생성 단위가 `StateIO.h` 를 끌지 않게 둘 다 pch 로 읽는 이 머리에 둔다.
 */
#pragma once
#include <type_traits>
#include <utility>

namespace sw
{
    class AssetID;
    class StateIO;

    /**
     * @brief @p T 에 `serializeState( StateIO& )` 가 있는지입니다. 물려받은 것도 센다(C++17 이라 `requires` 를 쓰지 않는다).
     * @details `StateIO` 는 불완전 형식으로 충분하다(참조로만 넘긴다). 상태 코덱 판정(`internal::StateTypeUtil::isStateValue`)과 `TypeDescFlag::kOverridesSerializeState`(`generated::GeneratedTypeUtil::makeTypeDesc`)가 이 하나를 본다.
     */
    template <typename T, typename = void>
    struct HasSerializeState : std::false_type
    {
    };
    template <typename T>
    struct HasSerializeState<T, std::void_t<decltype( std::declval<T&>().serializeState( std::declval<StateIO&>() ) )>> : std::true_type
    {
    };
} // namespace sw
