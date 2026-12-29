/**
 * @file GameInstanceSubsystem.h
 * @brief 게임 인스턴스 범위 서브시스템의 공통 기반이자 그 범위의 찾기 창구입니다. 모든 호스트에서 서고 키 선언(`kSimulationState`)을 강제합니다.
 * @details 언리얼 `UGameInstanceSubsystem` 에 해당합니다. `GameInstance` 가 게임 범위(`SubsystemCollection`)에 넣어 소유하고,
 *          `initialize` 에서 파생의 `onInitialize` 앞에 초기화하며 `shutdown` 에서 `onShutdown` 뒤에 역순으로 종료합니다.
 *          게임과 키트 코드는 `GameInstanceSubsystem::findSubsystem<T>()` 로 찾습니다. 하위 클래스는 이 기반을 첫 번째 기반으로 상속하고 이름과, 필요하면 초기화와 종료만 적습니다.
 *          프레임마다 도는 핫 데이터나 게임플레이 객체(컴포넌트, 카탈로그 값)는 서브시스템이 아닙니다. 카탈로그는 `registerScopedSubsystem` 로 빌려 등록합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include <type_traits>

namespace sw
{
    /**
     * @class GameInstanceSubsystem
     * @brief 게임 인스턴스가 소유하는 서브시스템의 기반입니다. 이름과 용도(`SW_SUBSYSTEM_NAME`)만 반드시 적습니다.
     */
    class GameInstanceSubsystem : public Subsystem
    {
    public:
        /** @brief 파생은 같은 이름의 `SubsystemSimulationState` 로 키에 싣는지를 꼭 선언한다. 이 표지를 물려받은 채 게임 범위에 넣으면 컴파일 오류다(`SubsystemCollection::add`). */
        static constexpr SubsystemSimulationStateRequired kSimulationState{};

        /** @brief App 이 넘긴 호스트 서브시스템 범위입니다(`linkGameSubsystems`). 묶이지 않았으면 엔진 범위를 `HostOnly` 칸을 거른 창구로 보이고, 엔진도 없으면 nullptr 입니다. */
        SW_GAME_API static const ISubsystemLocator* findHostSubsystems();

        /** @brief App 이 넘긴 호스트 서브시스템 범위를 게임 서비스 조회에 연결합니다. 범위는 `unlinkGameSubsystems` 까지 살아 있어야 합니다(호스트가 소유). */
        SW_GAME_API static void linkGameSubsystems( const ISubsystemLocator& hostServices );
        /** @brief 게임 서비스 로케이터의 연결을 끊습니다. 모듈을 언로드하기 전에 부릅니다. */
        SW_GAME_API static void unlinkGameSubsystems();

        /** @brief 지금 게임 범위입니다. 게임 인스턴스가 서기 전이나 내려간 뒤에는 nullptr 입니다. */
        SW_GAME_API static SubsystemCollection* findGameScope();
        /**
         * @brief 지금 게임 범위를 겁니다(nullptr 이면 풉니다). 게임 인스턴스가 기동 · 종료에서 부른다.
         * @details 지금 범위는 프로세스에 하나이고 게임 인스턴스도 프로세스당 하나다(`GameInstance` — 호스트는 옛 인스턴스를 내린 뒤 새 것을 세운다). 그 위에 테스트 범위
         *          (`ScopedGameScope`)가 잠시 이어질 수 있으므로, 해제하는 쪽은 자기 범위가 설정돼 있을 때만 해제한다. 조회는 게임 스레드에서만 한다.
         */
        SW_GAME_API static void setGameScope( SubsystemCollection* pScope );

        /** @brief 게임 서브시스템을 찾습니다. 없으면 nullptr 이므로 받는 쪽이 확인해야 합니다. 짝인 `editor::EditorSubsystem::findSubsystem<T>()` · `engine::EngineScopeUtil::findSubsystem<T>()` 와 같은 계약이다. */
        template <typename T>
        static T* findSubsystem()
        {
            static_assert( SubsystemSlotOf<std::remove_const_t<T>>::kRegistered == false || kSubsystemVisibilityOf<std::remove_const_t<T>> == SubsystemVisibility::GameVisible,
                           "This engine subsystem is not visible to game modules (its SW_SUBSYSTEM_SLOT is not GameVisible)" );
            return ISubsystemLocator::findSubsystemFrom<T>( findGameScope(), findHostSubsystems() );
        }

        /**
         * @brief 반드시 있어야 하는 게임 서브시스템 @p T 입니다(`findSubsystem<T>()` 와 같은 순서로 찾는다). 없으면 부른 쪽의 잘못이라 모든 구성에서 오류를 남기고 멈춥니다.
         * @details 서브시스템이 바인딩된 뒤에만 도는 경로(카탈로그 읽기, 타입 조회)가 쓴다. 없을 수 있는 곳에서는 `findSubsystem<T>()` 를 쓴다.
         */
        template <typename T>
        static T& getSubsystem()
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( findSubsystem<T>(), SW_FUNCTION_SIGNATURE );
        }
    };
} // namespace sw
