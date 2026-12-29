/**
 * @file ActionRegistry.h
 * @brief 동작의 등록 줄(`ActionEntry`)과 이름 → 동작 표, 등록 매크로 `SW_GAME_ACTION`, 동작 호출 관찰 창구입니다. 읽은 호출을 들기만 하는 쪽은 `GameActionCall.h` 만 본다.
 * @details 칸은 리플렉션 구조체라 고정 칸이 없고, 편집기는 등록을 읽어 목록과 칸을 저절로 보인다.
 *          어빌리티 이펙트(복제 · 예측), 기믹 노드(스텝 상태), `EditorCommandSubsystem` · `DevCommandRegistrySubsystem`(게임플레이가 아니다)는 여기에 합치지 않는다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

namespace sw
{
    /** @brief 형식을 지운 동작 함수입니다. */
    using ActionFunction = ActionResult ( * )( ActionContext& context, const void* pParams );

    /** @brief 동작 이름 하나의 등록 줄입니다. 글자는 등록한 이미지의 정적 저장소에 있습니다. */
    struct ActionEntry
    {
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

    /**
     * @class IActionCallListener
     * @brief 동작 호출이 끝날 때마다 받는 창구입니다. 대화 · 스케줄 · 보상 · 행동 트리 · 퀘스트의 동작이 모두 `GameActionCall::invoke` 를 지난다.
     * @details 추적(고리 · 켜고 끄기 · HUD 섹션 `action`)은 개발 도구 `Dev/Engine/Gameplay/Behavior/ActionTraceSubsystem` 이 들고 이 칸에 건다. 배포 구성은 칸이 비어
     *          호출마다 칸 읽기 하나로 끝난다(언리얼 Gameplay Debugger 의 행동 기록 · Visual Logger 자리).
     */
    class SW_API IActionCallListener
    {
    public:
        virtual ~IActionCallListener() = default;
        using DevService               = build::PresentInDev<IActionCallListener>; ///< 거는 쪽이 개발 도구뿐이라 배포는 조회도 없다

        /** @brief 호출 하나가 @p result 로 끝났습니다. 부른 스레드에서 불린다. */
        virtual void onActionCalled( const ActionEntry& entry, const ActionContext& context, ActionResult result ) = 0;

        SW_SUBSYSTEM_SLOT( IActionCallListener, Optional, HostOnly );
    };

    /** @brief `SW_GAME_ACTION` 이 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ActionAutoRegister, ActionEntry );
} // namespace sw

/**
 * @brief 동작을 그 함수의 .cpp 에서 등록합니다(`namespace sw` 안, 파일 범위).
 * @param varName   파일 안에서 유일한 이름 조각(변수 이름용)
 * @param pName     데이터가 적는 이름(리터럴, `<영역>.<동작>`)
 * @param TParams   칸 구조체. 없으면 `EmptyParams`
 * @param pFunction `ActionResult( ActionContext&, const TParams& )` 함수의 주소
 */
#define SW_GAME_ACTION( varName, pName, TParams, pFunction ) \
    SW_STATIC_REGISTRATION( gameAction, ::sw::ActionEntry, ::sw::ActionAutoRegister, varName, pName, &::sw::InstancedStructOps::of<TParams>(), &::sw::ActionThunk<TParams, pFunction>::call )
