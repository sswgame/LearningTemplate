/**
 * @file EngineSubsystems.h
 * @brief 엔진 범위의 서브시스템 창구 `EngineScopeUtil::getSubsystem<T>()`(반드시 있음) · `findSubsystem<T>()`(없을 수 있음)의 본문입니다. 선언은 `EngineSubsystemHost.h` 에 있습니다.
 *
 * @details 서브시스템 접근은 소유 수명마다 한 창구, 한 어휘입니다. `get` 은 `T&` 를 돌려주고 비었으면 멈추며, `find` 는 `T*` 를 돌려준다.
 *          | 수명 | 창구 |
 *          | --- | --- |
 *          | 엔진(프로세스) | `engine::EngineScopeUtil::getSubsystem<T>()` · `engine::EngineScopeUtil::findSubsystem<T>()` — 이 헤더 |
 *          | 씬 | `GameObjectManager::getSubsystem<T>()` |
 *          | 게임 인스턴스 | `GameInstanceSubsystem::findSubsystem<T>()`(게임 범위 → 호스트), 인스턴스 멤버 `getSubsystem<T>()` |
 *          | 에디터 | `editor::EditorSubsystem::findSubsystem<T>()`(에디터 범위 → 호스트), 컨텍스트 멤버 `getSubsystem<T>()` · `findSubsystem<T>()` |
 *          언리얼 `GEngine->GetEngineSubsystem<T>()` · `UWorld::GetSubsystem<T>()` 와 같은 자리입니다. 언리얼은 부를 때마다 맵을 찾는 것으로 알고 있고(기억),
 *          여기서는 타입마다 가진 칸(`T::s_subsystemSlot`, `Core/Subsystem/SubsystemSlot.h`)을 바인딩 때 한 번 채우고 창구는 그 칸만 읽는다 —
 *          캐스트마다 타입 레지스트리를 묻는 자리가 이름 조회를 하지 않는다. 중앙 목록은 없다: 칸은 타입 헤더가 선언하고, 그 객체를 범위에 넣는 .cpp 의
 *          등록 줄(`Engine/Base/Subsystem/EngineSubsystemRegistration.h`)이 정의한다. 칸을 선언하지 않은 타입은 `findSubsystem<T>()` 가 범위를 올라가며 찾고
 *          (선형 검색 — 핫 패스면 칸을 선언한다), `getSubsystem<T>()` 는 컴파일 오류다. 소유는 범위(`SubsystemCollection`)이고 칸은 아무것도 소유하지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"

#include <type_traits>

#if !defined( SW_ENGINE_INTERNAL ) && !defined( SW_APP_INTERNAL ) && !defined( SW_TEST_INTERNAL ) && !defined( SW_TOOL_INTERNAL )
    #error "EngineSubsystems.h can only be included internally by the Engine, App, Tests, or tools."
#endif

namespace sw
{
    namespace engine
    {
        template <class T>
        auto& EngineScopeUtil::getSubsystem()
        {
            using Slot = SubsystemSlotOf<std::remove_const_t<T>>;
            static_assert( Slot::kRegistered, "engine::EngineScopeUtil::getSubsystem<T>: T has no subsystem slot - declare SW_SUBSYSTEM_SLOT in its class (and include its header), register it with SW_ENGINE_SUBSYSTEM_SLOT, or use engine::EngineScopeUtil::findSubsystem<T>()" );
            if constexpr ( Slot::kRegistered )
            {
                static_assert( Slot::kRequirement == Requirement::Required, "engine::EngineScopeUtil::getSubsystem<T>: this slot may be empty (Optional) - use engine::EngineScopeUtil::findSubsystem<T>()" );
                const SubsystemSlot& slot     = Slot::getSlot();
                void* const          pService = slot._pBound;
                SubsystemCollection::recordSlotLookup( slot._pOwner );
                return ::sw::internal::LowLevelReportUtil::requireNonNull( static_cast<typename Slot::Access*>( pService ), Slot::kTypeName ); // 모든 구성에서 멈춘다 — `SW_LOG_ASSERT` 는 Release 에서 로그만 남기고 널을 역참조했다
            }
        }

        template <class T>
        auto* EngineScopeUtil::findSubsystem()
        {
            using Slot = SubsystemSlotOf<std::remove_const_t<T>>;
            if constexpr ( kIsAbsentSubsystem<T> )
            {
                return static_cast<T*>( nullptr ); // 개발 도구만 거는 창구 — 배포는 조회도 없다
            }
            else if constexpr ( Slot::kRegistered )
            {
                const SubsystemSlot& slot = Slot::getSlot();
                SubsystemCollection::recordSlotLookup( slot._pOwner );
                using Access = std::conditional_t<std::is_const_v<T>, const typename Slot::Access, typename Slot::Access>;
                return static_cast<Access*>( slot._pBound );
            }
            else
            {
                return ISubsystemLocator::findSubsystemFrom<T>( getEngineSubsystems() );
            }
        }
    } // namespace engine
} // namespace sw
