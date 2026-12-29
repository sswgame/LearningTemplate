/**
 * @file SRPGCombatResult.h
 * @brief 택틱스 SRPG 전투 계산(`SRPGBattlefield::compute*` · `execute*`)의 결과 형식입니다. 명중률, 피해, 크리티컬 예측(`computeForecast`), 반격, 지원 공격, 지원 방어, 동기 공격, 결정적 난수를 쓰는 실제 전투, MAP 병기를 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 한 번의 타격이 전투에서 맡은 역할입니다. */
    ENUM()
    enum class SRPGStrikeRole : uint8
    {
        Main = 0,
        Counter,
        Support, ///< 지원 공격
        Sync,    ///< 동기 공격
        Map,
    };

    /** @brief 공격 한 번의 결과입니다. 타격 순서대로 담습니다. */
    struct SRPGCombatResult
    {
        /** @brief 실제로 일어난 타격 하나입니다. */
        struct StrikeResult
        {
            SRPGStrikePreview _preview{};
            int32             _damage{ 0 }; ///< 들어간 피해이다(빗나가면 0)
            SRPGStrikeRole    _role{ SRPGStrikeRole::Main };
            uint8             _bHit{ SW_FALSE };
            uint8             _bCrit{ SW_FALSE };
            uint8             _bDestroyed{ SW_FALSE };
        };

        vector<StrikeResult> _listStrike{};
        SRPGWeaponStatus     _status{ SRPGWeaponStatus::InvalidTarget };
    };
} // namespace sw
