/**
 * @file MMOTestTypeTable.h
 * @brief MMO 복제 키트 테스트가 쓰는 타입 번호 표와 클라이언트 보기의 수신 모음입니다. 테스트도 번호를 표(`NetObjectTypeTable`)에서만 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

namespace sw::test
{
    /** @brief 9 번은 표에는 있지만 보기(`kMMOTestTypes`)가 받지 않는 번호입니다. */
    using MMOTestTypeTable = NetObjectTypeTable<NetIDDesc<struct MMOAvatarTestNetType, 1>, NetIDDesc<struct MMOCrateTestNetType, 3>, NetIDDesc<struct MMOAbsentTestNetType, 9>>;

    inline constexpr NetObjectTypeID kMMOAvatarType = MMOTestTypeTable::get<MMOAvatarTestNetType>();
    inline constexpr NetObjectTypeID kMMOCrateType  = MMOTestTypeTable::get<MMOCrateTestNetType>();
    inline constexpr NetObjectTypeID kMMOAbsentType = MMOTestTypeTable::get<MMOAbsentTestNetType>();
    /** @brief 테스트 클라이언트 보기(`MMOClientView`)가 받는 번호입니다. */
    inline constexpr NetObjectTypeSet kMMOTestTypes{ kMMOAvatarType, kMMOCrateType };
} // namespace sw::test
