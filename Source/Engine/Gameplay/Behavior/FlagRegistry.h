/**
 * @file FlagRegistry.h
 * @brief 게임 플래그의 선언 표입니다. 조건식은 선언된 플래그만 읽는다 — 그냥 이름(`hasKey`)이든 명시 호출(`flag(hasKey)`)이든 선언에 없으면 컴파일 오류다(`GameFlags::makeNameResolver`).
 * @details 선언은 데이터가 한다 — 팩마다 `*.flags.xml`(`FlagCatalog`)이 제 데이터가 읽는 플래그를 적고 기동 단계(`DeclarationCatalogSubsystem`)가 모아 올린다.
 *          데이터의 플래그 이름 칸(`FlagName`)은 직렬화 처리기가 `resolve` 로 푼다. 플래그는 계층이 없어 이름 하나가 한 줄이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

namespace sw
{
    /**
     * @class FlagRegistry
     * @brief 프로세스 하나의 플래그 선언입니다. 찾기 · 풀기 · 빼기는 선언 표(`DeclaredNameRegistry`)의 것이고, 플래그만의 규칙(줄의 값이 수명과 범위다)을 더한다.
     */
    class FlagRegistry : public DeclaredNameRegistry<FlagName>
    {
    public:
        /**
         * @brief @p name 을 선언하고 그 플래그와 새로 더했는지를 돌려줍니다(같은 철자로 이미 있으면 그 플래그이고 `_bAdded` 는 false).
         *        비었거나 같은 이름이 다른 철자 · 다른 수명 · 다른 범위로 있으면 오류이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<FlagName::DeclareResult> declare( const hashed_string& name, FlagLifetime lifetime = FlagLifetime::Permanent, FlagScope scope = FlagScope::World )
        {
            return DeclaredNameRegistry::declare( name.view(), {}, static_cast<uint32>( lifetime ) | ( static_cast<uint32>( scope ) << kScopeShift ) );
        }

        /** @brief @p flag 를 선언한 수명입니다. 선언이 빠진 플래그(내린 모드의 것)면 비었습니다. */
        [[nodiscard]] static optional<FlagLifetime> findLifetime( FlagName flag )
        {
            const optional<uint32> payload = findPayload( flag );
            if ( payload.has_value() == false )
                return nullopt;
            return static_cast<FlagLifetime>( *payload & kLifetimeMask );
        }

        /** @brief @p flag 를 선언한 범위입니다. 선언이 빠진 플래그면 비었습니다. */
        [[nodiscard]] static optional<FlagScope> findScope( FlagName flag )
        {
            const optional<uint32> payload = findPayload( flag );
            if ( payload.has_value() == false )
                return nullopt;
            return static_cast<FlagScope>( *payload >> kScopeShift );
        }

    private:
        static constexpr uint32 kScopeShift   = 8;                          ///< 줄의 값은 아래 8 비트가 수명, 그 위가 범위다
        static constexpr uint32 kLifetimeMask = ( 1u << kScopeShift ) - 1u; ///< 줄의 값에서 수명이 차지한 비트
    };
} // namespace sw
