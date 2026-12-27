/**
 * @file ShooterGameModeComponent.h
 * @brief 사격장 의 규칙을 돌리는 컴포넌트입니다. 페이싱 감독이 정한 스켈레톤 스폰, 쓰러뜨린 수, 막는 상자, 효과 풀(탄착, 총구 섬광, 탄도선), 로그를 맡습니다.
 * @details 언리얼의 GameMode/GameState 에 해당합니다. 씬에 하나만 둡니다. 무기 규칙(연사, 탄창, 재장전, 퍼짐, 반동)은 기반 코드(`Game/Framework/Runtime/Character/Combat`)가,
 *          이동, 사격, 체력은 플레이어 컴포넌트(`ShooterPlayerComponent`)가, 적 하나의 움직임은 `ShooterEnemyComponent` 가 맡는다.
 *
 *          틱 규칙은 다음과 같다. 디렉터는 `TickGroup::PrePhysics` 에서 쓰러진 적을 세고, 시체를 정리하고, 이번 프레임의 적 위치와 플레이어 위치를 기록한다.
 *          플레이어와 적(`DuringPhysics`)은 그 기록을 읽기만 한다(목록은 `data()` 로 읽는다). 스폰, 효과음, 효과는 틱 안에서 할 수 없으므로 쌓아 두었다가
 *          `executeOrDeferPostTick` 한 번으로 틱이 끝난 뒤에 처리한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"
#include "Game/Framework/Runtime/Character/Control/AutoPlayPossession.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterAppearanceDef;

    /**
     * @struct ShooterArenaMath
     * @brief 아레나의 충돌 계산입니다. 씬 없이 쓸 수 있습니다(플레이어, 적, 스폰 위치).
     */
    struct ShooterArenaMath
    {
        /** @brief 원(XZ)을 상자 밖으로 밀어냅니다. 상자 위(높이 이상)는 막지 않습니다. 뛰어 오른 경우입니다. */
        static float3 resolveCircle( const vector<ShooterArenaBox>& listBox, const float3& position, float32 radius );
    };

    class Archive;
    class GameObjectManager;
    class MaterialInstance;
    class ExplosiveBarrelComponent;
    class MeshComponent;
    class ShooterPlayerComponent;
    struct LockOnCandidate;

    /** @brief 이번 프레임의 살아 있는 적 하나입니다. 디렉터가 `PrePhysics` 에서 기록하고 다른 그룹이 읽습니다. 히트박스는 발에서 `_height` 까지의 캡슐입니다. */
    struct ShooterEnemyView
    {
        GameObjectHandle  _object{};
        AbsolutePosition  _position{}; ///< 발 위치(절대)
        float32           _radius{ 0.45f };
        float32           _height{ 2.0f };
        float32           _chestHeight{ 1.1f }; ///< 발에서 겨눌 몸통까지(m, `ShooterEnemyComponent::getChestHeight`)
        uint32            _netObjectID{ 0 };    ///< 복제 객체 번호(서버가 스폰마다 매긴다 — 씬 오브젝트 id 는 월드마다 다르다)
        uint32            _appearanceSeed{ 0 }; ///< 외형 씨앗 — 복제 모습이 같은 얼굴이 되게 함께 보낸다
        float32           _yaw{ 0.0f };
        ShooterEnemyPhase _phase{ ShooterEnemyPhase::Rising };
        uint8             _kindIndex{ 0 };     ///< 적 종류(`_listEnemyKind` 의 자리, `kEliteKindIndex` 는 정예)
        uint8             _teleportCount{ 0 }; ///< 순간 이동 번호(서버가 복제할 때 채운다)

        /** @brief 겨눌 몸통의 점입니다(절대). 자동 플레이 · 조준 보조 · 조준 치트가 같은 점을 겨눈다. */
        float3 computeAimPoint() const { return _position._value + float3{ 0.0f, _chestHeight, 0.0f }; }
    };

    /** @brief 이번 프레임에 판을 두는 플레이어 하나입니다. 디렉터가 `PrePhysics` 에서 기록하고 적이 읽습니다. */
    struct ShooterPlayerView
    {
        GameObjectHandle _object{};
        AbsolutePosition _feet{};
        uint8            _bAlive{ SW_TRUE };
    };

    /**
     * @brief 적 한 종류입니다 — 생물마다 스켈레톤 · 애니메이션 그래프 · 물리(맞음 상자) · 알림 표가 달라 프리팹이 종류의 정본이고, 외형 프리셋이 그 몸의 모습이다.
     * @details 언리얼 스폰 표의 행이 클래스(Blueprint)를 가리키는 것과 같다 — 프리팹 하나에 프리셋만 바꾸던 예전 모양은 사람형 해골 한 종류만 받았다.
     */
    REFLECT()
    struct ShooterEnemyKind
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Enemy prefab (skeletal mesh, animator, appearance, ragdoll hitboxes, ShooterEnemyComponent)" )
        AssetRef<PrefabAsset> _prefab;
        PROPERTY( Required, Tooltip = "Appearance preset of the body (*.characterpresets.xml)" )
        CatalogKey<CharacterAppearanceDef> _preset{};
        PROPERTY( Tooltip = "Entry id of the spawn table this kind stands for (several kinds may share one; the elite kind is called by the director's effect and names none)" )
        hashed_string _spawnEntryID{};
        PROPERTY( Tooltip = "Pool of this kind's prefab (kinds sharing a prefab share its pool; 0 spawns every time)" )
        PrefabPoolPolicy _pool{};
    };

    /**
     * @brief 웨이브(감독 순환 + 1)마다 적 한 기가 세지는 규칙입니다. 체력 = (`_baseHealth` + `_healthPerWave` × 웨이브) × max(`_minHealthScale`, 감독 배율),
     *        속도 = min(`_maxSpeed`, `_baseSpeed` + `_speedPerWave` × 웨이브). 감독이 정하는 것은 언제 몇 기를 낼지이고, 세기는 이 규칙 데이터다(감사 K-4 — 예전에는 코드 리터럴).
     * @details 모든 칸이 필수이고 0 보다 커야 한다 — 씬에 적지 않으면 0 이라 범위 검사가 감독을 열지 않는다(폴백 없음).
     */
    REFLECT()
    struct ShooterEnemyWaveRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.001, Tooltip = "Enemy health on wave 0" )
        float32 _baseHealth{};
        PROPERTY( Required, Min = 0.0, Tooltip = "Health added each wave" )
        float32 _healthPerWave{};
        PROPERTY( Required, Min = 0.001, Max = 1.0, Tooltip = "Smallest director health scale an enemy keeps" )
        float32 _minHealthScale{};
        PROPERTY( Required, Min = 0.001, Tooltip = "Enemy speed on wave 0" )
        float32 _baseSpeed{};
        PROPERTY( Required, Min = 0.0, Tooltip = "Speed added each wave" )
        float32 _speedPerWave{};
        PROPERTY( Required, Min = 0.001, Tooltip = "Speed cap" )
        float32 _maxSpeed{};
    };

    /** @brief 네트 클라이언트가 스냅샷에서 받아 보간한 적 하나입니다(`ShooterNetPawnComponent::collectReplicatedEnemies`). */
    struct ShooterReplicatedEnemy
    {
        AbsolutePosition  _position{};
        float3            _velocity{};
        float32           _yaw{ 0.0f };
        float32           _health{ 0.0f };
        float32           _maxHealth{ 1.0f };
        uint32            _netObjectID{ 0 };
        uint32            _appearanceSeed{ 0 };
        ShooterEnemyPhase _phase{ ShooterEnemyPhase::Rising };
        uint8             _kindIndex{ 0 };
    };

    /**
     * @class ShooterGameModeComponent
     * @brief 아레나 한 판을 진행합니다. 플레이가 시작되면 막는 상자를 모으고 페이싱 감독(`AIDirector`, 데이터 `_pacingProfile` 과 `_spawnTable`)을 시작합니다.
     * @details 감독은 쌓기, 절정, 쉼 단계를 돌며 적 스폰(예산), 무리(절정 진입), 탄 채우기(쉼 진입), 수리(예산)를 정한다. 이 컴포넌트는 그 사건을 스켈레톤,
     *          탄, 체력으로 바꾼다. 적은 종류(`ShooterEnemyKind` — 프리팹 + 외형 프리셋)이고, 보통 적은 `_listEnemyKind` 를 차례로 쓰고 정예는 `_eliteEnemyKind` 이며 모습은 외형 프리셋과
     *          스폰 순번 시드로 정한다. 긴장도 신호는 받은 피해(`reportPlayerDamage`), 쓰러뜨린 적, 가까운 적 수, 탄 부족이다. 웨이브 번호는
     *          감독의 순환 수에 1 을 더한 값이다. 스폰한 적과 효과는 핸들로 보관하고, 상태를 복원하면 정리한다(`despawnViews`). 적은 상태에 실은 기록대로 같은 복제 번호로 다시 세우고 시뮬레이션 상태를 입힌다.
     *          적의 AI 조종자는 적 폰의 자동 빙의가 만들고 폰과 함께 지워진다.
     *
     *          자동 플레이는 AI 조종자의 빙의로 구현한다. 자동 플레이 스위치(`gv_hubAutoPlay`, 씬의 `_bAutoPlay`, 에디터 툴바)가 바뀌면 틱이 끝난 뒤 플러시에서 플레이어 폰을
     *          `ShooterAutoAimControllerComponent`(스폰한 오브젝트) 또는 플레이어 0 의 조종자(`ControlSystem::getOrCreatePlayerController`)에게 넘긴다.
     *          플레이어 몸에는 자동 플레이 분기가 없다.
     *
     *          네트 클라이언트의 월드(넷 링크 역할이 Client)는 판을 돌리지 않는다 — 페이싱 감독 · 적 규칙은 서버 몫이고, 스냅샷의 적을 복제 모습으로 세워(`ShooterEnemyComponent::launchReplica`)
     *          적 목록(`getEnemyViews`)을 그 자리로 채운다. 그래서 자동 플레이 AI · 사격 예측 · 근접 예측이 혼자 하는 게임과 같은 목록을 본다. 역할은 프로세스 구성(한 프로세스 재생 · 전용 서버 + 앱)을 가리지 않고 링크가 정한다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Game Mode", Tooltip = "Runs the skeleton waves, kills, blockers, the effect pools and the runtime spawns" )
    class ShooterGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterGameModeComponent );

        static constexpr uint32 kMaxFloor         = 8;   ///< 씬에 둘 수 있는 움직이는 바닥 수(`ShooterPawnNetState::_floorNumber` 의 Max)
        static constexpr uint8  kEliteKindIndex   = 255; ///< `ShooterEnemyView::_kindIndex` 의 정예 표시
        static constexpr uint8  kInvaderKindIndex = 254; ///< `ShooterEnemyView::_kindIndex` 의 난입 저격수 표시
        static constexpr uint8  kBossKindIndex    = 253; ///< `ShooterEnemyView::_kindIndex` 의 보스 표시

        /**
         * @brief 감독 프로필의 항목이 고르는 일(`effect`)이 모두 이 게임이 아는 낱말인지 봅니다(조우: 빈 글 · Elite, 보상: Ammo · Repair).
         * @details 모르는 낱말마다 `ShooterGameMode.PacingProfileUnknownEffect` 를 남긴다. `startPacing` 이 거짓이면 감독을 세우지 않는다.
         */
        [[nodiscard]] static bool hasKnownEffects( const AIDirectorProfile& profile, string_view profileName );
        /**
         * @brief 스폰 표의 항목 id 와 적 종류의 `_spawnEntryID` 가 서로 빠짐없이 맞는지 봅니다 — 표의 항목마다 종류가 하나는 있고, 종류는 모두 표에 있는 항목을 적는다.
         * @details 어긋난 것마다 `ShooterGameMode.SpawnEntryUnknown` 을 남긴다. `startPacing` 이 거짓이면 감독을 세우지 않는다. 어느 종류가 나오는지는 자리 순서(목록 차례)다.
         */
        [[nodiscard]] static bool matchesSpawnTable( const SpawnTable& table, const vector<ShooterEnemyKind>& listKind, string_view tableName );

        explicit ShooterGameModeComponent( GameObject& owner );
        ~ShooterGameModeComponent() override;

        /** @brief 플레이어가 쓰러졌습니다. 적을 정리하고 감독을 처음부터 다시 돌립니다(틱이 끝난 뒤 게임 스레드에서 부릅니다). */
        void restartRound();
        /**
         * @brief 매치형 미니게임의 판이면 처치 수 @p killCount 로 판을 끝내고 돌아가기를 맡깁니다(틱이 끝난 뒤 게임 스레드에서 부릅니다).
         * @return 매치를 끝냈으면(또는 이미 끝냈으면) true 입니다. 매치가 아니거나 매치 서버의 판이면 false 이고 부르는 쪽이 판을 다시 시작합니다.
         */
        [[nodiscard]] bool requestMatchEnd( uint32 killCount );
        /** @brief 플레이어가 맞았습니다. 감독의 긴장도 신호로 넣습니다(틱이 끝난 뒤 게임 스레드에서 부릅니다). */
        void reportPlayerDamage( float32 amount );
        /** @brief 탄착과 총구 섬광 구 하나를 풀에서 꺼내 보입니다(게임 스레드). @p linearColor 는 선형 HDR 색이라 1 을 넘으면 빛난다. */
        void spawnEffect( const float3& position, float32 size, const float4& linearColor, Duration lifetimeSeconds );
        /** @brief 탄도선 하나(@p from 에서 @p to 까지, 굵기 @p width 의 길쭉한 상자)를 풀에서 꺼내 보입니다(게임 스레드). 에디터 없이도 보입니다. 색은 `spawnEffect` 처럼 선형 HDR 이다. */
        void spawnTracer( const float3& from, const float3& to, float32 width, const float4& linearColor, Duration lifetimeSeconds );

        /**
         * @brief 난입 저격수(`_invaderKind`)를 @p watcherEye(절대)가 보이는 가장 먼 스폰 자리에 세웁니다(틱 뒤). 감독 예산 밖이고 처치 수에는 듭니다.
         * @return 세운 오브젝트입니다. 종류를 정하지 않았거나 세우지 못하면 빈 핸들입니다.
         */
        [[nodiscard]] GameObjectHandle spawnInvader( GameObjectManager& manager, const AbsolutePosition& watcherEye, float32 health, float32 speed );
        /** @brief 두 점(절대) 사이에 막는 상자가 없으면 true 입니다. */
        [[nodiscard]] bool hasClearLine( const float3& from, const float3& to ) const;
        /** @brief 씬의 막는 상자(`ShooterBlockerComponent`)를 다시 모읍니다. 플레이 시작, 터진 소품(`refreshBoxes`), 상자를 옮긴 쪽(병동의 문 · 이면 세계 벽)이 게임 스레드에서 부릅니다. */
        void collectBoxes();

        // ---- 다른 컴포넌트가 읽는 것(PrePhysics 뒤의 그룹) ----
        const vector<ShooterArenaBox>& getBoxes() const { return _listBox; }
        /** @brief 이번 프레임의 움직이는 바닥입니다(네트가 움직이지 않는 몸 — 적 · 혼자 하는 플레이어). */
        const vector<ShooterFloorStep>& getFloorSteps() const { return _listFloorStep; }
        /** @brief 바닥 시각 @p fromSeconds 에서 @p toSeconds 까지의 걸음을 냅니다. 차례가 곧 바닥 번호다(서버 · 클라이언트가 같다). */
        void computeFloorSteps( float64 fromSeconds, float64 toSeconds, vector<ShooterFloorStep>& outListFloor ) const;
        /** @brief 바닥 @p floorNumber(1 부터)의 그 시각 자세(절대)입니다. 없거나 사라졌으면 false 입니다. */
        [[nodiscard]] bool              tryComputeFloorPose( uint8 floorNumber, float64 seconds, float3& outPosition, float32& outYaw ) const;
        const vector<ShooterEnemyView>& getEnemyViews() const { return _listEnemyView; }
        /**
         * @brief 산 적을 조준 후보로 냅니다(자동 플레이 AI · 조준 보조). 자리는 겨눌 몸통의 점(`ShooterEnemyView::computeAimPoint`), id 는 적 오브젝트 핸들 값입니다.
         * @details 절대 눈 자리 @p eye 에서 막는 상자에 가리면 `_bVisible` 이 꺼집니다. 상자는 정적 강체를 만든 목록이라 물리 질의와 같은 벽이고, 틱(워커)에서도 부를 수 있습니다.
         */
        void collectAimCandidates( const float3& eye, vector<LockOnCandidate>& outListCandidate ) const;
        /** @brief 복제 객체 번호 @p netObjectID 의 적 오브젝트입니다 — 쓰러졌지만 아직 거두지 않은 적도 든다(`getEnemyViews` 는 산 적만). 없으면 빈 핸들입니다. */
        [[nodiscard]] GameObjectHandle findEnemyObject( uint32 netObjectID ) const;
        /** @brief @p from 에서 가장 가까운 산 플레이어입니다(적이 이쪽으로 온다). 산 사람이 없으면 가장 가까운 쓰러진 사람이고, 판을 두는 사람이 없으면 nullptr 입니다. */
        const ShooterPlayerView* findNearestPlayer( const AbsolutePosition& from ) const;
        /** @brief 이번 프레임에 판을 두는 플레이어들입니다(혼자 · 클라이언트는 씬의 플레이어 하나, 서버는 접속한 몸마다 하나). */
        const vector<ShooterPlayerView>& getPlayerViews() const { return _listPlayerView; }
        /** @brief 씬의 플레이어입니다. 네트 세션(`ShooterNetPawnComponent`)도 이 오브젝트에 있다. */
        GameObjectHandle getPlayer() const { return _player; }
        /** @brief 매치가 한 사람의 판을 끝내는 쓰러짐 횟수입니다. 그 전에는 자리에서 다시 태어난다. */
        int32 getMatchDownLimit() const { return _matchDownLimit; }
        /** @brief 다음에 모을 결과(`collectExtraResult`)의 처치 수를 정합니다 — 매치 서버는 사람마다 결과를 낸다. */
        void setResultKillCount( uint32 killCount ) { _resultKillCount = killCount; }
        /** @brief 스폰한 적 수입니다(쓰러져 정리를 기다리는 것 포함 — 진단 · 개발 기록이 읽는다). */
        FUNCTION( Watch = "Shooter.EnemyCount", Tooltip = "Enemies the shooter game mode has standing, corpses waiting to be removed included" )
        uint32 getEnemyCount() const { return static_cast<uint32>( _listEnemy.size() ); }
        /** @brief 스폰한 적 @p index 의 오브젝트입니다(스폰 순서). */
        GameObjectHandle getEnemyObject( uint32 index ) const { return _listEnemy[index]._object; }
        float32          getArenaHalfSize() const { return _arenaHalfSize; }
        /** @brief 콘텐츠 규칙 `difficulty` 값마다 사람이 받는 피해 배율입니다. */
        const vector<float32>& getDifficultyScales() const { return _listDifficultyScale; }
        /** @brief 현재 웨이브입니다. 감독이 쌓기 단계로 돌아온 횟수에 1 을 더한 값입니다. */
        uint32            getWave() const { return static_cast<uint32>( _director.getCycle() + 1 ); }
        const AIDirector& getPacingDirector() const { return _director; }
        uint32            getKillCount() const { return _killCount; }
        /** @brief 효과 풀 둘이 지금까지 새로 만든 인스턴스 수입니다(재사용하면 늘지 않는다 — 감시 값). */
        FUNCTION( Watch = "Shooter.EffectCreatedCount", Tooltip = "Instances the effect pools of the shooter game mode created so far (reuse does not count)" )
        uint64 getEffectCreatedCount() const { return _effectPool.getCreatedCount().get() + _tracerPool.getCreatedCount().get(); } ///< 감시 값만 읽는다(개발 전용 칸의 합, 배포는 0)
        /** @brief 적 종류의 풀들이 지금까지 새로 만든 적 수입니다(쉬던 적을 다시 꺼내면 늘지 않는다). */
        FUNCTION( Watch = "Shooter.EnemyCreatedCount", Tooltip = "Enemies the pools of the enemy kinds created so far (an enemy taken from rest does not count)" )
        uint64 getEnemyCreatedCount() const { return getPooledCreatedCount(); }
        FUNCTION( Watch = "Shooter.EliteCount", Tooltip = "Living elite enemies" )
        uint32 getEliteCount() const;
        /**
         * @brief 적 하나를 감독 예산 밖으로 (@p x, @p z)(절대)에 세웁니다(시나리오). 체력 · 속도는 지금 웨이브의 보통 적과 같다.
         * @param kind 적 종류의 외형 프리셋 이름, 또는 정예를 부르는 `elite`.
         * @return 네트 클라이언트의 월드이거나 모르는 종류면 false 입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "shooter.spawn", Tooltip = "Stand one enemy of the kind (appearance preset name, or elite) at x z" ) bool spawnKindAt( const hashed_string& kind, float32 x, float32 z );
        /** @brief 매치 결과로 낼 처치 수(`kills`)입니다 — 매치를 끝낼 때만 모은다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;
        void logStatus() const override;

    protected:
        /** @brief 막는 상자를 모으고 페이싱 감독을 시작합니다(데이터를 읽지 못하면 적이 오지 않을 뿐 판은 시작합니다). */
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        /** @brief 시간이 멈춘 프레임 · 끝난 판에서도 플레이어 보기 · 바닥 걸음을 잇고 판의 걸음은 베이스에 맡깁니다. */
        void updateGame( GameSeconds frameTime ) override;
        void updateMatch( GameSeconds frameTime ) override;
        void onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        void onViewsDespawned() override;
        /** @brief 스폰 요청이 쌓였거나 자동 플레이 스위치와 플레이어 폰의 조종자가 어긋났으면 true 를 반환합니다. 베이스가 틱 끝에 플러시를 잡습니다. */
        bool hasPendingSpawn() const override;
        /** @brief 판의 진행(처치 수, 페이싱 감독 상태, 적마다의 시뮬레이션 상태)을 씁니다. `ComponentStateCodec::captureObject` 가 부릅니다. 효과는 모습이라 정리합니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        // 디렉터가 세우는 종류마다 짝 열쇠의 위 32 비트를 나눈다(`SpawnedChildKey::make`).
        static constexpr uint32 kAutoPlaySpawnKind = 0; ///< 자동 플레이 조종자(한 번에 하나)
        static constexpr uint32 kEnemySpawnKind    = 1; ///< 적(아래는 복제 엔티티 번호, 늘기만 한다)

        /** @brief 스폰할 적 하나입니다. 틱이 끝난 뒤 프리팹으로 스폰하며, 위치는 그때 스폰 위치 순번(`_slot`)으로 정합니다. */
        struct EnemyRequest
        {
            float32 _health{ 30.0f };
            float32 _speed{ 3.0f };
            uint32  _slot{ 0 };
            uint32  _spawnID{ 0 };   ///< 감독의 스폰 예산으로 스폰한 적의 ID(0은 무리 · 정예 · 보스이며 예산 밖이다).
            uint8   _kindIndex{ 0 }; ///< 적 종류(`ShooterEnemyView::_kindIndex`)
        };

        /** @brief 스폰한 적 하나입니다. 쓰러지면 처치 수와 신호를 한 번 내고 감독에 스폰 ID 를 돌려줍니다. 시체 시간이 지나면 정리합니다. */
        struct EnemyRecord
        {
            GameObjectHandle _object{};
            uint32           _spawnID{ 0 };
            uint32           _netObjectID{ 0 };
            uint32           _appearanceSeed{ 0 };
            uint8            _kindIndex{ 0 };
            uint8            _bCounted{ SW_FALSE };
        };

        /**
         * @brief 상태에서 읽은 적 하나입니다. 다음 플러시가 같은 종류 · 얼굴 · 복제 번호(짝 열쇠)로 다시 세웁니다(`spawnRestoredEnemy`).
         * @details 언리얼 리플레이 · 세이브는 스폰한 적을 액터 상태로 직렬화해 다시 스폰한다. 여기서 적은 감독의 파생 오브젝트라 그 액터 상태(몸의 코덱 바이트)는
         *          베이스(`GameModeComponent`)가 짝 열쇠로 싣고, 이 기록은 어느 적을 세웠는지만 든다.
         */
        struct RestoredEnemy
        {
            EnemyRecord                _record{}; ///< `_object` 는 쓰지 않는다
            optional<ShooterEnemyView> _view{};   ///< 저장할 때 판 보기(`_listEnemyView`)에 있던 이 적의 칸(쓰러진 적은 없다). 오브젝트 · 번호 · 얼굴 · 종류는 기록에서 채운다
        };

    private:
        /** @brief 움직이는 바닥 하나입니다. */
        struct ArenaFloor
        {
            GameObjectHandle _object{};
            float3           _halfSize{};
        };

        /** @brief 방금 터진 드럼통은 섬광을 내고 반경의 플레이어를 때리고, 막는 소품이 사라졌거나 돌아왔으면 상자를 다시 모읍니다(게임 스레드). */
        void refreshBoxes();
        /** @brief 터진 드럼통 · 설치물 @p barrel 의 섬광을 보이고 반경 안의 플레이어에게 거리 감쇠 피해를 줍니다(틱 뒤). */
        void presentBlast( const ExplosiveBarrelComponent& barrel );
        /** @brief 씬의 움직이는 바닥(`InterpToMovementComponent` 를 가진 상자 강체)을 이름 차례로 모읍니다 — 차례가 곧 복제하는 바닥 번호라 서버 · 클라이언트가 같아야 한다. */
        void collectFloors();
        /** @brief 이번 프레임의 바닥 걸음을 냅니다(`getFloorSteps`). */
        void updateFloorSteps();
        void startPacing();
        void applyDirectorEvents();
        /** @brief 페이싱 프로필이 다시 읽혔으면(핫 리로드) 판을 이어 새 프로필로 옮깁니다(`AIDirector::rebindProfile`). 구조가 바뀌었으면 이 판은 옛 프로필로 돈다. */
        void applyReloadedProfile();
        void requestEnemies( int32 count, float32 healthScale, uint32 spawnID, bool bElite );
        /** @brief 지금 웨이브의 적 한 기 체력(감독 배율 @p healthScale)과 속도입니다(`_enemyGrowth`). */
        float32 computeEnemyHealth( float32 healthScale ) const;
        float32 computeEnemySpeed() const;
        /** @brief 보스 종류를 정한 씬이면 보스를 부릅니다. 이미 서 있으면 부르지 않습니다. 감독 밖이라 적 없는 판(`gv_shooterNoEnemies`)에도 온다. */
        void requestBoss();
        void spawnEffectPools( GameObjectManager& manager );
        /** @brief 풀에서 효과 하나를 꺼냅니다. 모두 쓰고 있으면 가장 먼저 꺼낸 것을 다시 씁니다. 프리팹을 읽지 못하면 nullptr 을 반환합니다. */
        MeshComponent* acquirePooledMesh( GameObjectManager& manager, PrefabPool& inoutPool, int32 poolSize, const utf8* pName, Duration lifetimeSeconds );
        void           spawnEnemy( GameObjectManager& manager, const EnemyRequest& request );
        /** @brief 종류 @p kindIndex 의 적을 @p position(절대)에 세워 기록에 더합니다. 세우지 못하면 예산 슬롯(@p spawnID)을 돌려주고 빈 핸들입니다. */
        GameObjectHandle standEnemy( GameObjectManager& manager, uint8 kindIndex, uint32 seed, const float3& position, float32 health, float32 speed, uint32 spawnID );
        /** @brief 스폰 자리 @p index 의 위치(절대)입니다. */
        float3 findSpawnPoint( const GameObjectManager& manager, uint32 index ) const;
        /** @brief 이 씬에 있는 적 종류의 번호면 true 입니다(상태 · 스냅샷 검사). */
        bool isKnownKind( uint8 kindIndex ) const { return kindIndex >= kBossKindIndex || kindIndex < _listEnemyKind.size(); }
        /** @brief 종류 @p kindIndex 의 적 오브젝트를 짝 열쇠 @p netObjectID 로 세우고 외형(@p seed)을 입힙니다. 규칙 컴포넌트가 없으면 오브젝트를 걷고 nullptr 입니다. */
        ShooterEnemyComponent* spawnEnemyObject( GameObjectManager& manager, uint8 kindIndex, uint32 seed, uint32 netObjectID );
        /** @brief 상태에서 읽은 적 하나를 다시 세웁니다. 세우지 못하면 오류를 남기고 감독의 예산 슬롯을 돌려줍니다(새 판의 적으로 대신 서지 않는다). */
        void spawnRestoredEnemy( GameObjectManager& manager, const RestoredEnemy& restored );
        /** @brief 적 종류입니다(`kEliteKindIndex` 는 정예, `kInvaderKindIndex` 는 난입 저격수, `kBossKindIndex` 는 보스). */
        const ShooterEnemyKind& findKind( uint8 kindIndex ) const
        {
            if ( kindIndex == kEliteKindIndex )
                return _eliteEnemyKind;
            if ( kindIndex == kBossKindIndex )
                return _bossKind;
            return kindIndex == kInvaderKindIndex ? _invaderKind : _listEnemyKind[kindIndex];
        }
        /** @brief 적 하나를 걷습니다 — 종류의 풀 정책이 있으면 풀에 돌려주고(스폰 상태로 되돌린다), 없으면 외형 부품을 쉬게 한 뒤 지웁니다. @p inoutHandle 을 비웁니다. */
        void retireEnemy( GameObjectManager& manager, uint8 kindIndex, GameObjectHandle& inoutHandle );
        /** @brief 스냅샷의 적 하나를 복제 모습으로 세웁니다(네트 클라이언트, 틱 뒤). */
        void spawnReplicaEnemy( GameObjectManager& manager, const ShooterReplicatedEnemy& replica );
        /** @brief 감독 예산으로 스폰한 적(@p spawnID 가 0 이 아니다)의 슬롯을 감독에 돌려줍니다. 감독이 열리지 않았으면 아무것도 하지 않습니다. */
        void releaseSpawnSlot( uint32 spawnID );
        /** @brief 이번 프레임 판 보기에 적 하나를 더합니다. 자리 · 요 · 단계는 서버 몸이면 몸에서, 복제 모습이면 받은 표본에서 온다. */
        ShooterEnemyView& appendEnemyView( const EnemyRecord& record, const ShooterEnemyComponent& enemy, const AbsolutePosition& position, float32 yaw, ShooterEnemyPhase phase );
        void              updateEnemies();
        /** @brief 받은 스냅샷에 맞춰 복제 모습을 옮기고 · 세울 것을 쌓고 · 사라진 것을 지우며 적 목록을 채웁니다(네트 클라이언트). */
        void updateReplicaEnemies();
        void updatePlayerView();
        /** @brief 판을 두는 플레이어 오브젝트를 `_listPlayerScratch` 에 차례로 모읍니다(혼자 · 클라이언트는 씬의 플레이어, 서버는 앉은 몸들). 보기의 차례가 이것이다. */
        void collectPlayerObjects();
        /** @brief 자동 플레이가 다룰 플레이어 폰입니다. 네트 서버의 몸(조종은 클라이언트 입력)이거나 폰이 없으면 nullptr 입니다. */
        const PawnComponent* findAutoPlayPawn() const;
        void                 clearEnemies();

    private:
        PROPERTY( Category = "Prefabs", Tooltip = "Linear HDR color of the flash when an explosive barrel goes off" )
        float4 _blastFlashColor{ 8.0f, 3.0f, 0.5f, 1.0f };
        PROPERTY( Category = "Prefabs", Tooltip = "Pooled sphere for hits and muzzle flashes" )
        AssetRef<PrefabAsset> _effectPrefab;
        PROPERTY( Category = "Prefabs", Tooltip = "Pooled box stretched along each shot" )
        AssetRef<PrefabAsset> _tracerPrefab;
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Auto Play Controller", Tooltip = "AI controller (with its behavior tree) that takes the player pawn while auto play is on" )
        AssetRef<PrefabAsset> _autoPlayPrefab;
        PROPERTY( Category = "Enemies", DisplayName = "Enemies", Tooltip = "Enemy kinds the regular spawns cycle through (seeded by the spawn order)" )
        vector<ShooterEnemyKind> _listEnemyKind{};
        PROPERTY( Category = "Enemies", DisplayName = "Elite Enemy", Tooltip = "Enemy kind of the elite encounter" )
        ShooterEnemyKind _eliteEnemyKind{};
        PROPERTY( Category = "Enemies", DisplayName = "Invading Sniper", Tooltip = "Enemy kind of the sniper that invades the round" )
        ShooterEnemyKind _invaderKind{};
        PROPERTY( Category = "Enemies", DisplayName = "Boss", Tooltip = "Enemy kind of the boss that stands when the round starts (empty: no boss)" )
        ShooterEnemyKind _bossKind{};
        PROPERTY( Category = "Enemies", DisplayName = "Boss Health", Tooltip = "Health of the boss (waves do not change it)", Min = 1.0, Max = 100000.0 )
        float32 _bossHealth{ 1000.0f };
        PROPERTY( Required, Category = "Enemies", DisplayName = "Enemy Growth", Tooltip = "How enemy health and speed grow each wave (rule data)" )
        ShooterEnemyWaveRules _enemyGrowth{};
        PROPERTY( Category = "Scene", DisplayName = "Player", Tooltip = "Object with the ShooterPlayerComponent" )
        GameObjectHandle _player{};
        PROPERTY( Category = "Scene", DisplayName = "Spawn Points", Tooltip = "Enemies rise at these objects, in order" )
        vector<GameObjectHandle> _listSpawnPoint{};
        PROPERTY( Category = "Arena", DisplayName = "Arena Half Size", Min = 1.0, Units = m )
        float32 _arenaHalfSize{ 20.0f };
        PROPERTY( Category = "Arena", DisplayName = "Difficulty Scale", Tooltip = "Player damage taken per value of the content rule difficulty (empty: difficulty has no effect)" )
        vector<float32> _listDifficultyScale{};
        PROPERTY( Category = "Pacing", DisplayName = "Pacing Profile", Tooltip = "AI director profile (*.director.xml): intensity, phases, encounter and reward pools" )
        AssetRef<AIDirectorProfile> _pacingProfile;
        PROPERTY( Category = "Pacing", DisplayName = "Spawn Table", Tooltip = "Enemy spawn budget (*.spawns.xml) the director scales per phase" )
        AssetRef<SpawnTable> _spawnTable;
        PROPERTY( Category = "Pacing", DisplayName = "Pacing Seed", Tooltip = "Seed of the director; the same seed and inputs give the same pacing" )
        int32 _pacingSeed{ 1 };
        PROPERTY( Category = "Arena", DisplayName = "Effect Pool Size", Tooltip = "Hit and flash spheres kept hidden and reused", Min = 1 )
        int32 _effectPoolSize{ 32 };
        PROPERTY( Category = "Arena", DisplayName = "Tracer Pool Size", Tooltip = "Tracer boxes kept hidden and reused", Min = 1 )
        int32 _tracerPoolSize{ 24 };
        PROPERTY( Category = "Debug", DisplayName = "Status Log Interval", Tooltip = "Seconds between status log lines", Min = 0.1, Units = s )
        Duration _statusLogInterval;
        PROPERTY( Category = "Pacing", DisplayName = "Near Enemy Distance", Tooltip = "Enemies inside this distance count as close to the player (pacing signal)", Min = 0.0, Units = m )
        float32 _nearEnemyDistance{ 7.0f };
        PROPERTY( Category = "Pacing", DisplayName = "Repair Health Per Scale", Tooltip = "Health one unit of a repair reward restores", Min = 0.0 )
        float32 _repairHealthPerScale{ 10.0f };
        PROPERTY( Category = "Match", DisplayName = "Match Down Limit", Tooltip = "Times one player may fall in an online match before that player's match ends; before that the player is born again", Min = 1 )
        int32 _matchDownLimit{ 1 };
        PROPERTY( Required, Category = "Sound", DisplayName = "Enemy Down Sound", Tooltip = "Sound event played where an enemy falls" )
        hashed_string _enemyDownSound{};
        PROPERTY( DefaultName, Category = "Stats", DisplayName = "Enemies Killed Stat", Tooltip = "Player stat (*.stats.xml) raised by one for every enemy that falls" )
        hashed_string _enemiesKilledStat{ "enemies_killed" };
        PROPERTY( DefaultName, Category = "Stats", DisplayName = "Best Wave Stat", Tooltip = "Player stat (*.stats.xml, kind Max) given the wave number at each new wave" )
        hashed_string _bestWaveStat{ "best_wave" };

        PROPERTY( Transient )
        vector<ShooterArenaBox> _listBox;
        PROPERTY( Transient )
        vector<ArenaFloor> _listFloor; ///< 움직이는 바닥(번호 차례)
        PROPERTY( RuntimeState )
        vector<ShooterFloorStep> _listFloorStep{}; ///< 이번 프레임의 바닥 걸음. 다음 틱의 몸이 읽는다
        PROPERTY( CustomState )
        float64 _floorStepStartSeconds; ///< 지난 프레임의 바닥 시각(다음 걸음의 시작). 바닥 장치의 씬 시각이라 판을 다시 열 때(`resetRuntimeState`) 0 으로 되돌리면 안 된다
        PROPERTY( CustomState )
        vector<ShooterEnemyView>            _listEnemyView; ///< 규칙이 틱 뒤에 적고 다음 틱이 읽는다. 상태에는 적 기록마다 싣는다(`RestoredEnemy::_view`)
        shared_ptr<const AIDirectorProfile> _pProfile;      ///< 페이싱 프로필(공유 캐시의 한 벌, 떼어 내는 종류 — 다시 읽으면 감독이 번호를 이어 새 객체로 옮긴다)
        BoundAssetRef<SpawnTable>           _pTable;
        PROPERTY( CustomState )
        AIDirector _director;
        PROPERTY( Transient )
        vector<AIDirectorEvent> _listDirectorEvent;
        PROPERTY( CustomState )
        vector<EnemyRecord> _listEnemy; ///< 상태에는 `RestoredEnemy` 로 싣고 읽은 것은 다음 플러시가 다시 세운다
        PROPERTY( Transient )
        PrefabPool _effectPool;
        PROPERTY( Transient )
        PrefabPool _tracerPool;
        PROPERTY( Transient )
        vector<EnemyRequest> _listPendingEnemy;
        PROPERTY( Transient )
        vector<RestoredEnemy> _listRestoredEnemy; ///< 상태에서 읽어 다음 플러시가 다시 세울 적(`serializeGameState`)
        PROPERTY( Transient )
        vector<ShooterReplicatedEnemy> _listReplicaSample; ///< 이번 프레임에 받은 적(네트 클라이언트)
        PROPERTY( Transient )
        vector<ShooterReplicatedEnemy> _listPendingReplica; ///< 틱 뒤에 세울 복제 모습
        PROPERTY( Transient )
        MaterialTintCache _tintCache; ///< 효과 색(같은 색은 나눠 쓴다).
        PROPERTY( Transient )
        AutoPlayPossession _autoPlay; ///< 자동 플레이 AI 조종자(스폰한 것이며 정리할 목록에 들어 있다)와 플레이어 폰의 빙의
        PROPERTY( CustomState )
        vector<ShooterPlayerView> _listPlayerView; ///< 규칙이 틱 뒤에 적고 다음 틱(AI 감각 · 적의 틱)이 읽는다. 상태에는 발 · 생사만 싣는다
        PROPERTY( Transient )
        vector<GameObjectHandle> _listPlayerScratch;
        PROPERTY( Transient )
        optional<uint32> _resultKillCount; ///< 결과로 낼 처치 수(비었으면 이 판의 처치 수)
        PROPERTY( Transient )
        float32 _pendingHeal; ///< 감독의 수리 보상. 틱이 끝난 뒤 플레이어 체력에 반영한다.
        PROPERTY( RuntimeState )
        uint32 _spawnCursor{ 0 }; ///< 다음 적의 스폰 위치 순번(종류 · 자리 · 얼굴이 이것으로 정해져 상태로 싣는다)
        PROPERTY( RuntimeState )
        uint32 _killCount{ 0 };
        PROPERTY( Transient )
        AssetReloadWatch<AIDirectorProfile> _profileReload; ///< 프로필을 받을 때의 프로필 캐시 다시 읽기 횟수(바뀌면 판을 이어 새 프로필로 옮긴다)
        PROPERTY( CustomState )
        IDAllocator<uint32> _enemyNetIDAllocator; ///< 적의 복제 객체 번호(`kEnemyNetObjectIDBase` 부터). 짝 열쇠라 판을 다시 열어도(`resetRuntimeState`) 되돌리지 않는다
        PROPERTY( Category = "Match", DisplayName = "Spawn Enemies", Tooltip = "Enemies come (off: players only fight each other)" )
        uint8 _bSpawnEnemies : 1;
        PROPERTY( Transient )
        uint8 _bAmmoPending : 1; ///< 탄 보상. 틱이 끝난 뒤 플레이어 탄을 채운다.
        PROPERTY( CustomState )
        uint8 _bPacingReady : 1; ///< 프로필과 스폰 테이블을 읽었다.
        PROPERTY( Transient )
        uint8                  _bReplica : 1; ///< 네트 클라이언트의 월드다(판을 돌리지 않고 스냅샷의 적을 그린다)
        [[maybe_unused]] uint8 _reserved : 4;
    };
} // namespace sw
