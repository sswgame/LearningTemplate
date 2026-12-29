/**
 * @file FlagRegistry.h
 * @brief 게임 플래그의 선언 표입니다. 조건식은 선언된 플래그만 읽는다 — 그냥 이름(`hasKey`)이든 명시 호출(`flag(hasKey)`)이든 선언에 없으면 컴파일 오류다(`GameFlags::makeNameResolver`).
 * @details 선언은 데이터가 한다 — 팩마다 `*.flags.xml`(`FlagCatalog`)이 제 데이터가 읽는 플래그를 적고 기동 단계(`DeclarationCatalogSubsystem`)가 모아 올린다.
 *          데이터의 플래그 이름 칸(`FlagName`)은 직렬화 처리기가 `resolve` 로 푼다. 태그 등록 표(`TagRegistry`)와 같은 꼴이고 플래그는 계층이 없어 이름 하나가 한 줄이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

namespace sw
{
    /**
     * @class FlagRegistry
     * @brief 프로세스 하나의 플래그 선언입니다(전부 static, 어느 스레드에서 불러도 된다). 이름은 대소문자를 무시한다.
     * @details 같은 플래그를 두 팩이 선언해도 되고, 철자(대소문자)가 다르면 오류다. 빼기(`remove`)는 세션 중에 붙었다 떨어지는 팩(모드)만 쓴다(`TagRegistry::remove` 와 같은 규칙).
     *          몸통은 태그 표와 한 벌이다(`DeclaredNameRegistry<FlagName, hashed_string::computeHash( "Flag" )>`, 줄은 이름 풀이 든다).
     */
    class SW_API FlagRegistry
    {
    public:
        /**
         * @brief @p name 을 선언하고 그 플래그와 새로 더했는지를 돌려줍니다(같은 철자로 이미 있으면 그 플래그이고 `_bAdded` 는 false).
         *        비었거나 같은 이름이 다른 철자 · 다른 수명으로 있으면 오류이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<DeclaredNameResult<FlagName>> declare( const hashed_string& name, FlagLifetime lifetime = FlagLifetime::Permanent );
        /** @brief @p flag 를 선언한 수명입니다. 선언이 빠진 플래그(내린 모드의 것)면 비었습니다. */
        [[nodiscard]] static optional<FlagLifetime> findLifetime( FlagName flag );
        /** @brief 선언된 플래그 @p name 입니다. 없으면 비었습니다. 사람이 친 글처럼 없을 수 있는 이름을 묻습니다. */
        [[nodiscard]] static optional<FlagName> find( string_view name );
        /**
         * @brief 데이터가 적은 플래그 이름 @p name 을 풉니다. 선언되지 않았으면 오류 로그(`FlagRegistry.Undeclared`, @p sourceName 과 이름)를 남기고 `NotFound` 입니다.
         * @details 읽는 쪽은 실패를 로드 실패로 올린다(`TagRegistry::resolve` 와 같은 계약).
         */
        [[nodiscard]] static expected<FlagName> resolve( string_view name, string_view sourceName );
        /** @brief @p name 이 선언된 플래그면 true 입니다(조건식의 이름 판정 `ConditionNameResolver::declared` 가 함수로 받는다). */
        [[nodiscard]] static bool isDeclared( string_view name ) { return find( name ).has_value(); }
        /** @brief 선언된 플래그를 이름순(대소문자 무시)으로 @p outListFlag 에 채웁니다(먼저 비운다). 에디터의 플래그 선택기가 읽는다. */
        static void collectAll( vector<FlagName>& outListFlag );
        /** @brief @p flag 의 선언을 뺍니다. 선언되지 않았으면 `NotFound` 입니다. */
        [[nodiscard]] static expected<void> remove( FlagName flag );
    };
} // namespace sw
