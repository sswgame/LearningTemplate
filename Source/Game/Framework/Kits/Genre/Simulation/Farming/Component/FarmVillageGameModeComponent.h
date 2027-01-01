/**
 * @file FarmVillageGameModeComponent.h
 * @brief 농장 생활 키트의 마을 일정 디렉터입니다 — 마을 사람의 하루를 돌립니다. 일정 데이터(`*.schedules.xml`)를 GameFramework `ScheduleSimulation` 으로 돌리고 마을 사람마다 몸(프리팹)을 스폰합니다.
 * @details 농장 디렉터와 같은 오브젝트의 뒤에 붙입니다. 판 상태(`GameStateComponent`)의 시계를 잠금 없이 읽으려면 같은 오브젝트여야 하고, 농장 디렉터가 판 상태를 연 뒤에 시작해야 한다.
 *          상태 바이트에는 머리 다음에 일정 시스템의 저장 상태(`ScheduleSaveState` — 시각 · 끼어들기 · 끼어든 자리 · 호감도 · 약속 결과 · 예약)를 리플렉션 바이너리로 싣는다.
 *          계획 자체는 싣지 않는다 — 그 상태로 다시 세우면 같은 계획이 나온다. 복원은 일정이 서 있으면 바로, 아직이면 `startGame` 이 일정을 세운 직후에 건다.
 *          길: 마을 내비 격자(`_navOrigin` · `_navWidth` · `_navHeight` · `_navCellSize`, 장애물은 이름 목록 `_navObstacleNames` 의 씬 오브젝트 정적 바디 — 농부의 걷기를 막는 것과 같은 모양)를 세우고,
 *          일정의 화면 안 경로(고운 경로)를 그 격자의 A* 로 한다(`NavGridSchedulePathing`). 계획 경로는 곧은 선이라 도착 시각은 격자와 무관하다.
 *          몸은 `FarmVillagerComponent` 가 `NavAgent` 로 이 디렉터가 적은 일정상 위치를 쫓는다 — 언리얼의 "움직이는 목표로 이동" 과 같다. 시계를 감아
 *          일정상 위치가 몸에서 `_bodySnapDistance` 넘게 떨어지면 몸을 그 자리에 놓는다(잠 · 빨리 감기 · 자동화 `AdvanceGameTime`).
 *          자동화는 `Schedule.*` 감시 값(NPC id)과 `Object.*` 감시 값(`Villager.<id>`)으로 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSaveState.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"
#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;
    class Archive;
    struct CharacterAppearanceDef;
    class GameObjectManager;
    struct SignificanceScoreInput;
    class WorldClock;

    /**
     * @class FarmVillageGameModeComponent
     * @brief 마을 사람 일정의 디렉터입니다. 틱(PrePhysics)에서 일정을 공유 시계까지 흘리고 마을 사람마다 일정상 위치와 몸의 걸음 설정을 적어 둡니다. 뷰는 그것만 읽습니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Village Game Mode", Tooltip = "Runs the villagers' daily schedules on the shared game clock and spawns their bodies" )
    class SW_KIT_API FarmVillageGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit FarmVillageGameModeComponent( GameObject& owner );
        ~FarmVillageGameModeComponent() override;

        /** @brief 마을 사람 @p npcIndex 의 일정상 위치(지면)입니다. 뷰가 PostUpdate 에서 읽습니다. 범위 밖이면 원점입니다. */
        AbsolutePosition getVillagerPosition( int32 npcIndex ) const;
        int32            getVillagerCount() const { return static_cast<int32>( _listPosition.size() ); }
        /** @brief 마을 사람 @p npcIndex 의 몸이 이번 틱에 쓸 걸음 설정입니다. 최고 속도는 일정의 걷는 속도를 지금 시계 빠르기로 바꾼 값 × `_bodyCatchUpScale` 입니다. */
        NavAgentSettings makeBodySettings( int32 npcIndex ) const;
        /** @brief @p npcIndex 를 뺀 마을 사람들의 일정상 위치입니다(몸의 떨어지기에 쓴다 — 다른 몸은 같은 틱에 병렬로 움직이므로 읽지 않는다). */
        void           collectNeighborPositions( int32 npcIndex, vector<float3>& outListPosition ) const;
        const NavGrid& getNavGrid() const { return _navGrid; }
        float32        getBodySnapDistance() const { return _bodySnapDistance; }
        /**
         * @brief @p position(절대)에서 `_talkRadius` 안의 가장 가까운 마을 사람에게 말을 겁니다(일정의 끼어들기 `Talk`). 말을 나누는 동안 그 마을 사람은 거리와 무관하게 가장 중요합니다.
         *        플레이어 평판이 있으면 그 NPC 세력(id 가 NPC id)에 `talk` 활동도 합니다(하루 횟수는 평판이 센다).
         * @return 가까이에 사람이 없으면 false 입니다.
         */
        bool talkToVillager( const float3& position );
        /** @brief 말을 걸 수 있는 거리의 가장 가까운 마을 사람 id 입니다(선물). */
        [[nodiscard]] optional<hashed_string> findVillagerNear( const float3& position ) const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        [[nodiscard]] bool continueOpening( GameObjectManager& manager ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief `_talkRadius` 안의 가장 가까운 마을 사람 번호입니다. */
        [[nodiscard]] optional<int32> findNearestVillagerIndex( const float3& position ) const;
        /** @brief 내비 격자를 세우고 장애물 이름 목록의 씬 오브젝트(정적 바디) 자리를 막습니다. 격자 크기가 없거나 장애물에 정적 바디가 없으면 false 입니다. */
        [[nodiscard]] bool rebuildNavGrid();
        /** @brief 지금 일정표로 일정을 세우고 자리 · 속도 목록을 NPC 수에 맞춥니다(시작 · 다시 읽힌 일정표). 범위 밖 설정이면 일정 시스템이 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeSchedule( const WorldClock& clock );
        /** @brief NPC 를 모두 가까운 단계로 두고 일정상 자리를 적습니다. */
        void showAllNPCs();
        /** @brief 다음 마을 사람(`_nextVillagerIndex`)의 몸을 세우고 일정 · 외형을 잇습니다. */
        void spawnNextVillager( GameObjectManager& manager );
        /** @brief 마을 사람의 중요도 정책(태그 `villager`)을 겁니다 — 점수 함수와 단계를 받아 일정 계산의 곱기를 맞추는 곳입니다. */
        void registerSignificancePolicy( GameObjectManager& manager );
        /** @brief 말을 나누는(일정이 끼어든) 마을 사람은 유효 거리 0, 그 밖은 거리 그대로입니다. */
        float32 computeVillagerScore( const SignificanceScoreInput& input ) const;
        /** @brief 마을 사람의 중요도가 마지막 단계면 일정 계산을 간이 단계(Far)로 둡니다. 틱 앞 게임 스레드에서 불립니다. */
        void applyVillagerSignificance( SignificanceComponent& significance );

    private:
        PROPERTY( Category = "Data", DisplayName = "Schedule Data", Tooltip = "Schedule catalog XML (places, routines, NPCs)" )
        AssetRef<ScheduleCatalog> _scheduleDataPath;
        PROPERTY( Category = "Prefabs", DisplayName = "Villager Prefab", Tooltip = "Body spawned for each schedule NPC (needs a FarmVillagerComponent)" )
        AssetRef<PrefabAsset> _villagerPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Villager Presets", Tooltip = "Appearance preset per NPC (cycled by NPC index, seeded by it); empty keeps the prefab's preset" )
        vector<CatalogKey<CharacterAppearanceDef>> _listVillagerPreset{};
        PROPERTY( Category = "Significance", DisplayName = "Villager Significance", Tooltip = "Update rate tiers of the villagers by effective distance; the last tier simplifies their schedule" )
        SignificanceTierCatalog _villagerSignificance{};
        PROPERTY( DefaultName, Category = "Significance", DisplayName = "Villager Tag", Tooltip = "Significance tag of the villager prefab this table applies to" )
        hashed_string _villagerTag{ "villager" };
        PROPERTY( Category = "Navigation", DisplayName = "Nav Origin", Tooltip = "World corner of cell (0, 0) of the village nav grid", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _navOrigin{};
        PROPERTY( Category = "Navigation", DisplayName = "Nav Width", Tooltip = "Cells along X (required)", Min = 0 )
        int32 _navWidth{ 0 };
        PROPERTY( Category = "Navigation", DisplayName = "Nav Height", Tooltip = "Cells along Z (required)", Min = 0 )
        int32 _navHeight{ 0 };
        PROPERTY( Category = "Navigation", DisplayName = "Nav Cell Size", Tooltip = "Edge of one nav cell (required)", Min = 0.0, Units = m )
        float32 _navCellSize{ 0.0f };
        PROPERTY( Category = "Navigation", DisplayName = "Obstacle Names", Meta = "NotLocalizable", Tooltip = "Comma-separated object names (with a static body) that block the grid; Tree also blocks Tree_2, Tree_3 ..." )
        string _navObstacleNames{};
        PROPERTY( Category = "Navigation", DisplayName = "Obstacle Clearance", Tooltip = "Cells within this distance of an obstacle static body are blocked", Min = 0.0, Units = m )
        float32 _navObstacleClearance{ 0.4f };
        PROPERTY( Category = "Navigation", DisplayName = "Body Catch Up Scale", Tooltip = "Body top speed as a multiple of the schedule walking speed at the current clock rate", Min = 1.0 )
        float32 _bodyCatchUpScale{ 1.5f };
        PROPERTY( Category = "Navigation", DisplayName = "Body Snap Distance", Tooltip = "A body this far from its scheduled spot is placed there (clock skips)", Min = 0.0, Units = m )
        float32 _bodySnapDistance{ 3.0f };
        PROPERTY( Category = "Navigation", DisplayName = "Body Acceleration Per Speed",
                  Tooltip = "Acceleration limit as a multiple of the body top speed (1/s); 10 reaches top speed in 0.1 s", Min = 0.0 )
        float32 _bodyAccelerationPerSpeed{ 10.0f };
        PROPERTY( Category = "Navigation", DisplayName = "Body Slow Distance", Tooltip = "The body starts slowing this close to its scheduled spot (lag is about this / catch up scale)",
                  Min = 0.0, Units = m )
        float32 _bodySlowDistance{ 1.0f };
        PROPERTY( Category = "Friendship", DisplayName = "Talk Radius", Tooltip = "The farmer can talk to a villager scheduled within this distance", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _talkRadius{ 3.0f };
        PROPERTY( DefaultName, Category = "Friendship", DisplayName = "Talk Interrupt", Tooltip = "Interruption of the schedule data that stops a villager while talking" )
        hashed_string _talkInterrupt{ "Talk" };
        PROPERTY( NoSave, ReadOnly, Watch = "Village.TalkCount", Tooltip = "Times the farmer talked to a villager since the scene started" )
        int32 _talkCount{ 0 };
        PROPERTY( NoSave )
        int32 _nextVillagerIndex{ 0 }; ///< 아직 몸을 세우지 않은 첫 마을 사람. 시작할 때는 한 조각에 하나씩 세운다

        PROPERTY( CustomSave )
        uint8                          _bHasPendingSave : 1; ///< `_pendingSave` 를 아직 걸지 않았다
        BoundAssetRef<ScheduleCatalog> _pCatalog;
        PROPERTY( NoSave )
        NavGrid _navGrid;
        PROPERTY( NoSave )
        GridPathfinder _pathfinder;
        PROPERTY( NoSave )
        NavGridSchedulePathing _finePathing; ///< 화면 안 경로(`_navGrid` · `_pathfinder` 를 빌린다 — 위 두 멤버보다 뒤에 선언한다)
        PROPERTY( CustomSave )
        ScheduleSimulation _schedule;
        PROPERTY( CustomSave )
        ScheduleSaveState _pendingSave; ///< 일정이 서기 전에 읽은 저장 상태(`startGame` 이 건다)
        PROPERTY( NoSave )
        vector<float3> _listPosition; ///< 마을 사람마다 이번 틱의 일정상 위치(뷰가 읽는다)
        PROPERTY( NoSave )
        vector<float32> _listBodySpeed;      ///< 마을 사람마다 이번 틱 몸의 최고 속도(m/s)
        Subscription    _significancePolicy; ///< 맨 끝에 둔다 — 디렉터가 사라질 때 먼저 풀려 점수 함수가 산 멤버만 본다
    };
} // namespace sw
