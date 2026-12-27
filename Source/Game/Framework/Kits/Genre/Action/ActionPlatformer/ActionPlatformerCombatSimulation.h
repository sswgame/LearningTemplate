/**
 * @file ActionPlatformerCombatSimulation.h
 * @brief 액션 플랫포머의 싸움입니다. 근접 콤보(기반 `MoveTimeline` 을 쓰며, 다음 기술은 캔슬 창에서 나가고 공격을 미리 누를 수 있음), 총(기반 `WeaponState` 를 쓰며 연사, 탄창, 재장전을 처리하고 탄은 공통 발사체),
 *        패리 반사(창 안의 적 탄을 되받아침), 히트스톱(맞힌 순간 세상이 멈춤)을 다룹니다.
 * @details 한 번 호출할 때 한 프레임(`advanceFrame`)씩 진행한다. 시간 단위가 프레임이므로 결정적이다. 히트스톱 동안은 탄, 패리 창, 공격 기억이 모두 멈추고, 기술은 자기 히트스톱만 줄인다.
 *          맞았는지(히트박스 겹침)는 게임이 확인해서 `onMeleeContact` 로 알려 준다.
 *          탄은 단일 발사체 시뮬레이션(`ProjectileSimulation`)을 화면 평면(XY, z = 0)에 묶어 돌린다. 2D 를 따로 두지 않는 까닭은 그 헤더에 있다. 편은 `ProjectileState::_team`(`kPlayerTeam` · `kEnemyTeam`)이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MoveComboDef;

    class ActionPlatformerCatalog;
    class Archive;
    class PlatformTileMap;
    class WorldSeed;

    /** @brief 싸움 알림의 종류입니다. */
    enum class ActionPlatformerCombatEventKind : uint8
    {
        MoveStarted = 0, ///< `_id` 는 기술이고 `_value` 는 콤보 인덱스
        ComboEnded,      ///< `_value` 는 이어서 낸 기술 수
        GunFired,        ///< `_value` 는 나간 알 수
        ParryStarted,
        ProjectileReflected, ///< `_value` 는 탄 id
        HitstopStarted,      ///< `_value` 는 프레임 수
        ComboSwitched        ///< `_id` 는 바꾼 콤보이고 `_value` 는 그때까지 이어 낸 기술 수
    };

    /** @brief 싸움 알림 하나입니다. */
    struct ActionPlatformerCombatEvent
    {
        hashed_string                   _id{};
        int32                           _value{ 0 };
        ActionPlatformerCombatEventKind _type{ ActionPlatformerCombatEventKind::MoveStarted };
    };

    /**
     * @class ActionPlatformerCombatSimulation
     * @brief 플레이어 하나의 근접, 총, 패리와 화면 위의 투사체입니다.
     * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다).
     */
    REFLECT( Abstract )
    class SW_KIT_API ActionPlatformerCombatSimulation
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kFrameTime  = 1.0f / 60.0f; ///< 한 프레임의 시간(탄과 총에 쓴다)
        static constexpr int32   kPlayerTeam = 0;            ///< 플레이어 편 팀 번호(`TeamAttitude` 규칙의 팀)
        static constexpr int32   kEnemyTeam  = 1;            ///< 적 편 팀 번호

        /** @brief 규칙(카탈로그)과 기술 테이블을 빌려 만듭니다. 기본 생성자가 없다: 카탈로그 없는 판을 형식으로 만들 수 없으므로 메서드가 널을 검사하지 않는다. 둘은 이 객체보다 오래 산다. */
        ActionPlatformerCombatSimulation( const ActionPlatformerCatalog& catalog, const MoveCatalog& moves );

        /** @brief 화면 평면 위의 탄 하나입니다(적의 탄 · 테스트). 수명 @p lifetimeSeconds 가 지나면 사라집니다. @p team 은 `kPlayerTeam` · `kEnemyTeam` 입니다. */
        [[nodiscard]] static ProjectileState makeProjectile( const float2& position, const float2& velocity, int32 team, float32 damage, Duration lifetimeSeconds );

        /** @brief 사용할 콤보를 정하고 판을 비웁니다. 모르는 콤보면 false 를 반환합니다(근접 없이 총과 패리만 씁니다). */
        [[nodiscard]] bool initialize( const hashed_string& comboID );
        /**
         * @brief 무기 전환입니다. 콤보를 @p comboID 로 바꿉니다. 탄 · 무기 상태와 이어 낸 기술 수는 그대로입니다.
         * @details 쉬는 중이면 바로 바뀐다. 기술 중이면 새 콤보의 `switchMove` 로 캔슬할 수 있는 창에서만 바뀌고 그 기술(전환 진입 공격)을 낸 뒤 새 콤보의 첫 기술로 잇는다.
         * @return 모르는 콤보, 지금 콤보, 쿨다운 중, 창이 닫힌 때면 false 이며 그대로입니다.
         */
        [[nodiscard]] bool switchCombo( const hashed_string& comboID );
        /** @brief 지금 콤보의 id 입니다. 콤보가 없으면 빈 이름입니다. */
        hashed_string getComboID() const;
        /** @brief 다시 전환할 수 있기까지 남은 프레임 수입니다(0 이면 쿨다운이 없다). */
        int32 getSwitchCooldownFrames() const { return _switchCooldownFrames; }
        /**
         * @brief 총에 탄 @p projectile 을 넣어 장비합니다(예비탄 @p reserveAmmo, 퍼짐 시드 @p seed).
         * @return 무기가 그 탄을 받지 않거나 탄이 광선(속도 0)이면 오류를 남기고 false 이며 장비는 그대로입니다. 2D 탄은 날아가는 것뿐이다(광선 판정은 게임의 몫이다).
         */
        [[nodiscard]] bool equipGun( const WeaponDef& weapon, const ProjectileDef& projectile, int32 reserveAmmo, WorldSeed seed );

        /** @brief 공격 버튼입니다. `_attackBufferFrames` 동안 기억했다가, 쓸 수 있는 첫 프레임에 기술을 냅니다. */
        void pressAttack();
        /** @brief 패리(가드) 버튼입니다. 방어 규칙의 `reflectTime` 동안 가까운 적 탄을 되받아칩니다. */
        void pressGuard();
        /** @brief 장비 · 성장이 창 길이를 바꾸는 입구(`DefenseState::setModifiers`)입니다. */
        DefenseState&       getDefense() { return _defense; }
        const DefenseState& getDefense() const { return _defense; }
        /**
         * @brief 총을 쏩니다. 나간 알마다 플레이어 편 투사체가 생깁니다(탄속 · 사거리 · 피해는 장전한 조합 `WeaponState::getShot`).
         * @param aim 겨눈 방향(길이는 상관없다)
         */
        WeaponFireResult fireGun( const float2& origin, const float2& aim, bool bTriggerJustPressed );
        /** @brief 적의 탄 같은 투사체를 놓고 id 를 반환합니다(`makeProjectile`). */
        uint32 spawnProjectile( const ProjectileState& projectile );
        /** @brief 지금 기술이 맞았음을 알립니다(게임이 히트박스 겹침을 확인해서 호출합니다). 기술의 히트스톱을 겁니다. */
        void onMeleeContact( bool bBlocked );
        /**
         * @brief 한 프레임 진행합니다.
         * @param map 투사체가 이 지형의 벽 칸에 닿으면 없앤다
         */
        void advanceFrame( const PlatformTileMap& map, const float2& playerPosition );
        /** @brief 하던 동작(기술 · 콤보 · 공격 기억 · 방어 · 히트스톱)을 끊습니다. 쓰러진 몸이 다시 설 때 옛 휘두름이 이어지지 않게 게임이 부릅니다. 탄 · 총 · 전환 쿨다운은 그대로입니다. */
        void cancelActions();
        /** @brief @p team 편의 투사체 중 이번 프레임에 지난 길이 @p center 를 중심으로 반경 @p radius 안에 든 것을 꺼내고(맞은 것), 꺼낸 수를 반환합니다. */
        int32 takeProjectileHits( int32 team, const float2& center, float32 radius, vector<ProjectileState>& outListHit );
        void  pollEvents( vector<ActionPlatformerCombatEvent>& outListEvent );

        bool                           isFrozen() const { return _hitStop.isActive(); }
        const MoveTimeline&            getTimeline() const { return _timeline; }
        const vector<ProjectileState>& getProjectiles() const { return _projectiles.getProjectiles(); }

        /**
         * @brief 콤보 id, 기술 타임라인(기술 id), 콤보 인덱스, 공격 기억, 방어 상태, 히트스톱, 총(장비 여부와 `WeaponState`), 투사체(다음 탄 id 포함)를 씁니다.
         *        카탈로그와 기술 테이블은 생성 때 받은 것이고 무기 정의는 `equipGun` 에서 받은 것이라 싣지 않으며, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 콤보와 기술은 생성 때 받은 카탈로그에서 id 로 찾습니다. 없는 콤보나 기술이거나,
         *        총 장비 여부와 무기가 지금과 다르거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        [[nodiscard]] bool startMove( int32 comboIndex );
        /** @brief 기술을 내고 콤보 차례를 @p comboIndex 로 적습니다(전환 진입 공격은 −1). */
        [[nodiscard]] bool playMove( const hashed_string& moveID, int32 comboIndex );
        void               startHitstop( int32 frames );
        /** @brief 시간을 60Hz 프레임 수로 반올림합니다(창 · 히트스톱은 데이터에 초로 적는다). */
        static int32 toFrames( Duration duration );
        void         pushEvent( ActionPlatformerCombatEventKind type, const hashed_string& id, int32 value );

    private:
        const ActionPlatformerCatalog* _pCatalog;
        const MoveCatalog*             _pMoves;
        const MoveComboDef*            _pCombo;
        PROPERTY( CustomState )
        MoveTimeline _timeline; ///< 손 본문이 싣는다 — 기술을 `initialize` 의 기술 표에서 id 로 다시 찾는다
        PROPERTY( RuntimeState )
        ProjectileSimulation _projectiles{}; ///< 값 코덱(탄 수치 · id 검사)이 싣고, 편 · 화면 평면은 손 본문이 읽은 뒤 본다
        PROPERTY( RuntimeState )
        WeaponState _gun{}; ///< `equipGun` 이 세운 무기 정의와 id 를 견주는 검사는 WeaponState 의 읽기 검사가 한다(읽기 전에 장비한다)
        PROPERTY( Transient )
        vector<ProjectileState> _listEndedShot; ///< 이번 프레임에 벽 · 사거리에서 끝난 탄. 끝나기 전에 지난 몸을 `takeProjectileHits` 가 마저 본다
        PROPERTY( Transient )
        NotificationBuffer<ActionPlatformerCombatEvent> _eventBuffer;
        PROPERTY( RuntimeState, Min = -1 )
        int32 _comboIndex{ constant::invalid_index::kInt32 }; ///< 지금 기술의 콤보 인덱스(−1이면 쉬는 중이거나 전환 진입 공격 중)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _chainCount{ 0 }; ///< 쉬지 않고 이어 낸 기술 수(전환해도 이어진다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _switchCooldownFrames{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _attackBufferFrames{ 0 };
        PROPERTY( RuntimeState )
        DefenseState _defense{};
        PROPERTY( RuntimeState )
        HitStopClock _hitStop{};
        PROPERTY( CustomState )
        uint8 _bGunEquipped; ///< 손 본문이 지금 값과 같은지만 본다(`equipGun` 이 정한다 — 읽어 덮지 않는다)
    };
} // namespace sw
