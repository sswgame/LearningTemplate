/**
 * @file FlagRegistry.h
 * @brief 게임 플래그의 선언 표입니다. 조건식은 선언된 플래그만 읽는다 — 그냥 이름(`hasKey`)이든 명시 호출(`flag(hasKey)`)이든 선언에 없으면 컴파일 오류다(`GameFlags::makeNameResolver`).
 * @details 선언은 데이터가 한다 — 팩마다 `<팩>/data/flags.xml`(`FlagTable`)이 제 데이터가 읽는 플래그를 적고 기동 단계(`DeclarationTableSubsystem`)가 모아 올린다.
 *          태그 등록 표(`TagRegistry`)와 같은 꼴이고 언리얼 GameplayTag 표가 선언 안 된 이름을 거절하는 것과 같은 길이다. 플래그는 계층이 없어 이름 하나가 한 줄이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @class FlagRegistry
     * @brief 프로세스 하나의 플래그 선언입니다(전부 static, 어느 스레드에서 불러도 된다). 이름은 대소문자를 무시한다.
     * @details 선언은 더하기만 한다. 같은 플래그를 두 팩이 선언해도 되고, 철자(대소문자)가 다르면 오류다.
     */
    class SW_API FlagRegistry
    {
    public:
        /** @brief @p name 을 선언합니다. 비었거나 같은 이름이 다른 철자로 있으면 오류이고 표는 그대로입니다. */
        [[nodiscard]] static expected<void> declare( const hashed_string& name );
        /** @brief @p name 이 선언된 플래그면 true 입니다. */
        [[nodiscard]] static bool isDeclared( string_view name );
    };
} // namespace sw
