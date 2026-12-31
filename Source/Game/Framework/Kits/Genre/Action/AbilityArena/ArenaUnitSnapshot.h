/**
 * @file ArenaUnitSnapshot.h
 * @brief 아레나 유닛의 종류와, 디렉터가 프레임마다 적는 유닛 스냅샷 한 줄입니다. 규칙(탄의 맞음)과 컴포넌트가 함께 읽습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 아레나 유닛의 종류입니다 — 어빌리티 세트 · 모양 · 조종자(AI 프리팹)를 고릅니다. 글은 스폰한 오브젝트의 이름이고 시나리오가 이 이름으로 유닛을 찾는다. */
    ENUM()
    enum class ArenaUnitType : uint8
    {
        Player    ENUMERATOR( Text = "ArenaPlayer" ),    ///< 플레이어 조종자(또는 자동 전투 AI)가 쥔다 — 세트 "ArenaPlayer"
        Grunt     ENUMERATOR( Text = "ArenaGrunt" ),     ///< 다가와 때린다, 맞으면 가시로 되갚는다 — 세트 "ArenaGrunt"
        Caster    ENUMERATOR( Text = "ArenaCaster" ),    ///< 거리를 두고 화염탄을 쏜다 — 세트 "ArenaCaster"
        Companion ENUMERATOR( Text = "ArenaCompanion" ), ///< 편성의 동료(`PartyComponent`) — 플레이어 편에서 싸운다
        Pet       ENUMERATOR( Text = "ArenaPet" ),       ///< 편성의 펫 — 팀이 없어 싸움에 끼지 않는다
        Count,
    };

    /** @brief 이번 프레임의 유닛 하나입니다. 디렉터가 `PrePhysics` 에서 기록하고 다른 그룹이 읽습니다. */
    REFLECT( DevReflect )
    struct ArenaUnitSnapshot
    {
        REFLECT_BODY( DevReflect );
        GameObjectHandle _object{};
        AbsolutePosition _position{};      ///< 틱 전의 자리 — 탄 시뮬레이션 · 아레나 경계와 같은 공간이다. 월드 원점이 옮겨져도 그대로다
        uint32           _unitID{ 0 };     ///< 판 안에서 겹치지 않는 유닛 번호(`ArenaGameModeComponent::Unit::_unitID`, 0 은 없음). 탄의 맞은 대상 번호이고 다른 유닛이 빠져도 밀리지 않는다
        int32            _team{ kNoTeam }; ///< 팀 태그에서 읽은 팀 번호. 적대는 `TeamAttitudeInfo::isHostileTeam` 으로 판정한다
        ArenaUnitType    _type{ ArenaUnitType::Grunt };
        uint8            _bAlive{ SW_FALSE }; ///< 쓰러지지 않았다(Dead 태그 없음).

        /** @brief 웨이브의 적인지 여부입니다(처치 수 · 웨이브 끝 · 적끼리 밀기가 센다). */
        static constexpr bool isArenaEnemyType( ArenaUnitType type )
        {
            return type == ArenaUnitType::Grunt || type == ArenaUnitType::Caster;
        }
    };
} // namespace sw
