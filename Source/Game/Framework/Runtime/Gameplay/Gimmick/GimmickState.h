/**
 * @file GimmickState.h
 * @brief 기믹 하나의 실행 상태입니다. 같은 `REFLECT` 선언 하나가 두 형식을 냅니다. 씬, 프리팹, 레벨 세이브는 자기 기술형으로, 롤백과 넷 스냅샷은 스키마 결합형(B, `LayoutSerializer`)으로 씁니다.
 * @details 노드 상태는 노드 id 로 짝짓는다(`Gimmick::loadState`). 그래서 디자이너가 노드를 더하거나 지워도
 *          옛 세이브의 나머지 노드는 이어지고, 새 노드는 처음 상태로 시작한다. 같은 id 인데 종류나 종류의 상태 버전(`GimmickNodeType::_stateVersion`), 슬롯 수가 다르면
 *          그 상태는 읽지 않는다(`GimmickStateMatch::Mismatch`). 슬롯의 뜻을 기본값으로 메울 수 없기 때문이다.
 *
 *          노드 수는 회로 데이터가 정하므로 상한을 두지 않는다(`ReadLimits::kMaxContentCount` 는 받은 바이트의 개수 칸 폭이다).
 *          슬롯 수(`kMaxSlotCount`)는 C++ 노드 종류의 구조라 종류를 등록할 때(`GimmickNodeRegistry::registerType`) 막는다.
 *
 *          구조가 바뀔 때의 규칙은 계획 문서 2.6 이다. 필드 추가는 선언한 기본값, 이름 변경은 `PROPERTY( Alias = "old" )`, 값 계산이 필요한 변환은
 *          저장소의 데이터를 다시 쓴다(이관 함수는 없다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 노드 하나의 실행 상태입니다. 상태 슬롯은 노드마다 따로 보관하고, 종류가 정한 개수(`GimmickNodeType::_floatStateCount`, `_intStateCount`)와 같습니다. */
    REFLECT()
    struct SW_GAME_API GimmickNodeState
    {
        REFLECT_BODY();

        /** @brief 종류 하나가 가질 수 있는 실수 · 정수 슬롯 수의 상한입니다. 아래 두 목록의 `MaxCount` 가 이 상수입니다. */
        static constexpr uint32 kMaxSlotCount = 32;

        PROPERTY()
        uint32 _id{ 0 }; ///< 노드 id 의 해시(`hashed_string::getHash`). 저장 상태를 회로의 노드와 짝짓는 키다
        PROPERTY()
        uint32 _type{ 0 }; ///< 종류 이름의 해시. 같은 id 인데 종류가 바뀌었는지 본다
        PROPERTY()
        uint32 _outputBits{ 0 }; ///< 포트가 32 개 이하(`GimmickNodeRegistry::registerType`)라 비트 마스크 하나다
        PROPERTY()
        uint32 _previousInputBits{ 0 };
        PROPERTY()
        float32 _triggerValue{ 0.0f };
        PROPERTY()
        float32 _triggerImpulse{ 0.0f };
        PROPERTY()
        uint16 _stateVersion{ 0 }; ///< 저장할 때 종류의 상태 버전(`GimmickNodeType::_stateVersion`). 다르면 슬롯의 뜻이 바뀐 것이다
        PROPERTY( MaxCount = kMaxSlotCount )
        vector<float32> _listFloatState{};
        PROPERTY( MaxCount = kMaxSlotCount )
        vector<int32> _listIntState{};
    };

    /** @brief 회로 하나의 상태입니다. 노드 목록이 비어 있으면 저장된 상태가 없다는 뜻입니다(만들어진 회로는 노드가 하나 이상입니다). */
    REFLECT()
    struct SW_GAME_API GimmickState
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _stepIndex{ 0 };
        /** @brief 고정 스텝 누적 시간입니다. `Step` 을 붙이면 손실 인코딩이 되어 롤백 결정성이 깨지므로 원본 비트로 씁니다. 위 경계는 회로의 스텝 시간이라 이 타입 밖의 값입니다. */
        PROPERTY( Min = 0 )
        float32 _accumulator{ 0.0f };
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<GimmickNodeState> _listNode{};

        bool isEmpty() const { return _listNode.empty(); }
    };
} // namespace sw
