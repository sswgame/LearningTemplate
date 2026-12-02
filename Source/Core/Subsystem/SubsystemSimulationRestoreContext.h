/**
 * @file Core/Subsystem/SubsystemSimulationRestoreContext.h
 * @brief 서브시스템이 리플레이 · 되감기 키에서 시뮬레이션 상태를 되돌릴 때 받는 문맥과 덩이 코덱의 입력입니다. 씬 · 엔진 · 게임 인스턴스 서브시스템이 함께 쓴다.
 * @details 선언(`SubsystemSimulationState`)은 서브시스템이 들고 있어야 해서 `Subsystem.h` 에 있다. 덩이를 쓰고 읽는 코덱은 로그를 남기므로 Log 위의
 *          `SubsystemSimulationChunks`(Engine)에 있다(Core/Subsystem 은 Log 아래 층).
 *          키 = 씬 스냅숏 + 서브시스템마다 이름 · 판 번호를 붙인 덩이. 씬 스냅숏은 오브젝트 · 컴포넌트만 싣고,
 *          서브시스템이 따로 든 상태 가운데 다음 틱을 바꾸는 것(물리 접촉 캐시 · 내비 군중 통로 · 애니메이션 갱신 프레임)은 서브시스템이 직접 싣는다.
 *          Unity Netcode 는 스냅숏에 들 상태를 `[GhostField]` 로 선언받고, 언리얼 리플레이 체크포인트는 월드 서브시스템 상태를 손으로 붙여 빠뜨림을 막지 못한다. 앞쪽을 따랐다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    /** @struct SubsystemSimulationRestoreContext @brief 키 복원이 서브시스템에 넘기는 문맥입니다. `Subsystem.h` 가 해시 맵을 포함하지 않고 앞 선언으로 받게 묶었다. */
    struct SubsystemSimulationRestoreContext
    {
        const unordered_map<uint64, uint64>& _mapObjectID; ///< 키를 찍을 때의 오브젝트 id → 지금 id(씬 스냅숏 복원이 낸 표). 다른 실행에서 되돌리면 id 가 새로 매겨진다
    };

    /** @struct SubsystemSimulationEntry @brief 덩이 코덱(`SubsystemSimulationChunks`)이 걷는 서브시스템 하나와 그 선언입니다. 넘긴 차례가 덩이 차례다. */
    struct SubsystemSimulationEntry
    {
        Subsystem*               _pSubsystem;
        SubsystemSimulationState _state;
    };
} // namespace sw
