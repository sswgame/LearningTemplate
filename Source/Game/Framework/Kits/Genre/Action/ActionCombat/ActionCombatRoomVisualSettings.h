/**
 * @file ActionCombatRoomVisualSettings.h
 * @brief 액션 룸의 모습 값입니다 — 살아 있는 적과 탄을 어떤 높이 · 색의 공으로 보이는지. 룸을 도는 쪽(키트의 디렉터 · 룸을 빌려 쓰는 게임)의 클라이언트 뷰가 함께 씁니다.
 * @details 룸 규칙(`ActionCombatRoom`)은 보이는 일을 모른다(렌더 의존 없음). 여기서는 무엇을 어디에 보일지만 정하고, 프리팹으로 보이는 일은 클라이언트 뷰가 한다 — 공유 코드는 클라이언트 헤더를 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 액션 룸의 모습 값입니다. 파일 머리말 참고. */
    REFLECT()
    struct SW_KIT_API ActionCombatRoomVisualSettings
    {
        REFLECT_BODY();
        PROPERTY( DisplayName = "Hall Actor Color" )
        SRGBColor _hallCombatantColor{ 1.0f, 0.55f, 0.2f, 1.0f };
        PROPERTY( DisplayName = "Boss Actor Color" )
        SRGBColor _bossCombatantColor{ 1.0f, 0.25f, 0.2f, 1.0f };
        PROPERTY( DisplayName = "Projectile Color" )
        SRGBColor _projectileColor{ 1.0f, 0.9f, 0.2f, 1.0f };
        PROPERTY( DisplayName = "Actor Height", Tooltip = "Height of an actor's center above the floor", Units = m )
        float32 _combatantHeight{ 0.5f };
        PROPERTY( DisplayName = "Projectile Height", Tooltip = "Height of a projectile's center above the floor", Units = m )
        float32 _projectileHeight{ 0.4f };

        /**
         * @brief 살아 있는 적과 탄마다 공 하나를 @p views(클라이언트의 `PrefabViewPoolSet`)에 보입니다. 싸움이 없는 룸(`ActionCombatRoom::isActive`)은 보이지 않습니다.
         * @details 적은 그 종의 모습 프리팹(`MonsterDef::_prefab`)이고, 탄과 프리팹을 적지 않은 종은 @p spherePrefab 이다. 형식을 템플릿 인자로 받는 것은 공유 코드가 클라이언트 헤더를 쓰지 않기 때문이다.
         */
        template <typename TViews, typename TManager>
        void showSpheres( const ActionCombatRoom& room, TViews& views, TManager& manager, const AssetRef<PrefabAsset>& spherePrefab ) const
        {
            if ( room.isActive() == false )
                return;
            const SRGBColor& combatantColor = room.getKind() == ActionCombatRoomKind::Boss ? _bossCombatantColor : _hallCombatantColor;
            room.forEachLiveCombatant( [this, &views, &manager, &spherePrefab, &combatantColor]( const float2& position, const MonsterDef& monster )
            {
                (void)views.show( manager, monster._prefab.empty() ? spherePrefab : monster._prefab, AbsolutePosition::fromGround( position, _combatantHeight ),
                                  float3{ monster._stats._radius * 2.0f }, 0.0f, combatantColor );
            } );
            for ( const ProjectileState& projectile : room.getProjectiles() )
            {
                (void)views.show( manager, spherePrefab, AbsolutePosition::fromGround( float2{ projectile._position._x, projectile._position._y }, _projectileHeight ),
                                  float3{ projectile._radius * 2.0f }, 0.0f, _projectileColor );
            }
        }
    };
} // namespace sw
