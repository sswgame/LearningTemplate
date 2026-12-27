/**
 * @file ArenaGameModeComponent.h
 * @brief 아레나 키트(`Game_AbilityArena`)의 디렉터입니다. 웨이브, 쓰러뜨린 수, 플레이어 다시 스폰, 투사체 시뮬레이션, 로그를 맡고 유닛 프리팹 스폰을 지시합니다.
 * @details 언리얼의 GameMode/GameState 에 해당합니다. 씬에 하나만 둡니다. 어빌리티, 이펙트, 어트리뷰트는 프레임워크(`AbilitySystemComponent`)와 데이터
 *          (팩의 `*.abilities.xml`)가 맡고, 적의 체력 · 공격력 · 이동 속도는 몬스터 표(팩의 `*.monsters.xml`, `MonsterCatalog`)가 정한다. 유닛 하나의 몸은 폰 쪽 `ArenaUnitComponent`(의도만 읽는다)가, 판단은 조종자
 *          (플레이어 조종자, `ArenaEnemyAIComponent`, `ArenaAutoBattleAIComponent`)가 맡는다. 이 컴포넌트는 "언제 누가 등장하고 누가 쓰러졌는가, 누가 누구를 조종하는가"만 안다.
 *          키트 세 갈래의 가운데다 — 투사체의 모습 · 유닛 색 · 쓰러짐 연출은 클라이언트 모듈(`Game_Client_AbilityArena` 의 `ArenaViewComponent` · `ArenaSquashOnDeathComponent`)이
 *          이 디렉터의 읽기 API(`getUnits` · `getProjectiles`)로만 그린다. 전용 서버는 그 모듈을 짓지 않는다. 입력은 폰의 의도(플레이어 조종자)로만 들어온다.
 *
 *          틱 규칙은 다음과 같다. 디렉터는 `TickGroup::PrePhysics` 에서 유닛 스냅샷(위치, 팀, 생존 여부)을 한 번 기록하고 그 스냅샷으로 투사체를 한 걸음 돌린다.
 *          유닛과 투사체의 모습(`DuringPhysics`), 카메라(`PostUpdate`)는 그것을 읽기만 한다(목록은 `data()` 로 읽는다). 스폰과 빙의는 틱 안에서 할 수 없으므로 요청을 쌓아 두었다가
 *          `executeOrDeferPostTick` 한 번으로 틱이 끝난 뒤에 처리한다. 효과음도 그때 낸다.
 *
 *          투사체는 단일 발사체 시뮬레이션(`ProjectileSimulation`) 하나에서 아레나 바닥(법선 Y) 평면으로 돈다. 날아가는 값은 어빌리티가 가리키는 탄 정의(게임 서비스 `ProjectileCatalog`)이고,
 *          탄마다 실은 어빌리티 이펙트 스펙은 탄 id 로 찾는 짐(`ProjectilePayload`)이다 — 스펙은 쏜 쪽 어빌리티 시스템을 가리키는 런타임 값이라 탄 상태 바이트에 넣지 않는다.
 *          맞으면 스펙을 틱 뒤 게임 스레드에서 맞은 쪽 어빌리티 시스템에 건다. 이펙트의 적용 · 차단(BlockedTag)은 그 어빌리티 시스템의 규칙이고 탄은 나르기만 한다.
 *          이 엔진의 어빌리티 시스템은 복제 · 예측을 하지 않는다. 언리얼 GAS 도 투사체는 서버의 액터가 GameplayEffectSpecHandle 을 들고 날아 서버에서 거는 길이고
 *          투사체 자체를 예측하지 않는다(기억에 의존한 비교) — 복제가 생기면 시뮬레이션은 결정적이라 서버 권위 그대로 두고 짐(스펙)만 서버에 남기면 된다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaUnitSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/LinkAttackTracker.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Control/AutoPlayPossession.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;
    struct AbilitySetDef;
    struct DamageAppliedEvent;
    class Archive;
    class GameObject;
    class GameObjectManager;
    class MonsterCatalog;
    struct MonsterDef;
    class PartyComponent;
    class PawnComponent;
    struct PartyMemberDef;

    /** @brief 스폰한 유닛 하나입니다. 쓰러짐을 세고 정리하기까지의 시간을 보관합니다. */
    struct ArenaUnit
    {
        GameObjectHandle    _object{};
        GameObjectHandle    _controller{};                            ///< 적을 조종하는 AI 조종자의 오브젝트(플레이어는 비어 있다. 플레이어 조종자는 다시 스폰한 몸을 다시 조종한다).
        optional<Countdown> _death{};                                 ///< 쓰러졌으면 정리하기까지 남은 시간
        uint32              _unitID{ IDAllocator<uint32>::kInvalid }; ///< 스폰할 때 `_unitIDs` 에서 받는다(판 안에서 늘기만 한다)
        ArenaUnitKind       _kind{ ArenaUnitKind::Grunt };
        hashed_string       _memberID{}; ///< 동료 · 펫이면 편성 일원 id(`PartyComponent`), 나머지는 비었다
    };

    /**
     * @class ArenaGameModeComponent
     * @brief 아레나 한 판을 진행합니다. 플레이가 시작되면 플레이어와 첫 웨이브를 스폰합니다.
     * @details 판의 상태(웨이브, 쓰러뜨린 수)는 상태 칸(`RuntimeState`)이다. 유닛 · 탄 · 짐 · 다시 등장 시계 · 유닛 보기는 손 본문(`serializeGameState`)이 싣는다.
     *          유닛은 파생 오브젝트라 씬 섹션에 없어, 기록마다 몸 · AI 조종자의 컴포넌트 상태 바이트를 실어 복원 뒤 플러시가 같은 짝 열쇠(유닛 번호)로 다시 세우고 입힌다
     *          (사격장 감독의 `spawnRestoredEnemy` 와 같은 길). 키가 웨이브 중간에 걸려도 재생이 기록과 같은 판에서 잇는다.
     *          빙의: 적은 스폰할 때 종류별 AI 프리팹(`_gruntAIPrefab`, `_casterAIPrefab`)을 함께 스폰해 조종하게 하고, 쓰러져 정리할 때 그 조종자도 함께 정리한다(언리얼의
     *          GameMode 가 폰의 AIController 를 스폰하는 것에 해당한다). 플레이어 폰은 자동 빙의(`Player0`)로 플레이어 조종자가 조종하다가, 자동 플레이 스위치가 켜지면
     *          자동 전투 AI(`_autoBattleAIPrefab`)가, 꺼지면 다시 플레이어 조종자가 조종한다. 몸 안에 자동 플레이 분기는 없다.
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Game Mode", Tooltip = "Runs the arena waves, kills, respawns and the runtime spawns" )
    class SW_KIT_API ArenaGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit ArenaGameModeComponent( GameObject& owner );
        ~ArenaGameModeComponent() override;

        // ---- 다른 컴포넌트가 읽는 것(PrePhysics 뒤의 그룹) ----
        /** @brief 이번 프레임의 유닛 스냅샷입니다. 워커에서는 인덱스 대신 `data()` 로 읽습니다. */
        const vector<ArenaUnitSnapshot>& getUnitViews() const { return _listUnitView; }
        /** @brief 유닛 몸 반지름입니다. 탄 맞음과 적끼리 밀기(`ArenaUnitComponent`)가 함께 쓴다. */
        float32 getUnitRadius() const { return _unitRadius; }
        /** @brief 유닛이 적을 찾는 거리입니다. 적 AI 와 자동 전투 AI 가 같은 값을 씁니다. */
        float32 getHostileSearchRadius() const { return _hostileSearchRadius; }
        /** @brief @p object 의 유닛 스냅샷을 반환합니다. 없으면 nullptr 입니다. */
        const ArenaUnitSnapshot* findUnitView( GameObjectHandle object ) const;
        /** @brief @p from 과 적대 관계이고 살아 있는 가장 가까운 유닛의 스냅샷을 반환합니다. @p maxRange 밖이면 nullptr 입니다. */
        const ArenaUnitSnapshot* findNearestHostileView( GameObjectHandle from, float32 maxRange ) const;
        /**
         * @brief @p object 유닛의 현재 위치(메시의 월드 위치 — 월드 원점 기준 로컬, 스냅샷의 절대 자리와 섞지 않는다)를 반환합니다. 스냅샷에 없으면 false 를 반환합니다.
         * @details 틱 밖(조종자의 판단, 게임 스레드)에서 부른다. 스냅샷의 위치는 지난 PrePhysics 의 틱 전 위치라 한 프레임 늦다.
         */
        [[nodiscard]] bool tryGetUnitPosition( GameObjectHandle object, float3& outPosition ) const;
        /** @brief @p from 과 적대 관계이고 살아 있는 가장 가까운 유닛의 현재 위치를 반환합니다. 없으면 false 입니다(틱 밖에서 부릅니다). */
        [[nodiscard]] bool tryGetNearestHostilePosition( GameObjectHandle from, float3& outPosition ) const;
        /**
         * @brief @p from 과 적대 관계이고 살아 있는 가장 가까운 유닛 오브젝트입니다(어빌리티가 대상을 찾을 때 씁니다). 없으면 무효 핸들입니다.
         * @details 컴포넌트가 아니라 핸들이다 — 어빌리티는 유닛 틱(병렬) 안에서 돌고, 대상은 같은 그룹에서 틱하는 남이다. 이펙트는 핸들로 건다.
         */
        GameObjectHandle findNearestHostile( const AbilitySystemComponent& from, float32 maxRange ) const;
        /**
         * @brief @p from 이 @p facing 방향으로 탄 @p projectileID(`ProjectileCatalog`)를 쏩니다. 맞은 적대 유닛에 @p damageEffect(있으면 @p extraEffect 도)을 적용합니다.
         * @details 어느 스레드에서 불러도 된다. 투사체는 틱이 끝난 뒤(게임 스레드) 시뮬레이션에 넣고, 모습은 뷰(`ArenaViewComponent`)가 세운다. 스펙은 쏜 순간 만든 것이라 쏜 쪽이 그 사이 쓰러져도 남는다.
         *          탄이 없으면 그때 오류를 남기고 쏘지 않는다(어빌리티가 피해를 읽을 때 이미 봤다).
         */
        void launchProjectile( const AbilitySystemComponent& from, const float3& facing, const hashed_string& projectileID, const AbilityEffectSpec& damageEffect,
                               const AbilityEffectSpec& extraEffect ) const;
        /**
         * @brief 날고 있는 탄 @p projectileID 입니다. 끝났으면 nullptr 입니다. 투사체의 모습(`ArenaProjectileComponent`)이 `DuringPhysics` 에서 읽습니다.
         * @details 탄은 id 순으로 쌓이고 앞에서 빠질 때만 번호가 줄어, @p inoutIndexHint(지난번 찾은 번호)에서 앞쪽으로 찾는다. 틱마다 탄 수만큼 훑지 않는다.
         *          목록이 되감기로 바뀌어 못 찾으면 나머지를 훑고 찾은 번호를 힌트에 쓴다.
         */
        const ProjectileState* findProjectile( uint32 projectileID, uint32& inoutIndexHint ) const;
        /** @brief 날고 있는 탄 전부입니다. 탄 id 는 판 안에서 늘기만 한다 — 뷰(`ArenaViewComponent`)가 처음 보는 탄에 모습을 세웁니다(틱 밖). */
        const vector<ProjectileState>& getProjectiles() const { return _projectiles.getProjectiles(); }
        /** @brief 스폰한 유닛 전부입니다(쓰러져 정리를 기다리는 것 포함). 이번 프레임에 스폰한 것도 있다 — 뷰가 처음 보는 유닛에 색을 입힙니다(틱 밖). */
        const vector<ArenaUnit>& getUnits() const { return _listUnit; }
        [[nodiscard]] bool       tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
        {
            outFocusObject   = _playerObject;
            outFocusPosition = _playerFocus;
            return true;
        }
        float32 getArenaHalfSize() const { return _arenaHalfSize; }
        /** @brief 이번 스냅샷의 플레이어 몸입니다(없으면 빈 핸들). 동료 · 펫의 주인이다. */
        GameObjectHandle getPlayerObject() const { return _playerObject; }
        /** @brief 쓰러진 뒤 정리하기까지의 시간입니다. 그동안 모습이 납작해집니다(`ArenaSquashOnDeathComponent`). */
        Duration getDeathLifeSpan() const { return _deathLifeSpan; }
        /** @brief 플레이어 폰을 쥔 조종자의 종류입니다(`ControlSystem::findControllerKind`). 폰이 없으면 값이 없다. */
        FUNCTION( Watch = "Arena.PlayerControllerKind", Tooltip = "PawnControllerKind name of who holds the player (AI is the auto battle AI)" )
        optional<PawnControllerKind> findPlayerControllerKind() const;
        /** @brief 플레이어 몸의 월드 X · Z 입니다(`tryGetUnitPosition`). 몸이 없으면 값이 없다. */
        FUNCTION( Watch = "Arena.PlayerX", Tooltip = "World X of the arena player" )
        optional<float32> findPlayerX() const;
        FUNCTION( Watch = "Arena.PlayerZ", Tooltip = "World Z of the arena player" )
        optional<float32> findPlayerZ() const;

        /**
         * @brief 유닛 오브젝트의 컴포넌트 @p unitPart(어빌리티 시스템 · 폰)가 따르는 디렉터를 반환합니다. 같은 오브젝트의 `ArenaUnitComponent` 가 가진 핸들로 씬에서 찾으며, 없으면 nullptr 입니다.
         * @details 어빌리티와 조종자가 디렉터를 찾는 경로다. 게임 모듈의 정적 서비스 포인터에 기대지 않으므로 핫 리로드가 디렉터를 다시 만들어도 이어진다.
         */
        static const ArenaGameModeComponent* findForUnit( const Component& unitPart );
        void                                 logStatus() const override;

        /**
         * @brief 적 몸 @p abilities 에 어빌리티 세트 @p setID 를 주되 체력 · 공격력 · 이동 속도는 몬스터 표 @p pMonsters 의 @p monster 행이 정합니다(`MonsterStatsDef::applyTo`).
         * @details 표가 없거나 행이 없거나 세트가 줄 수 없으면 이유를 남기고 false 입니다. 적 수치의 정본은 몬스터 표 하나이고 세트(`*.abilities.xml`)는 어빌리티 · 마나 · 방어만 적는다.
         */
        [[nodiscard]] static bool giveEnemySet( AbilitySystemComponent& abilities, const hashed_string& setID, const MonsterCatalog* pMonsters, const CatalogKey<MonsterDef>& monster );

    protected:
        /** @brief 어빌리티 카탈로그가 로드돼 있으면 판을 엽니다(웨이브 0이며, 첫 틱이 플레이어와 웨이브 1 을 스폰합니다). */
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        void               onViewsDespawned() override;
        /** @brief "game" 채널의 피해 알림을 구독합니다(연계 공격). */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 스폰할 유닛이 쌓였거나 플레이어 폰을 쥔 조종자가 자동 플레이 스위치와 어긋났으면 true 입니다. */
        bool hasPendingSpawn() const override;
        /** @brief 판의 진행(유닛 · 탄 · 짐 · 보기)을 씁니다 · 읽습니다. 읽은 유닛은 다음 플러시가 같은 유닛 번호로 다시 세웁니다. */
        void serializeGameState( StateIO& io ) override;

    public:
        /** @brief 스폰할 유닛 하나입니다. 틱이 끝난 뒤 프리팹으로 스폰합니다. 상태 칸(`_listPendingUnit`)의 원소라 리플렉션 생성 코드가 보도록 공개한다. */
        REFLECT()
        struct SpawnRequest
        {
            REFLECT_BODY();
            PROPERTY()
            float3 _position{};
            PROPERTY()
            int32 _level{ 1 };
            PROPERTY()
            uint32 _unitID{ IDAllocator<uint32>::kInvalid }; ///< 복원한 유닛의 번호(짝 열쇠). 없으면 스폰할 때 새로 받는다
            PROPERTY()
            ArenaUnitKind _kind{ ArenaUnitKind::Grunt }; ///< 표식 `Count` 는 손 본문이 거절한다
            PROPERTY()
            hashed_string _memberID{}; ///< 동료 · 펫의 편성 일원 id
        };

    private:
        /**
         * @brief 상태에서 읽은 유닛 하나입니다. 다음 플러시가 같은 번호로 다시 세웁니다. 핸들은 월드마다 달라 싣지 않는다.
         * @details 몸 · 조종자의 컴포넌트 상태는 베이스(`GameModeComponent`)가 짝 열쇠(유닛 번호)로 싣고 세울 때 입힌다. 이 기록은 어느 유닛을 어디 세웠는지만 든다.
         */
        struct RestoredUnit
        {
            optional<Countdown>         _death{};
            optional<ArenaUnitSnapshot> _view{};     ///< 저장할 때의 유닛 보기(핸들 빼고). 다음 틱의 탄 · 밀기 · AI 가 읽는다
            float3                      _position{}; ///< 몸의 절대 자리
            uint32                      _unitID{ IDAllocator<uint32>::kInvalid };
            ArenaUnitKind               _kind{ ArenaUnitKind::Grunt };
            hashed_string               _memberID{};
        };

        /** @brief 쏠 투사체 하나입니다. 틱이 끝난 뒤(`launchProjectile` 이 미룬 일) 시뮬레이션에 넣습니다. */
        struct ProjectileRequest
        {
            AbilityEffectSpec _damageEffect{};
            AbilityEffectSpec _extraEffect{};
            hashed_string     _projectileID{};
            float3            _origin{}; ///< 쏜 유닛의 발 위치(탄은 몸 밖에서 나간다)
            float3            _direction{};
            int32             _team{ kNoTeam }; ///< 쏜 유닛의 팀(`ArenaUnitSnapshot::_team`)
            uint32            _shooterUnitID{ IDAllocator<uint32>::kInvalid };
        };

        /** @brief 날고 있는 탄 하나가 실은 이펙트 스펙입니다. 탄 id(`ProjectileState::_id`)로 찾고, 탄이 끝나면 지웁니다. */
        struct ProjectilePayload
        {
            AbilityEffectSpec _damageEffect{};
            AbilityEffectSpec _extraEffect{};
            uint32            _projectileID{ 0 };
            uint32            _shooterUnitID{ IDAllocator<uint32>::kInvalid }; ///< 쏜 유닛 번호. 복원하면 스펙의 건 쪽 핸들을 이 번호의 다시 세운 몸으로 잇는다
        };

    private:
        void               requestWave( bool bAdvance );
        void               requestUnit( ArenaUnitKind kind, const float3& position, int32 level );
        [[nodiscard]] bool spawnUnit( GameObjectManager& manager, const SpawnRequest& request );
        /** @brief 읽은 유닛 @p restored 를 같은 번호로 다시 세우고 보기를 잇습니다(플러시, 기록 차례). 저장할 때 몸이 없었으면 세우지 않고, 세우지 못하면 오류를 남기고 건너뜁니다. */
        void spawnRestoredUnit( GameObjectManager& manager, const RestoredUnit& restored );
        /** @brief @p pawn(유닛 번호 @p unitID)을 조종할 AI 조종자를 종류 · 일원의 프리팹으로 스폰해 조종하게 합니다. 일원이면 편성에 잇습니다. 반환값은 조종자의 오브젝트입니다(없으면 빈 핸들). */
        GameObjectHandle spawnUnitController( GameObjectManager& manager, ArenaUnitKind kind, const hashed_string& memberID, uint32 unitID, PawnComponent& pawn );
        /** @brief 종류(동료 · 펫은 일원 @p memberID 의 정의)의 몸 프리팹 경로입니다. */
        const string& findUnitPrefabPath( ArenaUnitKind kind, const hashed_string& memberID ) const;
        /** @brief AI 조종자 프리팹 경로입니다. 플레이어는 이 길을 쓰지 않는다(자동 전투 AI 는 따로 든다). */
        const string&         findAIPrefabPath( ArenaUnitKind kind, const hashed_string& memberID ) const;
        const PartyComponent* findParty() const;
        const PartyMemberDef* findMemberDef( const hashed_string& memberID ) const;
        /** @brief 편성에 든 일원 @p memberID 가 지금 나와 있어야 하는지 여부입니다. */
        bool isMemberOut( const hashed_string& memberID ) const;
        /** @brief 편성에 들었는데 몸이 없는 일원의 스폰을 요청합니다(틱). 빠진 일원의 몸은 `updateUnits` 가 걷습니다. */
        void requestPartyUnits();
        /** @brief 유닛 하나를 걷습니다 — 적은 몸 · AI 조종자를 풀에 돌려주고(`_enemyPool` · `_enemyAIPool`, 0 이면 지운다), 플레이어 몸은 지웁니다. 핸들을 비웁니다. */
        void retireUnit( GameObjectManager& manager, ArenaUnit& inoutUnit );
        /** @brief 현재 스냅샷의 플레이어 폰을 반환합니다. 없으면 nullptr 입니다. */
        const PawnComponent* findPlayerPawn() const;
        /** @brief 자동 전투 AI 가 플레이어 폰을 쥐어야 하면 true 입니다(자동 플레이 스위치나 플레이어의 자동 사냥). */
        bool isAIDriving() const;
        /** @brief 쏜 탄을 시뮬레이션에 넣고 실은 스펙(`ProjectilePayload`)을 둡니다(틱 밖). 모습은 뷰가 세웁니다. */
        void spawnProjectile( const ProjectileRequest& request );
        void updateUnits( float32 deltaTime );
        void updateUnitViews();
        void updatePlayerRespawn( float32 deltaTime );
        /** @brief 파티(플레이어 · 동료)가 적을 친 것을 연계 판정에 넣습니다. */
        void handleDamageApplied( const DamageAppliedEvent& event );
        /** @brief 연계가 선 대상에 `_linkEffect` 를 겁니다(디렉터만 도는 그룹). */
        void applyLinkStrikes( float32 deltaTime );
        /** @brief 적이 쓰러질 때 나와 있는 동료의 몸에 경험치를 줍니다(디렉터만 도는 그룹). */
        void grantCompanionExperience( GameObjectManager& manager );
        /** @brief 이번 스냅샷으로 투사체를 한 걸음 돌리고, 맞은 유닛에 실은 스펙을 틱 뒤로 미뤄 겁니다. 끝난 탄의 짐을 지웁니다. */
        void stepProjectiles( float32 deltaTime );
        /** @brief 탄 @p projectileID 의 짐을 지웁니다. */
        void removePayload( uint32 projectileID );
        bool hasPendingUnit( ArenaUnitKind kind ) const;

    private:
        PROPERTY( Required, Category = "Abilities", DisplayName = "Ability Sets", Tooltip = "Ability set id in *.abilities.xml granted to each unit kind (every key must be written)" )
        EnumArray<ArenaUnitKind, CatalogKey<AbilitySetDef>> _arrAbilitySet{};
        PROPERTY( Required, Category = "Abilities", DisplayName = "Grunt Monster", Tooltip = "Row of the monster table (*.monsters.xml) that gives the grunt its health, attack power and move speed" )
        CatalogKey<MonsterDef> _gruntMonster{};
        PROPERTY( Required, Category = "Abilities", DisplayName = "Caster Monster", Tooltip = "Row of the monster table (*.monsters.xml) that gives the caster its health, attack power and move speed" )
        CatalogKey<MonsterDef>        _casterMonster{};
        BoundAssetRef<MonsterCatalog> _monsters{}; ///< 게임 기능이 건 몬스터 표(다시 읽히면 따라간다)
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _playerPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _gruntPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _casterPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Grunt AI Prefab", Tooltip = "AI controller spawned to possess each grunt" )
        AssetRef<PrefabAsset> _gruntAIPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Caster AI Prefab", Tooltip = "AI controller spawned to possess each caster" )
        AssetRef<PrefabAsset> _casterAIPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Auto Battle AI Prefab", Tooltip = "AI controller that possesses the player while auto play is on" )
        AssetRef<PrefabAsset> _autoBattleAIPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Enemy Pool", Tooltip = "Pool of the grunt and caster bodies, reused across waves (0 spawns every time)" )
        PrefabPoolPolicy _enemyPool{};
        PROPERTY( Category = "Prefabs", DisplayName = "Enemy AI Pool", Tooltip = "Pool of the grunt and caster AI controllers (0 spawns every time)" )
        PrefabPoolPolicy _enemyAIPool{};
        PROPERTY( Category = "Arena", DisplayName = "Arena Half Size", Tooltip = "Units are kept inside this square", Min = 1.0, Units = m )
        float32 _arenaHalfSize{ 14.0f };
        PROPERTY( Category = "Arena", DisplayName = "Wave Radius", Tooltip = "Radius of the circle the enemies spawn on", Min = 0.0, Units = m )
        float32 _waveRadius{ 11.0f };
        PROPERTY( Category = "Arena", DisplayName = "Base Grunt Count", Tooltip = "Grunts in a wave on top of the wave number (wave N has this + N grunts)" )
        uint32 _baseGruntCount{ 2u };
        PROPERTY( Category = "Arena", DisplayName = "Waves Per Caster", Tooltip = "One caster joins every this many waves", Min = 1 )
        uint32 _wavesPerCaster{ 2u };
        PROPERTY( Category = "Arena", DisplayName = "Waves Per Level", Tooltip = "Enemy level rises by one every this many waves", Min = 1 )
        uint32 _wavesPerLevel{ 2u };
        PROPERTY( Category = "Arena", DisplayName = "Stat Scale Per Level", Tooltip = "Enemy max health and attack power grow by this much of their base per level above 1", Min = 0.0 )
        float32 _statScalePerLevel{ 0.15f };
        PROPERTY( Category = "Arena", DisplayName = "Hostile Search Radius", Tooltip = "Units look for a hostile within this distance; required (the round does not open at 0)", Min = 0.0, Units = m )
        float32 _hostileSearchRadius{ 0.0f };
        PROPERTY( Category = "Arena", DisplayName = "Death Linger", Tooltip = "Seconds a fallen unit stays (squashing) before it is removed", Min = 0.01, Units = s )
        Duration _deathLifeSpan{ Duration::fromSeconds( 0.8 ) };
        PROPERTY( Category = "Arena", DisplayName = "Player Respawn Delay", Tooltip = "Seconds before a fallen player stands up again", Min = 0.0, Units = s )
        Duration _playerRespawnDelay{ Duration::fromSeconds( 2.5 ) };
        PROPERTY( Category = "Debug", DisplayName = "Status Log Interval", Tooltip = "Seconds between status log lines", Min = 0.1, Units = s )
        Duration _statusLogInterval{ Duration::fromSeconds( 5.0 ) };
        PROPERTY( Category = "Combat", DisplayName = "Unit Radius", Tooltip = "Body radius of a unit: projectiles start outside it and hit within it plus their own radius", Min = 0.0, Units = m )
        float32 _unitRadius{ 0.5f };
        PROPERTY( Category = "Party", DisplayName = "Companion Kill Experience", Tooltip = "Experience each companion that is out gets when an enemy falls", Min = 0 )
        int32 _companionKillExperience{ 0 };
        PROPERTY( Category = "Party", DisplayName = "Link Window", Tooltip = "Another party member hitting the same enemy within this time completes a link attack", Min = 0.0, Units = s )
        Duration _linkWindow{ Duration::fromSeconds( 1.5 ) };
        PROPERTY( Category = "Party", DisplayName = "Link Effect", Tooltip = "Effect put on the enemy when a link attack completes; empty turns link attacks off" )
        CatalogKey<AbilityEffectDef> _linkEffect{};
        PROPERTY( RuntimeState, Watch = "Arena.LinkCount", Tooltip = "Link attacks completed this game" )
        uint32 _linkCount{ 0 };
        PROPERTY( Required, Category = "Sound", DisplayName = "Wave Sound" )
        hashed_string _waveSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Player Fell Sound" )
        hashed_string _playerFellSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Enemy Fell Sound" )
        hashed_string _enemyFellSound;

        PROPERTY( CustomState )
        vector<ArenaUnit> _listUnit; ///< 파생 오브젝트라 손 본문이 몸 · 보기에서 기록(`RestoredUnit`)을 만들어 싣는다
        PROPERTY( CustomState )
        vector<ArenaUnitSnapshot> _listUnitView; ///< 규칙이 틱 뒤에 적고 다음 틱의 탄 · 밀기 · AI 가 읽는다. 유닛 기록에 실린다
        PROPERTY( CustomState )
        vector<ProjectilePayload> _listProjectilePayload; ///< 이펙트 정의 포인터 ↔ id 라 손 본문이 싣는다
        PROPERTY( Transient )
        vector<RestoredUnit> _listRestoredUnit; ///< 읽은 유닛 — 다음 플러시가 다시 세운다(`_bStateRestored`)
        PROPERTY( Transient )
        GameObjectHandle _playerObject; ///< 이번 프레임 스냅샷의 플레이어. 복원하면 다시 세운 플레이어 몸이다
        PROPERTY( Transient )
        AutoPlayPossession _autoPlay; ///< 자동 전투 AI 조종자(켜 있는 동안 산다)와 플레이어 폰의 빙의
        PROPERTY( RuntimeState )
        optional<Countdown> _playerRespawn{}; ///< 플레이어가 없으면 다시 등장하기까지 남은 시간
        PROPERTY( RuntimeState, Watch = "Arena.Wave", Tooltip = "Wave the arena is on (1 = the first wave)" )
        uint32 _wave{ 0 };
        PROPERTY( RuntimeState, Watch = "Arena.KillCount", Tooltip = "Enemies felled this game" )
        uint32 _killCount{ 0 };
        PROPERTY( RuntimeState )
        ProjectileSimulation _projectiles{};
        PROPERTY( RuntimeState )
        vector<SpawnRequest> _listPendingUnit{};
        PROPERTY( RuntimeState )
        float3 _playerFocus{ 0.0f, 0.0f, 0.0f };
        PROPERTY( RuntimeState, Watch = "Arena.PlayerShotCount", Tooltip = "Projectiles the player team fired this game" )
        uint32 _playerShotCount{ 0 };
        PROPERTY( RuntimeState )
        IDAllocator<uint32> _unitIDs{}; ///< 유닛 번호. 정리해도 되돌리지 않는다(정리 전에 쏜 탄이 새 유닛을 이미 맞힌 것으로 보지 않게)
        /** @brief 연계가 선 대상 · 마지막에 친 일원입니다. */
        struct PendingLinkAttack
        {
            uint32 _targetUnitID{ IDAllocator<uint32>::kInvalid };
            uint32 _attackerUnitID{ IDAllocator<uint32>::kInvalid };
        };
        PROPERTY( CustomState )
        LinkAttackTracker _linkTracker;
        PROPERTY( CustomState )
        vector<PendingLinkAttack> _listPendingLinkAttack; ///< 피해 알림에서 쌓고 다음 디렉터 틱이 건다
        Subscription              _damageSubscription;
        PROPERTY( RuntimeState )
        uint8 _bUnitsRequested : 1; ///< 플레이어와 웨이브를 스폰하라고 요청했다(새 판 · 복원 실패 뒤 정리하면 다음 틱이 다시 요청한다).
        PROPERTY( Transient )
        uint8 _bStateRestored : 1; ///< 상태를 읽었다 — 정리는 읽은 판을 지우지 않고 다음 플러시가 `_listRestoredUnit` 을 다시 세운다
        PROPERTY( Transient )
        uint8                  _bApplyingLink : 1; ///< 연계 효과를 거는 중이다
        [[maybe_unused]] uint8 _reserved      : 5;

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<ArenaGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
