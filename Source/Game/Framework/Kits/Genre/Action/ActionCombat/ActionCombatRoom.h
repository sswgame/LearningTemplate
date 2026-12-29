/**
 * @file ActionCombatRoom.h
 * @brief 던전과 보스 룸용 실시간 클리어 게이트 전투입니다(던그리드 스타일의 아이디어).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBase.h"
#include "Core/Math/AABB.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Physics/Collision/CollisionLayers.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternBrain.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Movement/FacingDirection.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 액션 룸을 클리어했음을 알립니다(`ActionCombatRoom` 에서 마지막 적이 쓰러진 프레임에 냅니다). */
    struct SW_KIT_API RoomClearedEvent final : EventBase
    {
        string                 _mapPath;           ///< 클리어한 맵
        uint8                  _bBossDefeated : 1; ///< 보스 처치 여부
        [[maybe_unused]] uint8 _reserved      : 7;

        /** @brief 보스 미처치와 예약 비트를 0으로 초기화합니다. */
        RoomClearedEvent() noexcept
            : _bBossDefeated{ SW_FALSE }
            , _reserved{ 0 } {}

        SW_DECLARE_GAMEPLAY_EVENT( RoomClearedEvent );
    };

    /** @brief 액션 룸에서 플레이어가 패배했음을 알립니다(`ActionCombatRoom::onPlayerDefeated`). */
    struct SW_KIT_API PlayerDefeatedInRoomEvent final : EventBase
    {
        string _returnMapPath; ///< 복귀할 오버월드 맵
        SW_DECLARE_GAMEPLAY_EVENT( PlayerDefeatedInRoomEvent );
    };

    /** @brief 클리어 게이트의 잠금이 바뀌었음을 알립니다(`ActionCombatRoom` 에서 전투를 시작할 때 닫히고, 클리어하거나 패배하면 열립니다). */
    struct SW_KIT_API ClearGateStateChangedEvent final : EventBase
    {
        string                 _zoneID;         ///< 존 ID
        uint8                  _bLocked    : 1; ///< 잠김 여부
        uint8                  _bTriggered : 1; ///< 방에 들어서면 닫히는 트리거인지
        [[maybe_unused]] uint8 _reserved   : 6;

        /** @brief 열림, 비트리거, 예약 비트로 초기화합니다. */
        ClearGateStateChangedEvent() noexcept
            : _bLocked{ SW_FALSE }
            , _bTriggered{ SW_FALSE }
            , _reserved{ 0 } {}

        SW_DECLARE_GAMEPLAY_EVENT( ClearGateStateChangedEvent );
    };

    class Archive;

    // ------------------------------------------------------------------------------
    // 1) 룸 종류와 프레임 입출력(FacingDirection 은 Runtime/Character/Movement/FacingDirection.h)
    // ------------------------------------------------------------------------------
    /** @brief 액션 룸 전투 종류입니다. */
    ENUM()
    enum class ActionCombatRoomType : uint8
    {
        None = 0,
        Hall,
        Boss,
    };

    /** @brief 한 프레임의 플레이어 입력입니다(위치, 방향, 공격과 대시). */
    struct ActionCombatRoomFrameInput
    {
        float2                 _playerPosition{ 0.0f, 0.0f };
        FacingDirection        _facing = FacingDirection::Right;
        uint8                  _bAttackPressed : 1;
        uint8                  _bDashPressed   : 1;
        [[maybe_unused]] uint8 _reserved       : 6;
        optional<float32>      _attackDamage{}; ///< 이번 공격의 피해(방어 전). 비어 있으면 룸 규칙의 `_playerAttackDamage` 다. 무기가 피해를 정하는 게임이 채운다

        /** @brief 공격과 대시 비트를 0으로 초기화합니다. */
        ActionCombatRoomFrameInput()
            : _bAttackPressed{ SW_FALSE }
            , _bDashPressed{ SW_FALSE }
            , _reserved{ 0 } {}
    };

    /** @brief 한 프레임의 전투 결과입니다(피격, 클리어, 대시 시작). */
    struct ActionCombatRoomFrameResult
    {
        int32                  _damageToPlayer{ 0 };   ///< 이번 프레임에 플레이어가 받은 피해(방어를 빼기 전 값이다. 플레이어의 방어와 HP 는 게임이 가진다)
        int32                  _hitCount{ 0 };         ///< 이번 프레임에 플레이어 공격이 닿은 적 수(각성 게이지가 읽는다)
        int32                  _enemyVolleyCount{ 0 }; ///< 이번 프레임에 적이 쏜 횟수(한 번에 여러 발을 쏴도 1이다. 소리와 연출에 쓴다)
        vector<hashed_string>  _listDefeatedMonster{}; ///< 이번 프레임에 플레이어 공격에 쓰러진 적의 종 id(처치 보상은 부르는 쪽이 `MonsterDef::_listDrop` 으로 준다 — 보상 종류를 룸이 정하지 않는다)
        uint8                  _bClearedThisFrame : 1;
        uint8                  _bBossDefeated     : 1;
        uint8                  _bDashStarted      : 1;
        [[maybe_unused]] uint8 _reserved          : 5;

        /** @brief 클리어, 보스, 대시 비트를 0으로 초기화합니다. */
        ActionCombatRoomFrameResult()
            : _bClearedThisFrame{ SW_FALSE }
            , _bBossDefeated{ SW_FALSE }
            , _bDashStarted{ SW_FALSE }
            , _reserved{ 0 } {}
    };

    /**
     * @brief 이 룸이 어디에 있는지 나타냅니다. 룸 이벤트에 실립니다(`ActionCombatRoom::setSite`).
     * @details 룸은 전투만 안다. 어느 맵과 존의 룸인지, 지면 어디로 돌아가는지는 룸을 연 게임이 정한다.
     */
    struct ActionCombatRoomSite
    {
        string _mapPath;       ///< 이 룸의 맵(`RoomClearedEvent::_mapPath`)
        string _zoneID;        ///< 클리어 게이트가 걸린 존(`ClearGateStateChangedEvent::_zoneID`)
        string _returnMapPath; ///< 졌을 때 돌아갈 오버월드 맵(`PlayerDefeatedInRoomEvent::_returnMapPath`)
    };

    // ------------------------------------------------------------------------------
    // 2) ActionCombatRoom: 적과 투사체를 스폰하고, 클리어하면 게이트를 연다
    // ------------------------------------------------------------------------------
    /**
     * @brief 플레이어 쪽 조절 값입니다. 적의 수치는 몬스터 정의(`MonsterDef`)에 있습니다. 값은 데이터(디렉터의 `_roomSettings`)에 있고 코드에는 기본값이 없다 — 디렉터가 그대로 넘긴다.
     * @details 대시 쿨다운은 `update` 가 넣는 값이자 `getDashFill` 의 분모라 이 칸 하나만 둔다(둘로 두면 게이지가 쿨다운과 어긋난다).
     */
    REFLECT()
    struct SW_KIT_API ActionCombatRoomRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _dashCooldown{}; ///< `getDashFill` 의 분모이기도 하다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _dashInvulnerable{}; ///< 대시가 주는 무적
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _hitInvulnerable{}; ///< 맞았을 때의 무적 — 대시 무적보다 길다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _attackCooldown{};
        PROPERTY( Required, Min = 0.0 )
        float32 _playerAttackDamage{ 0.0f }; ///< 적의 방어(`MonsterDef::_def`)를 뺀 값이 들어간다
        PROPERTY( Required, Min = 0.01, Units = m )
        float32 _playerRadius{ 0.0f }; ///< 피격 상자 반지름이다. 뷰(`ActionCombatViewComponent`)도 이 값으로 그려 판정과 그림이 한 값이다
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _attackReach{ 0.0f }; ///< 공격 상자 중심이 바라보는 쪽으로 떨어진 거리
        PROPERTY( Required, Min = 0.01, Units = m )
        float32 _attackRadius{ 0.0f };
    };

    /** @brief 룸에 스폰할 적 하나입니다. 종 id(`MonsterCatalog`)와 위치(m)입니다. 게임 모드 컴포넌트가 씬 PROPERTY 로 듭니다. */
    REFLECT()
    struct ActionCombatRoomSpawnDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Monster id (MonsterCatalog)" )
        hashed_string _monsterID;
        PROPERTY( Units = m, Tooltip = "Room-plane position" )
        float2 _position{ 0.0f, 0.0f };
    };

    /**
     * @brief 룸 종류마다 어느 종을 어디에 세울지입니다. 게임이 `setLayout` 으로 넘깁니다(언리얼의 레벨에 놓인 스폰 지점 자리).
     * @details 코드에 내장 배치가 없습니다. 비어 있는 종류로 싸움을 시작하면 오류를 남기고 적 없이 시작합니다.
     */
    struct ActionCombatRoomLayout
    {
        vector<ActionCombatRoomSpawnDef> _listEntranceSpawn;
        vector<ActionCombatRoomSpawnDef> _listHallSpawn;
        vector<ActionCombatRoomSpawnDef> _listBossSpawn;
    };

    /** @brief 룸의 적 하나를 읽은 값입니다. 번호는 `collectLockCandidates` 와 같은 순번이고 싸움이 끝날 때까지 바뀌지 않는다. */
    struct ActionCombatRoomEnemy
    {
        float2  _position{};
        float32 _healthRatio{ 0.0f };
        float32 _radius{ 0.0f };
        uint32  _index{ 0 };
        bool    _bAlive{ false };
        bool    _bHeld{ false };    ///< 붙잡혀 멈춰 있다(`holdEnemy`)
        bool    _bDormant{ false }; ///< 아직 알아채지 못했다(`setEnemyDormant`)
    };

    /**
     * @brief 적과 보스의 투사체를 스폰하고, 클리어하면 클리어 게이트를 엽니다.
     * @details 상태가 바뀔 때마다 "game" 채널에 룸 이벤트를 낸다(언리얼 GameMode 의 브로드캐스트에 해당하며 `GameEventUtil::send` 를 쓴다).
     *          - 전투를 시작하면(`startEntrance`, `startHall`, `startBoss`) 게이트가 닫힌다(`ClearGateStateChangedEvent` 의 잠김과 진입 트리거).
     *          - 클리어하면 남은 적 탄을 지우고 `RoomClearedEvent`(보스를 쓰러뜨렸는지 포함. 적을 세우지 못한 보스 룸은 아니다)를 낸 뒤 게이트가 열린다.
     *          - 플레이어가 패배하면(`onPlayerDefeated`) `PlayerDefeatedInRoomEvent` 를 낸 뒤 게이트가 열리고 룸이 비워진다.
     *          HUD 와 오버월드는 `update` 의 반환값으로 결과를 확인하지 않고 이 이벤트로 받는다.
     *          적의 수치(HP, 반지름, 속도, 닿은 피해, 방어, 사격)는 게임이 게임 서비스로 등록한 `MonsterCatalog` 에서 종 id 로 찾는다. 코드에 내장 정의가 없으므로
     *          카탈로그가 없거나 그 종이 없으면 오류를 남기고 그 적을 세우지 않는다.
     *          싸움을 시작할 때 그 싸움에 나온 종의 정의를 복사해 둔다(싸움 도중 카탈로그가 다시 로드되어도 영향이 없다). 방 배치(어느 종을 어디에 둘지)는 게임이 넘기는 `ActionCombatRoomLayout` 이다.
     *          적은 오브젝트가 아니라서 어빌리티 시스템을 거치지 않는다 — 룸의 고정 방어 공식(`DamageMath::applyArmor`)으로 계산한다.
     *          적의 탄은 단일 발사체 시뮬레이션(`ProjectileSimulation`)을 룸 평면(x, y, z = 0)에 묶어 돌리고, 플레이어 맞음(무적 · 한 프레임 한 번)만 룸이 본다.
     *          탄 수치는 사격 줄이 가리키는 탄 정의(게임 서비스 `ProjectileCatalog`)다. 몬스터 카탈로그와 같은 길(서비스)로 받고, 종을 처음 세울 때 그 종의 탄을 함께 풀어 둔다.
     *          패턴이 있는 종(`MonsterDef::_patternID`)은 `archetype` 추적과 사격 간격 대신 패턴 두뇌(`AIPatternBrain`)가 돌린다. 패턴의 프레임은 60 Hz 이고(`constant::time::kDefaultFixedStepSeconds`)
     *          `moveX` 는 플레이어 쪽이 양수(속도는 `_stats._speed`), `fire` 상태에 들어서면 `<Shot>` 한 차례를 쏘고, 닿은 피해는 `attack` 상태 동안만 든다. 맞으면 `onHit`, 남은 체력 비율로 `<Phase>` 가 넘어간다.
     */
    REFLECT()
    class SW_KIT_API ActionCombatRoom
    {
    public:
        REFLECT_BODY();

        /** @brief 비활성(None)과 게이트 닫힘 상태로 시작합니다. */
        ActionCombatRoom();

        /** @brief 이 룸이 어디에 있는지 정합니다(이벤트에 실립니다). `clear` 로 지워지지 않습니다. */
        void setSite( const ActionCombatRoomSite& site ) { _site = site; }
        /** @brief 이 룸이 어디에 있는지 반환합니다. */
        const ActionCombatRoomSite& getSite() const { return _site; }
        /** @brief 플레이어 조절 값을 정합니다. `clear` 로 지워지지 않습니다. */
        void                         setSettings( const ActionCombatRoomRules& settings ) { _settings = settings; }
        const ActionCombatRoomRules& getSettings() const { return _settings; }
        /** @brief 룸 종류마다의 적 배치를 정합니다. `clear` 로 지워지지 않습니다. */
        void setLayout( const ActionCombatRoomLayout& layout ) { _layout = layout; }

        /** @brief 룸 상태와 액터를 비웁니다. */
        void clear();
        /** @brief 입구 연출을 시작합니다. */
        void startEntrance();
        /** @brief 홀 전투를 시작합니다. */
        void startHall();
        /** @brief 보스 전투를 시작합니다. */
        void startBoss();

        /** @brief 룸이 활성인지 반환합니다. */
        bool isActive() const { return _type != ActionCombatRoomType::None; }
        /** @brief 룸 종류를 반환합니다. */
        ActionCombatRoomType getType() const { return _type; }
        /** @brief 플레이어 무적 여부를 반환합니다. */
        bool isPlayerInvulnerable() const { return _invulnerable.isActive(); }
        /** @brief 공격 쿨다운이 끝나 다음 공격 입력이 먹으면 true 를 반환합니다. */
        bool isAttackReady() const { return _attackCooldown.isActive() == false; }
        /** @brief 남은 공격 쿨다운을 버립니다. 커맨드 기술이 진행을 정하는 게임이 부릅니다(후딜 캔슬). */
        void clearAttackCooldown() { _attackCooldown.clear(); }
        /** @brief 플레이어 무적을 @p duration 까지 늘립니다(이미 더 길면 그대로). 대시 말고 다른 몸놀림(주목 회피)이 무적을 줄 때 게임이 부릅니다. */
        void extendPlayerInvulnerable( Duration duration ) { _invulnerable.extendTo( duration ); }
        /**
         * @brief 살아 있는 적을 록온 후보로 @p outListCandidate 에 채웁니다(앞의 내용은 지운다). 자리는 룸 평면 (x, y) 를 (x, 0, y) 로 둔 것이고, id 는 적의 순번 + 1 입니다(0 은 록온의 빈 값).
         * @details 순번은 싸움이 끝날 때까지 바뀌지 않는다(죽은 적도 목록에 남는다). 싸움을 다시 시작하면 번호가 다시 매겨진다.
         */
        void collectLockCandidates( vector<LockOnCandidate>& outListCandidate ) const;
        /** @brief 쓰러진 적까지 모든 적을 @p outListEnemy 에 순번대로 채웁니다(앞의 내용은 지운다). */
        void collectEnemies( vector<ActionCombatRoomEnemy>& outListEnemy ) const;
        /**
         * @brief 근접 공격 상자 밖의 타격(던진 무기 · 처형 · 늘어나는 팔)을 적 @p index 에 줍니다. 방어 공식은 근접 공격과 같고 맞은 뒤 무적은 보지 않는다.
         * @details 쓰러지면 종 id 를 @p outResult 에 더합니다(보상은 근접 처치와 같이 부르는 쪽이 준다). 클리어 판정은 다음 `update` 가 한다. 없거나 죽은 적이면 false 입니다.
         */
        [[nodiscard]] bool strikeEnemy( uint32 index, float32 damage, ActionCombatRoomFrameResult& outResult );
        /** @brief 적 @p index 를 @p duration 동안 멈춥니다(걷지도 쏘지도 않는다). 이미 더 길면 그대로입니다. */
        void holdEnemy( uint32 index, Duration duration );
        /** @brief 적 @p index 가 알아챘는지 정합니다. 알아채지 못한 적은 걷지도 쏘지도 않는다(닿은 피해는 든다). 스폰한 적은 알아챈 상태입니다. */
        void setEnemyDormant( uint32 index, bool bDormant );
        /** @brief 이 입력으로 `update` 하면 공격이 적에게 닿는지입니다. 닿을 때만 닳는 무기가 `update` 앞에서 이 걸음의 피해를 정할 때 본다. */
        bool willAttackHit( GameSeconds frameTime, const ActionCombatRoomFrameInput& input ) const;
        /** @brief 대시 쿨다운 게이지(0~1)를 반환합니다. */
        float32 getDashFill() const;
        /** @brief 보스 룸의 HP 게이지(0~1)입니다. 적 HP 합을 최대 HP 합으로 나눈 값이고, 보스가 하나면 그 보스의 비율입니다. 보스 룸이 아니면 0 입니다. */
        float32 getBossHPFill() const;
        /** @brief 살아 있는 적 수를 반환합니다. */
        int32 getAliveEnemyCount() const;

        /** @brief 한 프레임 전투를 갱신합니다. 이 프레임에 클리어했으면 룸 이벤트를 냅니다(클래스 설명 참고). */
        ActionCombatRoomFrameResult update( GameSeconds frameTime, const ActionCombatRoomFrameInput& input );
        /**
         * @brief 플레이어가 이 룸에서 졌음을 알립니다. `PlayerDefeatedInRoomEvent` 와 게이트 열림을 내고 룸을 비웁니다. 룸이 활성이 아니면 아무것도 하지 않습니다.
         * @details 룸은 플레이어 HP 를 가지지 않는다(피해는 `ActionCombatRoomFrameResult::_damageToPlayer` 로 돌려주고 게임이 깎는다). 그래서 패배는 HP 를 가진 게임이 알린다.
         *          언리얼에서 폰의 죽음을 GameMode 에 알리고 GameMode 가 브로드캐스트하는 것과 같다.
         */
        void onPlayerDefeated();
        /** @brief 살아 있는 적마다 @p visit( 자리, 그 종의 정의 ) 를 부릅니다 — 그리기는 클라이언트(`Game_Client_ActionCombat`)가 한다. 반경(`_stats._radius`)과 모습(`_prefab`)은 정의에 있다. */
        template <typename TVisit>
        void forEachLiveCombatant( TVisit&& visit ) const
        {
            for ( const Combatant& combatant : _listCombatant )
            {
                if ( combatant._bAlive != SW_FALSE )
                    visit( combatant._position, _listMonsterDef[combatant._defIndex] );
            }
        }
        /** @brief 날고 있는 적 투사체입니다(그리기 · 감시용 읽기). */
        const vector<ProjectileState>& getProjectiles() const { return _projectiles.getProjectiles(); }

        /**
         * @brief 종류, 클리어, 공격, 대시, 무적 남은 시간, 이번 싸움의 종 id를 씁니다(보스 최대 체력 같은 수치는 정의가 가지고 있습니다). 적(위치, 체력, 사격 시간, 종 인덱스, 생존)과 투사체도 씁니다.
         *        종 id 로 다시 찾는 정의만 손 본문이 싣고, 나머지는 리플렉션 상태 칸이다. 적의 종 인덱스 · 체력 범위와 탄의 룸 평면 · 피해는 정의를 다시 찾은 뒤 손 본문이 본다.
         *        위치 정보(`ActionCombatRoomSite`)는 게임이 `setSite` 로 설정하는 값이고 충돌 레이어는 생성자에서 정하는 값이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 종 정의는 지금의 카탈로그 서비스에서 다시 찾습니다. 카탈로그에 없는 종이거나 체력이 그 종의 최대를 넘거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         *        상태를 바꿔도 룸 이벤트(게이트, 클리어)는 내지 않습니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 룸에 있는 적 하나입니다. 수치는 그 종의 정의(`_listMonsterDef[_defIndex]`)에서 읽습니다. 상태 칸(`_listCombatant`)의 원소라 리플렉션 생성 코드가 보도록 공개한다. */
        REFLECT()
        struct Combatant
        {
            REFLECT_BODY();
            PROPERTY()
            float2 _position{};
            PROPERTY()
            float32 _hp{ 1.0f };
            PROPERTY()
            Countdown _attackTimer{}; ///< 다음 사격까지 남은 시간(쏘는 종만). 패턴이 있는 종은 다음 패턴 프레임까지 남은 시간이다
            PROPERTY()
            Countdown _invulnerableTimer{}; ///< 맞은 뒤 무적이 남은 시간(`MonsterStatsDef::_invincibility`). 남아 있는 동안 플레이어 공격이 닿지 않는다
            PROPERTY()
            Countdown _holdTimer{}; ///< 붙잡혀 멈춘 남은 시간
            PROPERTY()
            uint16 _defIndex{ 0 }; ///< `_listMonsterDef` 의 인덱스
            PROPERTY()
            uint8 _bAlive : 1;
            PROPERTY()
            uint8                  _bDormant : 1;
            [[maybe_unused]] uint8 _reserved : 6;

            /** @brief 살아 있는 상태로 초기화합니다. */
            Combatant()
                : _bAlive{ SW_TRUE }
                , _bDormant{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

    private:
        friend struct ActionCombatRoomTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이번 걸음(@p frameTime)의 쿨다운이 흐른 뒤 공격 입력이 먹으면 true 입니다(`update` 가 쿨다운을 먼저 흘린다). */
        bool isAttackReadyAfter( GameSeconds frameTime ) const { return _attackCooldown.getRemaining() <= frameTime.count(); }

    private:
        static constexpr uint8 kLayerPlayer     = 0; ///< 플레이어 히트
        static constexpr uint8 kLayerEnemy      = 1; ///< 적 히트
        static constexpr uint8 kLayerPlayerAtk  = 2; ///< 플레이어 공격
        static constexpr uint8 kLayerProjectile = 3; ///< 적 투사체

        /** @brief 종 @p monsterID 의 적 하나를 @p position 에 스폰합니다. 정의가 없으면 스폰하지 않습니다(`getOrCreateMonsterDef` 가 오류를 남깁니다). */
        void spawnMonster( const hashed_string& monsterID, const float2& position );
        /** @brief 싸움을 시작합니다. 룸을 비우고 종류를 정해 게이트가 닫혔음을 알린 뒤 @p listSpawn 의 적을 세웁니다. 배치가 비어 있으면 오류를 남깁니다(@p pTypeName 은 로그용 이름). */
        void startFight( ActionCombatRoomType type, const vector<ActionCombatRoomSpawnDef>& listSpawn, const utf8* pTypeName );
        /**
         * @brief 이번 싸움의 정의 목록에서 @p monsterID 의 인덱스를 찾습니다. 없으면 카탈로그 서비스에서 찾아 목록에 추가하고 사격 줄의 탄을 풉니다(`_listMonsterShot`).
         * @return 정의 인덱스입니다. 카탈로그가 없거나 그 id 가 없거나, 쏘는 종인데 탄 카탈로그가 없거나 탄이 없거나 수명 · 사거리가 둘 다 없는 탄이면 -1 이고 오류를 남깁니다.
         */
        int32 getOrCreateMonsterDef( const hashed_string& monsterID );
        /** @brief 플레이어 공격을 시도합니다. 쓰러진 적의 종 id 를 @p outResult 에 더합니다. */
        void tryPlayerAttack( const ActionCombatRoomFrameInput& input, ActionCombatRoomFrameResult& outResult );
        /** @brief 액터를 갱신합니다. 적이 쏜 횟수를 @p outResult 에 더합니다. */
        void updateCombatant( GameSeconds frameTime, float32 playerX, float32 playerY, ActionCombatRoomFrameResult& outResult );
        /** @brief 패턴이 있는 적 @p index 를 이번 걸음에 밀린 패턴 프레임만큼 돌립니다(단계 넘기기 · 걷기 · 쏘기). */
        void updatePattern( size_t index, GameSeconds frameTime, const float2& player, ActionCombatRoomFrameResult& outResult );
        /** @brief 적 @p combatant 가 @p player 를 겨눠 그 종의 사격 줄을 한 차례 쏩니다. */
        void fireVolley( const Combatant& combatant, const float2& player );
        /** @brief 적 @p index 에 닿으면 피해가 드는지입니다. 패턴이 있는 적은 `attack` 상태 동안만이고, 없는 적은 늘 든다. */
        bool hasContactDamage( size_t index ) const;
        /** @brief 투사체를 갱신하고 이번 걸음의 사건을 반환합니다(다음 걸음까지 유효). */
        const vector<ProjectileEvent>& updateProjectiles( float32 deltaTime );
        /** @brief 플레이어 피격을 처리합니다. 이번 걸음에 끝난 탄은 @p listProjectileEvent 로 봅니다. */
        void resolvePlayerHits( float32 playerX, float32 playerY, const vector<ProjectileEvent>& listProjectileEvent, ActionCombatRoomFrameResult& outResult );
        /** @brief 클리어 상태를 갱신합니다. 이 프레임에 클리어했으면 룸 이벤트를 냅니다. */
        void refreshCleared( ActionCombatRoomFrameResult& outResult );
        /** @brief 클리어 게이트가 바뀌었음을 알립니다(`ClearGateStateChangedEvent`). */
        void sendGateState( bool bLocked, bool bTriggered ) const;
        /** @brief 적의 맞음 상자를 반환합니다(그 종의 `_radius`). */
        AABB computeCombatantBounds( const Combatant& combatant ) const;
        /** @brief 지금부터 @p elapsed 뒤에 공격 상자 @p attackBox 가 그 적을 맞힐 수 있는지입니다(살아 있음 · 무적 끝남 · 겹침). */
        bool canStrike( const AABB& attackBox, const Combatant& combatant, GameSeconds elapsed ) const;
        /** @brief 이번 걸음에 탄(변의 반 `_radius` 인 상자)이 지난 길이 @p hurtBox 에 닿았는지입니다. 끝 자리만 보면 빠른 탄이 몸을 건너뛴다. */
        static bool hasPassedThrough( const ProjectileState& projectile, const AABB& hurtBox );
        /** @brief 플레이어 피격 박스를 반환합니다. */
        AABB playerHurtBox( float32 x, float32 y ) const;
        /** @brief 플레이어 공격 박스를 반환합니다. */
        AABB playerAttackBox( float32 x, float32 y, FacingDirection facing ) const;

    private:
        PROPERTY( NoSave )
        ActionCombatRoomSite _site;
        PROPERTY( NoSave )
        ActionCombatRoomRules _settings;
        PROPERTY( NoSave )
        ActionCombatRoomLayout _layout;
        PROPERTY( RuntimeState )
        ActionCombatRoomType _type{ ActionCombatRoomType::None };
        PROPERTY( NoSave )
        CollisionLayers _layers;
        PROPERTY( RuntimeState )
        vector<Combatant> _listCombatant{};
        PROPERTY( RuntimeState )
        ProjectileSimulation _projectiles{};
        PROPERTY( CustomSave )
        vector<MonsterDef> _listMonsterDef; ///< 이번 싸움에 나온 종의 정의 복사본(`Combatant::_defIndex` 가 가리킨다). 손 본문이 종 id 로 싣고 지금 카탈로그에서 다시 찾는다
        PROPERTY( NoSave )
        vector<vector<ResolvedShot>> _listMonsterShot; ///< `_listMonsterDef` 와 같은 순서로, 그 종의 사격 줄마다 푼 탄(싸움 도중 탄 카탈로그를 다시 읽어도 그대로다)
        PROPERTY( NoSave )
        shared_ptr<const GameCatalog<AIPatternDef>> _pPatternTable; ///< 이번 싸움의 패턴 표 사본. 두뇌가 빌리므로 힙에 둔다(룸을 옮기거나 복사해도 주소가 그대로다). 패턴 종이 없는 싸움은 비었다
        PROPERTY( CustomSave )
        vector<optional<AIPatternBrain>> _listBrain; ///< `_listCombatant` 와 같은 순서. 패턴이 없는 종의 자리는 비었다. 손 본문이 패턴이 있는 적만 싣는다
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{};
        PROPERTY( RuntimeState )
        Countdown _dashCooldown{};
        PROPERTY( RuntimeState )
        Countdown _invulnerable{}; ///< 피격 후 무적 시간
        PROPERTY( RuntimeState )
        uint8                  _bCleared : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
