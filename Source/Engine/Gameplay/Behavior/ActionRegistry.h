/**
 * @file ActionRegistry.h
 * @brief 동작의 등록 줄(`ActionEntry`)과 이름 → 동작 표, 등록 매크로 `SW_GAME_ACTION` 입니다. 읽은 호출을 들기만 하는 쪽은 `GameActionCall.h` 만 본다.
 * @details 칸은 리플렉션 구조체라 고정 칸이 없고, 편집기는 등록을 읽어 목록과 칸을 저절로 보인다.
 *          어빌리티 이펙트(복제 · 예측), 기믹 노드(스텝 상태), `EditorCommandSubsystem` · `DevCommandRegistrySubsystem`(게임플레이가 아니다)는 여기에 합치지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

namespace sw
{
    /** @brief 형식을 지운 동작 함수입니다. */
    using ActionFunction = ActionResult ( * )( ActionContext& context, const void* pParams );

    /** @brief 동작 이름 하나의 등록 줄입니다. 글자는 등록한 이미지의 정적 저장소에 있습니다. */
    struct ActionEntry
    {
        /** @brief `SW_GAME_ACTION` 이 두는 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<ActionEntry>;

        static constexpr const utf8* kEntryType = "Game action";

        const utf8*               _pName;
        const InstancedStructOps* _pParamsOps;
        ActionFunction            _function;

        const utf8* getEntryName() const { return _pName; }
        /** @brief 등록 목록입니다(Engine 이미지의 함수 정적 — 까닭은 `ConditionEntry::getEntries` 와 같다). 이름은 대소문자를 보지 않는다. */
        SW_API static LockedRegistrationList<const ActionEntry>& getEntries();
    };

    /** @brief `ActionResult( ActionContext&, const TParams& )` 함수를 형식을 지운 함수로 옮깁니다. */
    template <typename TParams, auto pFunction>
    struct ActionThunk
    {
        static ActionResult call( ActionContext& context, const void* pParams )
        {
            return pFunction( context, *static_cast<const TParams*>( pParams ) );
        }
    };

    /** @brief 이름 → 동작 표입니다(대소문자 무시). */
    using ActionRegistry = NamedEntryRegistry<ActionEntry>;
} // namespace sw

/**
 * @brief 동작을 그 함수의 .cpp 에서 등록합니다(`namespace sw` 안, 파일 범위).
 * @param varName   파일 안에서 유일한 이름 조각(변수 이름용)
 * @param pName     데이터가 적는 이름(리터럴, `<영역>.<동작>`)
 * @param TParams   칸 구조체. 없으면 `EmptyParams`
 * @param pFunction `ActionResult( ActionContext&, const TParams& )` 함수의 주소
 */
#define SW_GAME_ACTION( varName, pName, TParams, pFunction ) \
    SW_STATIC_REGISTRATION( ActionEntry, varName, pName, &::sw::InstancedStructOps::of<TParams>(), &::sw::ActionThunk<TParams, pFunction>::call )
