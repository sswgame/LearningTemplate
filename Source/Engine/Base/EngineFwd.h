/**
 * @file EngineFwd.h
 * @brief 헤더가 포인터 · 참조 · 선언에만 쓰는 Engine 값 형식(`AssetID`)의 앞 선언입니다. Core 형식은 `Core/CoreFwd.h` 에 있다. 형식이 스스로 낸 표시의 판정(`HasSerializeState` · `HasRegistryList`)도 둔다.
 * @details 쓰는 헤더마다 `class X;` 를 손으로 적으면 정의의 class · struct 나 형식 꼴이 바뀔 때 그 줄을 모두 고쳐야 해 여기 한 곳에 둔다.
 *          `HasSerializeState` 는 상태 코덱(`StateIO.h`)과 생성 코드의 공통 머리(`GeneratedCodeIncludes.h`)가 함께 쓰는데, 생성 단위가 `StateIO.h` 를 끌지 않게 둘 다 pch 로 읽는 이 머리에 둔다.
 *          `HasRegistryList` 는 씬 레지스트리(`ComponentRegistry.h`)와 그 공통 머리가 함께 쓴다 — 생성 단위는 월드 헤더를 끌지 않는다.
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
     * @details `StateIO` 는 불완전 형식으로 충분하다(참조로만 넘긴다). 상태 코덱 판정(`internal::StateTypeUtil::isStateValue`)과 `TypeDescFlag::OverridesSerializeState`(`generated::GeneratedTypeUtil::makeTypeDesc`)가 이 하나를 본다.
     */
    template <typename T, typename = void>
    struct HasSerializeState : std::false_type
    {
    };
    template <typename T>
    struct HasSerializeState<T, std::void_t<decltype( std::declval<T&>().serializeState( std::declval<StateIO&>() ) )>> : std::true_type
    {
    };

    /**
     * @brief @p T 가 스스로 `SW_REGISTERED_COMPONENT( T )` 로 표시한 형식(씬 레지스트리 `ComponentRegistry` 의 자기 목록을 가지는 컴포넌트)인지입니다. 조상의 표시는 조상의 목록에만 올린다.
     * @details 표시가 목록의 두 쪽을 함께 정한다 — 생성 코드(`GeneratedTypeUtil::makeTypeDesc`)가 표시를 형식의 표(`TypeInfo::getRegisteredComponentTypes`)에 싣고 `Component::dispatchRegister` 가 그 목록에 올리며,
     *          찾는 쪽(`getAll<T>` · `findUnique<T>` · `isRegistered<T>`)은 표시가 없는 T 를 컴파일에서 거절한다. 컴포넌트가 `onRegister` 에서 손으로 올리던 때는
     *          그 줄을 빠뜨린 형식이 컴파일되고 늘 빈 목록이었다(손 등록은 언리얼 서브시스템, 선언이 곧 등록인 것은 Godot 그룹 자리).
     */
    template <typename T, typename = void>
    struct HasRegistryList : std::false_type
    {
    };

    template <typename T>
    struct HasRegistryList<T, std::void_t<typename T::RegisteredComponentType>> : std::is_same<typename T::RegisteredComponentType, T>
    {
    };
} // namespace sw

/**
 * @brief 컴포넌트 클래스 본문(public, `REFLECT_BODY()` 다음)에 둡니다 — 이 형식과 파생의 모든 인스턴스가 등록되는 동안 씬 레지스트리의 @p Type 목록에 든다.
 * @details 파생도 자기 목록이 필요하면 파생에 한 줄을 더 둔다(두 목록에 든다).
 */
#define SW_REGISTERED_COMPONENT( Type ) using RegisteredComponentType = Type
