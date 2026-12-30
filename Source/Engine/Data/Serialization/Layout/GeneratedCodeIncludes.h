/**
 * @file GeneratedCodeIncludes.h
 * @brief Engine 이상에서 짓는 생성 코드(.gen.cpp · .cpp.gen.inl · builtins)가 include 하는 공통 머리의 Engine 몫입니다.
 * @details Foundation 몫은 `Foundation/Reflection/GeneratedCodeFoundationIncludes.h` 이고 생성 코드가 그것을 먼저 include 합니다. 여기에는 Engine 직렬화만 둡니다.
 *          아래 층(직렬화 · 글 · 입력 · 그래픽)의 .cpp 도 끝에서 이 파일을 읽으므로 월드(`World/Object`)의 헤더를 두지 않습니다. 컴포넌트는 앞 선언만 하고, 컴포넌트가 있는
 *          산출물에만 생성기가 `GameObject.h` 를 넣습니다(`CodeGenerator::emitRegistrationBody`). 원본이 쓰는 이름은 원본이 직접 include 합니다.
 */
#pragma once
#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Data/Serialization/Layout/LayoutFieldDesc.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Foundation/Reflection/TypeDesc.h"

namespace sw
{
    class Component;
    class GameObject;
    // NOLINTBEGIN(readability-redundant-declaration): `Component.h` 를 읽지 않는 산출물에서는 이것이 유일한 선언이다
    template <typename T>
    extern const bool HasOnTickOverride_v; // 정의는 `Component.h` — 컴포넌트 형식의 원본은 그 헤더를 읽은 뒤다
    template <typename T>
    extern const bool HasOnSubTickOverride_v;
    // NOLINTEND(readability-redundant-declaration)
} // namespace sw

namespace sw::generated
{
    /** @brief 반사 생성 코드가 타입마다 부르는 검사와 서술자 바탕입니다. */
    struct GeneratedTypeUtil
    {
        /** @brief 타입 하나의 칸 전부입니다 — 생성 코드는 칸마다 줄을 내지 않고 타입마다 한 줄로 부른다. */
        template <typename... TDecl>
        static constexpr bool isEveryPropertyValueAllowed()
        {
            return ( isPropertyValueAllowed<TDecl>() && ... );
        }

        /**
         * @brief 타입 서술자의 바탕입니다 — 크기 · 소멸과, 컴파일러가 아는 사실(틱 · 상태 함수 재정의 · 레지스트리 목록 표시 · 상태 바이트 루트)을 채운다(엔진이 주 틱을 켜는 판정 `HasOnTickOverride_v` 와 같은 답).
         * @details 틱 특성은 컴포넌트만 켠다. 나머지 칸(프로퍼티 표 · 생성 함수 …)은 생성 코드가 `TypeDesc::with<칸>` 로 잇는다.
         */
        template <typename T>
        static constexpr TypeDesc makeTypeDesc( const utf8* pName, const utf8* pFullyQualifiedName, const utf8* pParentFullyQualifiedName, const utf8* pModuleName )
        {
            TypeDescFlag flags = ::sw::HasSerializeState<T>::value ? TypeDescFlag::OverridesSerializeState : TypeDescFlag::None;
            if constexpr ( std::is_base_of_v<::sw::Component, T> )
            {
                flags = EnumUtil::setFlag( flags, ::sw::HasOnTickOverride_v<T> ? TypeDescFlag::OverridesTick : TypeDescFlag::None );
                flags = EnumUtil::setFlag( flags, ::sw::HasOnSubTickOverride_v<T> ? TypeDescFlag::OverridesSubTick : TypeDescFlag::None );
                flags = EnumUtil::setFlag( flags, ::sw::HasRegistryList<T>::value ? TypeDescFlag::RegisteredComponent : TypeDescFlag::None );
                flags = EnumUtil::setFlag( flags, T::kStateBytesRoot ? TypeDescFlag::StateBytesRoot : TypeDescFlag::None );
            }
            return TypeDesc::of<T>( pName, pFullyQualifiedName, pParentFullyQualifiedName, pModuleName ).withFlags( flags );
        }

    private:
        /** @brief `PROPERTY()` 칸의 선언 형식 @p TDecl 을 값으로 담아도 되는지 컴파일에서 봅니다(안 되면 여기서 멈춘다). 늘 true 를 돌려준다 — 한 줄의 `static_assert` 로 여러 칸을 부르게. */
        template <typename TDecl>
        static constexpr bool isPropertyValueAllowed()
        {
            using TValue = std::remove_cv_t<std::remove_reference_t<TDecl>>;
            static_assert( std::is_base_of_v<::sw::Component, TValue> == false && std::is_base_of_v<::sw::GameObject, TValue> == false,
                           "GameObject or Component cannot be stored by value inside a PROPERTY(). Use a pointer, or a GameObjectHandle / ComponentHandle for a reference kept across frames." );
            return true;
        }
    };

} // namespace sw::generated
