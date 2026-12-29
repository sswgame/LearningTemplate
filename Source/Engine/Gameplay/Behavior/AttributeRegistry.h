/**
 * @file AttributeRegistry.h
 * @brief 어트리뷰트 이름의 선언 표입니다. 데이터의 어트리뷰트 이름 칸(`AttributeName`)은 선언된 이름만 받는다(지역 식 `zoneAttribute(Target, FireResist)` 의 오타는 로드 오류다).
 * @details 선언은 어빌리티 카탈로그가 한다(`AbilityCatalog::addAbilitySet` 이 어트리뷰트 세트 줄의 이름을 올린다). 언리얼 `FGameplayAttribute` 가 어트리뷰트 세트의 속성만 가리키는 것과 같은 자리다.
 *          몸통은 태그 · 플래그 표와 한 벌이다(`DeclaredNameRegistry<AttributeName, hashed_string::computeHash( "Attribute" )>`). 어트리뷰트는 계층이 없어 이름 하나가 한 줄이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/AttributeName.h"

namespace sw
{
    /**
     * @class AttributeRegistry
     * @brief 프로세스 하나의 어트리뷰트 선언입니다(전부 static, 어느 스레드에서 불러도 된다). 이름은 대소문자를 무시한다.
     * @details 같은 어트리뷰트를 여러 세트가 선언해도 되고, 철자(대소문자)가 다르면 오류다.
     */
    class SW_API AttributeRegistry
    {
    public:
        /**
         * @brief @p name 을 선언하고 그 어트리뷰트와 새로 더했는지를 돌려줍니다(같은 철자로 이미 있으면 그 이름이고 `_bAdded` 는 false).
         *        비었거나 같은 이름이 다른 철자로 있으면 오류이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<DeclaredNameResult<AttributeName>> declare( const hashed_string& name );
        /**
         * @brief 데이터가 적은 어트리뷰트 이름 @p name 을 풉니다. 선언되지 않았으면 오류 로그(`AttributeRegistry.Undeclared`, @p sourceName 과 이름)를 남기고 `NotFound` 입니다.
         * @details 읽는 쪽은 실패를 로드 실패로 올린다(`FlagRegistry::resolve` 와 같은 계약).
         */
        [[nodiscard]] static expected<AttributeName> resolve( string_view name, string_view sourceName );

    private:
        /** @brief 선언된 어트리뷰트 @p name 입니다. 없으면 비었습니다. */
        [[nodiscard]] static optional<AttributeName> find( string_view name );
    };
} // namespace sw
