/**
 * @file FlagName.h
 * @brief 플래그 선언 표(`FlagRegistry`)에 선언된 게임 플래그 하나입니다. 값 형식은 선언된 이름의 공용 바탕(`DeclaredName`)이다.
 * @details 데이터의 플래그 이름 칸(카탈로그 · 컴포넌트 · 동작 인자)은 이 형식으로 둔다. 직렬화 처리기가 `FlagRegistry::resolve` 로 풀어 선언되지 않은 이름은 로드 오류다.
 *          상태 칸(`PROPERTY( RuntimeState )` · `io.value`)도 이 형식으로 둔다 — 상태 코덱(`StateIO::value( FlagName& )`)이 표 철자로 싣고 읽을 때 표에서 다시 찾는다(`TagID` 와 같은 규칙).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/DeclaredName.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FlagRegistry;

    /**
     * @brief 플래그 값이 사는 동안입니다(`<Flag name lifetime>`). 뒤의 것일수록 짧다 — `GameFlags::clearLifetime` 이 이 차례로 지운다.
     * @details 판을 도는 게임(로그라이트)이 판 · 방마다 지울 플래그를 실행기마다 목록으로 들지 않게 선언에 둔다.
     */
    ENUM()
    enum class FlagLifetime : uint8
    {
        Permanent = 0, ///< 지우지 않는다(세이브에 남는 진행)
        Run,           ///< 판이 끝나면 지운다
        Room,          ///< 방을 나가면 지운다
    };

    /**
     * @brief 플래그 값을 누가 나눠 갖는지입니다(`<Flag name scope>`). 어느 보관소에 사는지는 이 선언만 정하고, 쓰고 읽는 자리(조건 · 동작 · 트리거)는 고르지 않는다.
     * @details 자리마다 보관소를 고르면 한 플래그를 조건식은 판에서, 트리거는 플레이어에게서 읽어 값이 갈린다.
     */
    ENUM()
    enum class FlagScope : uint8
    {
        World = 0, ///< 판에 하나다(모두가 같은 값을 본다)
        Party,     ///< 파티마다 하나다. 파티가 없는 플레이어는 자기 몫을 쓴다
        Player,    ///< 플레이어마다 하나다
        Count,     ///< 범위의 수(범위마다 도는 쪽 — 플래그 복제)
    };

    /**
     * @class FlagName
     * @brief 선언된 게임 플래그 하나입니다. 기본값은 빈 이름이고, 값은 `FlagRegistry` 만 만듭니다.
     */
    class SW_API FlagName : public DeclaredName<FlagName, FlagRegistry>
    {
    public:
        /** @brief 리플렉션 형식 이름입니다(직렬화 처리기가 이 이름으로 등록된다). */
        static constexpr const utf8* kTypeName = "FlagName";
        /** @brief 플래그를 선언하는 곳입니다(선언되지 않은 이름의 오류 로그, `DeclaredNameRegistry::resolve`). */
        static constexpr const utf8* kDeclaredIn = "플래그 표(*.flags.xml)";

        constexpr FlagName() = default;

        /** @brief 표 철자입니다. 빈 이름이면 빈 이름이다(`GameFlags` 의 세이브 글 · 로그). */
        [[nodiscard]] hashed_string getName() const { return isValid() ? hashed_string( getString() ) : hashed_string{}; }

    private:
        friend Access; ///< 값은 선언 표(`DeclaredNameRegistry`)만 짓는다

        constexpr FlagName( uint64 id, const utf8* pString )
            : DeclaredName{ id, pString }
        {
        }
    };
} // namespace sw
