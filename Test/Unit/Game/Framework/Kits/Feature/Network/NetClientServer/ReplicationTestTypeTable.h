/**
 * @file ReplicationTestTypeTable.h
 * @brief 복제 키트 테스트가 쓰는 복제 타입 번호 표입니다. 테스트도 번호를 표(`NetObjectTypeTable`)에서만 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

namespace sw::test
{
    using ReplicationTestTypeTable = NetObjectTypeTable<NetIDDesc<struct FirstTestNetType, 1>, NetIDDesc<struct SecondTestNetType, 2>, NetIDDesc<struct ThirdTestNetType, 3>, NetIDDesc<struct FourthTestNetType, 4>,
                                                    NetIDDesc<struct GimmickTestNetType, 7>, NetIDDesc<struct OtherTestNetType, 8>>;

    /** @brief 오브젝트 id 로 종류를 돌려 가며 고를 때 쓰는 네 종류입니다(`kArrIndexedTestType[id % 4]`). */
    inline constexpr NetObjectTypeID kArrIndexedTestType[] = { ReplicationTestTypeTable::get<FirstTestNetType>(), ReplicationTestTypeTable::get<SecondTestNetType>(),
                                                               ReplicationTestTypeTable::get<ThirdTestNetType>(), ReplicationTestTypeTable::get<FourthTestNetType>() };

    /** @brief 테스트 클라이언트(`ReplicationClient`)가 받는 번호입니다. 표의 모든 종류이고, 표에 없는 번호(5 · 6 · 9 ~)는 거절된다. */
    inline constexpr NetObjectTypeSet kReplicationTestTypes{ kArrIndexedTestType[0], kArrIndexedTestType[1], kArrIndexedTestType[2], kArrIndexedTestType[3],
                                                             ReplicationTestTypeTable::get<GimmickTestNetType>(), ReplicationTestTypeTable::get<OtherTestNetType>() };
} // namespace sw::test
