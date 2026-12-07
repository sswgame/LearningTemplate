/**
 * @file SubsystemSimulationChunks.h
 * @brief 리플레이 · 되감기 키에 서브시스템의 시뮬레이션 상태를 [이름 · 판 · 길이 · 바이트] 덩이로 쓰고 읽는 코덱입니다. 씬 서브시스템과 엔진 · 게임 인스턴스 서브시스템이 같은 코덱을 쓴다.
 * @details 선언(`SubsystemSimulationState`)은 `Subsystem.h`, 복원 문맥은 `SubsystemSimulationRestoreContext.h`(Core/Subsystem)에 있다. 그 층은 Log 아래라 오류를 남기는 코덱은 여기 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

namespace sw
{
    /** @struct SubsystemSimulationChunks @brief 키 덩이 코덱입니다. 덩이 차례는 넘긴 목록의 차례다. */
    struct SubsystemSimulationChunks
    {
        /**
         * @brief @p listEntry 가운데 `carried` 인 것을 [u32 개수]{[u32 이름 길이 · 이름][u32 판][u32 길이 · 바이트]} 로 @p outBytes 에 씁니다(게임 스레드, 틱 밖).
         * @return 서브시스템 하나라도 뜨지 못하면 false 입니다(그 서브시스템이 오류를 남긴다).
         */
        [[nodiscard]] SW_API static bool write( span<const SubsystemSimulationEntry> listEntry, vector<uint8>& outBytes );
        /**
         * @brief `write` 의 덩이를 모두 읽고 이름으로 @p listEntry 의 `carried` 와 맞춘 뒤에만 되돌립니다.
         * @details 모르는 덩이 · 빠진 덩이 · 판이 다른 덩이면 아무것도 부르지 않고 false 다. 서브시스템 하나가 복원을 거절해도 false 이고, 앞서 입힌 서브시스템은
         *          복원 전에 떠 둔 상태로 되돌린다. 키가 서브시스템 몇만 바꿔 놓으면 재생이 갈린 까닭을 찾기 어렵다.
         */
        [[nodiscard]] SW_API static bool restore( span<const uint8> bytes, span<const SubsystemSimulationEntry> listEntry, const SubsystemSimulationRestoreContext& context );
    };
} // namespace sw
