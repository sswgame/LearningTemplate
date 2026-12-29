/**
 * @file GeneratedCodeIncludes.h
 * @brief Engine 이상에서 짓는 생성 코드(.gen.cpp · .cpp.gen.inl · builtins)가 include 하는 공통 머리의 Engine 몫입니다.
 * @details Foundation 몫은 `Foundation/Reflection/GeneratedCodeFoundationIncludes.h` 이고 생성 코드가 그것을 먼저 include 합니다. 여기에는 Component · GameObject 와
 *          Engine 직렬화처럼 Engine 이 있어야 쓰는 것만 둡니다. 생성 TU 전부가 이 파일을 읽으므로 생성 코드(CodeGenerator)가 실제로 쓰는 이름의 헤더만 둡니다.
 *          원본 헤더가 쓰는 이름은 원본 헤더가 직접 include 합니다(`GameObjectManager.h` 를 두면 생성 TU 마다 헤더 약 24 개를 더 읽습니다).
 */
#pragma once
#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Data/Serialization/Layout/LayoutFieldDesc.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeDesc.h"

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
