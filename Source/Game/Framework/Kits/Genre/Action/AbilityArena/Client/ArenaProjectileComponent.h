/**
 * @file ArenaProjectileComponent.h
 * @brief 날아가는 투사체 하나의 모습 — 디렉터의 발사체 시뮬레이션에서 자기 탄을 읽어 메시를 옮깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;

    /**
     * @class ArenaProjectileComponent
     * @brief 투사체 프리팹의 컴포넌트입니다. 뷰(`ArenaViewComponent`)가 처음 보는 탄에 모습을 세우고 `bind` 로 그 탄 id 를 줍니다.
     * @details 탄의 운동 · 맞음 · 이펙트는 디렉터의 `ProjectileSimulation` 이 한다(`ArenaGameModeComponent`). 이 컴포넌트는 기본 틱 그룹(`DuringPhysics`)에서
     *          디렉터가 `PrePhysics` 에 돌린 탄의 위치를 읽기만 하고 자기 메시를 옮긴다. 탄이 끝났으면(맞음 · 사거리 · 판 밖) 메시를 숨기고, 뷰가 틱 밖에서 풀(`PrefabPool`)에 돌려받는다.
     *          탄을 게임 오브젝트로 돌리지 않으므로 탄 수가 늘어도 규칙 비용은 시뮬레이션 하나다. 모습은 상태 저장 전에 뷰가 걷는다.
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Projectile", Tooltip = "Shows one projectile of the arena game mode's projectile simulation" )
    class SW_KIT_CLIENT_API ArenaProjectileComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        explicit ArenaProjectileComponent( GameObject& owner );
        ~ArenaProjectileComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 디렉터 @p gameMode 의 탄 @p projectileID 를 보여 줍니다. @p position 은 쏜 자리(발 높이)이고 모습은 `_visualLift` 만큼 위에 그린다. */
        void assignProjectile( GameObjectHandle gameMode, uint32 projectileID, const float3& position );
        /** @brief 탄이 끝나 숨었습니다 — 뷰가 풀에 돌려줄 때입니다. */
        bool isFinished() const { return _bFinished == SW_TRUE; }
        /** @brief 풀 반환: 탄 id 를 비우고, 끝나며 숨긴 메시를 프리팹대로 다시 보이게 둡니다(꺼진 오브젝트라 그려지지 않는다). 디렉터 · 자리는 `bind` 가 정합니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

    private:
        void placeMesh( const float3& position );
        void setMeshVisible( bool bVisible ) const;
        void finish();

    private:
        PROPERTY( Category = "Projectile", DisplayName = "Visual Lift", Tooltip = "Drawn this high above the hit point (chest height)", Units = m )
        float32 _visualLift{ 0.9f };

        PROPERTY( Transient )
        uint32 _projectileID; ///< 디렉터 시뮬레이션의 탄 id(0 = 아직 없다)
        PROPERTY( Transient )
        uint32 _indexHint; ///< 탄 목록에서 지난번 찾은 번호(`findProjectile` 의 힌트)
        PROPERTY( Transient )
        SceneTransformSlotRef _transform; ///< 자기 메시
        PROPERTY( Transient )
        uint8                  _bFinished : 1;
        [[maybe_unused]] uint8 _reserved  : 7;
    };
} // namespace sw
