/**
 * @file TickItem.h
 * @brief 오브젝트가 들고 있는 틱 항목(`TickItem` · `TickItemList`)입니다. 레지스트리 본문(`TickRegistry.h`)과 따로 둔다.
 * @details `GameObject.h` 는 항목 목록만 값으로 든다. 레지스트리의 잠금 · 파도 · 스테이지 형식까지 읽으면 오브젝트 헤더를 읽는 TU 가 모두 그것을 읽는다
 *          (언리얼 `FTickFunction` 이 `EngineBaseTypes.h` 에 있고 `FTickTaskManager` 는 .cpp 에 있는 것과 같은 나눔).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    class Component;

    /**
     * @struct TickItem
     * @brief 오브젝트가 낼 틱 하나입니다. 컴포넌트의 주 틱(`_subTickID` 0) 또는 서브틱이며, 오브젝트가 (그룹, 순서 키) 순으로 보관합니다.
     */
    struct TickItem
    {
        /** @brief 파도의 일괄 목록에 없다는 표시입니다(`_batchKey`). */
        static constexpr uint64 kNotInBatch = constant::invalid_index::kUint64;

        Component* _pComponent{ nullptr };
        Duration   _interval{}; ///< 주기. 0 이면 매 프레임(`TickSchedule.h`)
        uint32     _subTickID{ 0 };
        uint8      _group{ 0 };                   ///< `TickGroup`
        uint8      _orderKey{ 64 };               ///< `TickPhase` + 우선순위(0..63)
        uint8      _bHasPrerequisite{ SW_FALSE }; ///< 선행 조건을 가진 틱(주 틱 · 서브틱)이다. 기본 경로가 아니라 스테이지에서 처리한다
        uint8      _waveOrdinal{ 0 };             ///< 같은 그룹 · 같은 순서 키인 앞 항목의 수(파도 키의 둘째 칸) — Batch 모드에서만 쓴다
        uint64     _batchKey{ kNotInBatch };      ///< 파도의 일괄 목록 안 정렬 키(타입 등록 번호, 풀 블록 번호)다(레지스트리만 쓴다)
    };

    /**
     * @brief 오브젝트 하나의 틱 항목입니다. 인라인 저장을 쓰지 않습니다. 측정 결과 손해였습니다.
     * @details 인라인 슬롯 두 개(`InlineAllocator`)로 두면 첫 틱의 레지스트리 구축이 절반으로 줄고(8000 개의 힙 할당이 사라집니다) 틱 디스패치도
     *          오브젝트당 캐시 라인 하나가 줄어듭니다. 그런데 `GameObject` 가 192 바이트에서 232 바이트(3 라인에서 4 라인)가 되어 오브젝트를 만지는 다른
     *          프레임 경로(씬 수집의 활성 검사, 배치 쓰기의 핸들 해석)가 그만큼 느려집니다. 틱은 32 us 줄지만 수집과 배치는 30~60 us 늘어납니다
     *          (Release, 큐브 8000 개, 번갈아 2회 측정). 오브젝트가 세 라인에 머무는 쪽이 더 이득입니다.
     */
    using TickItemList = vector<TickItem>;
} // namespace sw
