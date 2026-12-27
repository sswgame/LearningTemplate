/**
 * @file MMOTestType.h
 * @brief MMO 복제 키트 테스트가 쓰는 타입 번호 표와 클라이언트 보기의 수신 모음입니다. 테스트도 번호를 표(`NetObjectTypeTable`)에서만 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

namespace sw::test
{
    enum class MMOTestType : uint8
    {
        Avatar = 1,
        Crate  = 3,
        Absent = 9, ///< 표에는 있지만 보기(`kMMOTestTypes`)가 받지 않는 번호
    };

    using MMOTestTypes = NetObjectTypeTable<MMOTestType, MMOTestType::Avatar, MMOTestType::Crate, MMOTestType::Absent>;

    inline constexpr NetObjectTypeID kMMOAvatarType = MMOTestTypes::get<MMOTestType::Avatar>();
    inline constexpr NetObjectTypeID kMMOCrateType  = MMOTestTypes::get<MMOTestType::Crate>();
    inline constexpr NetObjectTypeID kMMOAbsentType = MMOTestTypes::get<MMOTestType::Absent>();
    /** @brief 테스트 클라이언트 보기(`MMOClientView`)가 받는 번호입니다. */
    inline constexpr NetObjectTypeSet kMMOTestTypes{ kMMOAvatarType, kMMOCrateType };
} // namespace sw::test
