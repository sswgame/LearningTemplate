/**
 * @file SceneSimulationState.h
 * @brief 씬 서브시스템이 리플레이 · 되감기 키에 싣는 시뮬레이션 상태의 선언(등록 줄의 칸)과 복원 문맥입니다.
 * @details 키 = 씬 스냅숏 + 씬 서브시스템마다 이름 · 판 번호를 붙인 덩이(`GameObjectManager::writeSimulationState`). 씬 스냅숏은 오브젝트 · 컴포넌트만 싣는다.
 *          서브시스템이 따로 든 상태(물리 접촉 캐시 · 내비 군중 통로 · 애니메이션 갱신 프레임) 가운데 다음 틱을 바꾸는 것은 서브시스템이 직접 싣는다.
 *          등록 줄(`SW_SCENE_SUBSYSTEM`)이 셋 중 하나를 꼭 고르고, 매크로가 `carried` 와 재정의가 맞는지 형식으로 본다. 기본값이 없어 새 서브시스템이 정하지 않고 지나가지 못한다.
 *          Unity Netcode 는 스냅숏에 들 상태를 `[GhostField]` 로 선언받고, 언리얼 리플레이 체크포인트는 월드 서브시스템 상태를 손으로 붙여야 해 빠뜨림을 막지 못한다. 앞쪽을 따랐다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include <type_traits>

namespace sw
{
    /** @brief 씬 서브시스템이 키에 상태를 싣는지와 그 까닭입니다. */
    enum class SceneSimulationStateKind : uint8
    {
        Carried,      ///< 다음 틱을 바꾸는 상태를 들고 있어 키에 싣는다(`writeSimulationState` · `restoreSimulationState` 를 재정의한다)
        Derived,      ///< 든 것은 오브젝트 · 컴포넌트에서 다시 짓는 파생(등록 목록 · 색인 · 캐시)이라 스냅숏 복원으로 같아진다
        Presentation, ///< 그리기 · 소리 · 진단 전용이라 다음 틱의 시뮬레이션 상태에 닿지 않는다
    };

    /** @struct SceneSimulationState @brief 등록 줄의 선언입니다. `carried( 판 )` · `derived()` · `presentation()` 으로 만든다. */
    struct SceneSimulationState
    {
        SceneSimulationStateKind _kind;
        uint32                   _version; ///< 덩이 판 번호(`Carried` 만). 바이트 모양을 바꾸면 올린다. 다른 판의 키는 복원이 거절한다

        static constexpr SceneSimulationState carried( uint32 version ) { return SceneSimulationState{ SceneSimulationStateKind::Carried, version }; }
        static constexpr SceneSimulationState derived() { return SceneSimulationState{ SceneSimulationStateKind::Derived, 0 }; }
        static constexpr SceneSimulationState presentation() { return SceneSimulationState{ SceneSimulationStateKind::Presentation, 0 }; }
        constexpr bool                        isCarried() const { return _kind == SceneSimulationStateKind::Carried; }

        /**
         * @brief @p TService 가 시뮬레이션 상태의 쓰기 · 복원을 직접 재정의했는지입니다. 둘 중 하나만 재정의했으면 컴파일 오류입니다.
         * @details 재정의하지 않았으면 `&TService::writeSimulationState` 의 형식이 `ISceneSubsystem` 의 멤버 포인터 그대로다(`Subsystem.h` 의 게임 인스턴스 상태 검사와 같은 방법).
         */
        template <typename TService>
        static constexpr bool isDeclaredBy()
        {
            constexpr bool bWrite   = std::is_same_v<decltype( &TService::writeSimulationState ), decltype( &ISceneSubsystem::writeSimulationState )> == false;
            constexpr bool bRestore = std::is_same_v<decltype( &TService::restoreSimulationState ), decltype( &ISceneSubsystem::restoreSimulationState )> == false;
            static_assert( bWrite == bRestore, "A scene subsystem that writes a simulation state must also restore it (and the other way round)" );
            return bWrite;
        }
    };

    /**
     * @struct SceneSimulationRestoreContext
     * @brief 키 복원이 서브시스템에 넘기는 문맥입니다. `ISceneSubsystem.h` 가 해시 맵을 포함하지 않고 앞 선언으로 받게 묶었다.
     */
    struct SceneSimulationRestoreContext
    {
        const unordered_map<uint64, uint64>& _mapObjectID; ///< 키를 찍을 때의 오브젝트 id → 지금 id(씬 스냅숏 복원이 낸 표). 다른 실행에서 되돌리면 id 가 새로 매겨진다
    };
} // namespace sw
