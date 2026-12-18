/**
 * @file TradeSessionRecord.h
 * @brief 저장소의 거래 레코드입니다. 다른 빌드가 읽으므로 자기 기술형이다. 와이어 형식은 `TradeProtocol.h` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 저장소의 거래 레코드입니다. 거래를 맡은 서버와 스냅샷입니다. 자기 기술형으로 씁니다. */
    REFLECT()
    struct SW_KIT_API TradeSessionRecord
    {
        REFLECT_BODY();
        PROPERTY()
        TradeSnapshot _snapshot{};
        PROPERTY()
        uint64 _ownerServerID{ 0 };
        /// 이 빌드가 모르는 칸(배포 중 새 빌드가 더한 칸)이다. PROPERTY 가 아니다 — 영속 읽기가 담고 쓰기가 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw
