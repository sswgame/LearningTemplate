/**
 * @file ArenaUnitView.h
 * @brief 아레나 유닛의 종류와, 디렉터가 프레임마다 적는 유닛 스냅샷 한 줄입니다. 규칙(탄의 맞음)과 컴포넌트가 함께 읽습니다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    /** @brief 아레나 유닛의 종류입니다 — 어빌리티 세트 · 모양 · 조종자(AI 프리팹)를 고릅니다. */
    ENUM()
    enum class ArenaUnitKind : uint8
    {
        Player = 0, ///< 플레이어 조종자(또는 자동 전투 AI)가 쥔다 — 세트 "ArenaPlayer"
        Grunt,      ///< 다가와 때린다, 맞으면 가시로 되갚는다 — 세트 "ArenaGrunt"
        Caster,     ///< 거리를 두고 화염탄을 쏜다 — 세트 "ArenaCaster"
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 이번 프레임의 유닛 하나입니다. 디렉터가 `PrePhysics` 에서 기록하고 다른 그룹이 읽습니다. */
    struct ArenaUnitView
    {
        static constexpr int32 kPlayerTeam = 0; ///< `Team.Player` 태그를 단 유닛 · 그 유닛이 쏜 탄(`ProjectileState::_team`)
        static constexpr int32 kEnemyTeam  = 1; ///< `Team.Enemy` 태그

        GameObjectHandle _object{};
        AbsolutePosition _position{};      ///< 틱 전의 자리 — 탄 시뮬레이션 · 아레나 경계와 같은 공간이다. 월드 원점이 옮겨져도 그대로다
        uint32           _unitID{ 0 };     ///< 판 안에서 겹치지 않는 유닛 번호(`ArenaUnit::_unitID`, 0 은 없음). 탄의 맞은 대상 번호이고 다른 유닛이 빠져도 밀리지 않는다
        int32            _team{ kNoTeam }; ///< 팀 태그에서 읽은 팀 번호. 적대는 `isHostileTeam` 으로 판정한다
        ArenaUnitKind    _kind{ ArenaUnitKind::Grunt };
        uint8            _bAlive{ SW_FALSE }; ///< 쓰러지지 않았다(Dead 태그 없음).
    };
} // namespace sw
