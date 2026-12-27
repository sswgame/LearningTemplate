/**
 * @file ReplicationTestType.h
 * @brief 복제 키트 테스트가 쓰는 복제 타입 번호 표입니다. 테스트도 번호를 표(`NetObjectTypeTable`)에서만 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

namespace sw::test
{
    enum class ReplicationTestType : uint8
    {
        First   = 1,
        Second  = 2,
        Third   = 3,
        Fourth  = 4,
        Gimmick = 7,
        Other   = 8,
    };

    using ReplicationTestTypes = NetObjectTypeTable<ReplicationTestType, ReplicationTestType::First, ReplicationTestType::Second, ReplicationTestType::Third, ReplicationTestType::Fourth,
                                                    ReplicationTestType::Gimmick, ReplicationTestType::Other>;

    /** @brief 오브젝트 id 로 종류를 돌려 가며 고를 때 쓰는 네 종류입니다(`kArrIndexedTestType[id % 4]`). */
    inline constexpr NetObjectTypeID kArrIndexedTestType[] = { ReplicationTestTypes::get<ReplicationTestType::First>(), ReplicationTestTypes::get<ReplicationTestType::Second>(),
                                                               ReplicationTestTypes::get<ReplicationTestType::Third>(), ReplicationTestTypes::get<ReplicationTestType::Fourth>() };

    /** @brief 테스트 클라이언트(`ReplicationClient`)가 받는 번호입니다. 표의 모든 종류이고, 표에 없는 번호(5 · 6 · 9 ~)는 거절된다. */
    inline constexpr NetObjectTypeSet kReplicationTestTypes{ kArrIndexedTestType[0], kArrIndexedTestType[1], kArrIndexedTestType[2], kArrIndexedTestType[3],
                                                             ReplicationTestTypes::get<ReplicationTestType::Gimmick>(), ReplicationTestTypes::get<ReplicationTestType::Other>() };
} // namespace sw::test
