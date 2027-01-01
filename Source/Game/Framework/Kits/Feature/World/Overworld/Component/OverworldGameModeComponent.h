/**
 * @file OverworldGameModeComponent.h
 * @brief 탑다운 타일 걸음 마을의 규칙을 돌리는 컴포넌트입니다(미니게임 `pixeltown`). 주인공의 타일 걸음(오버월드 키트), 충돌, 주민과의 대화를 맡습니다.
 * @details 언리얼의 GameMode/GameState 에 해당합니다. 씬에 하나만 둡니다. 한 칸 걸음 · 바라보는 칸 · 상호작용 요청은 키트(`OverworldTileMover`)가,
 *          걸을 수 있는 칸은 키트 타일맵(`TileMap`)이 정합니다. 이 컴포넌트는 그 둘을 씬의 데이터에 잇습니다.
 *
 *          - 맵은 씬의 렌더러가 읽은 것 그대로다. 땅(`_ground`)과 소품(`_props`) 오브젝트의 `TileMapComponent` 가 읽은 맵과 타일셋을 받아
 *            걷는 맵을 만든다. 막히는 칸의 기준은 타일셋 브러시의 `solid`(물 · 집 · 나무) 하나이고, 그리는 맵과 걷는 맵이 갈라지지 않는다.
 *          - 주민은 대화 러너(`DialogueRunnerComponent`)를 단 오브젝트다. 판을 열 때 씬의 러너마다 그 오브젝트가 선 칸을 막고 말 상대로 적는다.
 *          - 입력은 폰의 의도다. 주인공(`_hero`)의 `PawnComponent` 가 낸 이동 축과 버튼(`Interact`)만 읽고 입력 맵을 읽지 않는다.
 *          - 대화는 틱 뒤 게임 스레드에서 돈다. 규칙 틱(PrePhysics, 워커)은 "말을 걸었다 · 다음 줄"을 쌓기만 하고, 러너 호출과 자막은 플러시(`onFlush`)에서 한다.
 *            대화 중에는 걸음 입력을 막는다.
 *          - 워프 · 조우 요청은 걸음마다 받는다. 같은 맵의 워프는 그 자리에서 옮기고, 다른 맵의 워프는 그 맵의 씬으로 이동해 도착 칸에 세운다(`arriveAt`).
 *            조우는 데이터가 고른 전투 미니게임(`_encounterMinigame`)으로 들어간다. 돌아오면 미니게임 흐름이 들어갈 때 찍은 이 씬을 되살린다(RPG 메이커의 장소 이동 · 전투 처리와 같은 자리).
 *            씬이 옮겨 가는 동안에는 걷지 않는다.
 *
 *          모습(주인공 스프라이트의 자리와 애니메이션)은 뷰 컴포넌트(`OverworldWalkerViewComponent`)가 이 컴포넌트를 읽기만 해서 맞춘다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/World/Overworld/OverworldTileMover.h"
#include "Game/Framework/Kits/Feature/World/Overworld/TileMap.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Movement/FacingDirection.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class GameObjectManager;
    class PawnComponent;
    class TileMapComponent;

    /**
     * @class OverworldGameModeComponent
     * @brief 마을 한 판을 진행합니다. 플레이가 시작되면 씬의 타일 레이어로 걷는 맵을 만들고, 주인공을 맵의 스폰 칸에 세웁니다.
     * @details 걸음 상태(칸, 바라보는 방향, 걷는 중인 걸음의 출발 칸 · 지난 시간)와 대화 수는 `serializeGameState` 로 게임 상태 스냅샷에 실려 핫 리로드와 세이브를 넘긴다.
     *          대화 진행의 주인은 주민의 대화 러너(상태 코덱이 싣는다)이고, 이 판은 연 쪽이라 대화 상대 핸들만 쥔다. 복원한 판은 첫 걸음에서 열린 대화를 러너에서 다시 잇는다
     *          (`TalkRequest::Relink`). 주인이 진행을 싣고 연 쪽은 핸들만 다시 잇는 모양이다(페어드 세션 `PairedAnimationSystem::resumeSession`, 좌석 `VehicleSeatComponent::restoreRider`).
     */
    REFLECT( Category = "Overworld", DisplayName = "Overworld Game Mode", Tooltip = "Runs the tile-step overworld: hero walking, tile collision and talking to villagers" )
    class SW_KIT_API OverworldGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( OverworldGameModeComponent );

        explicit OverworldGameModeComponent( GameObject& owner );
        ~OverworldGameModeComponent() override;

        /** @brief 맵의 모서리와 주인공 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 주인공 발의 월드 자리입니다. 걷는 동안은 두 칸 사이를 걸음 시간에 맞춰 잇습니다. 뷰는 PostUpdate 에서 이것만 읽습니다. */
        const float3& getHeroPosition() const { return _heroPosition; }
        /** @brief 주인공이 바라보는 방향입니다. */
        FUNCTION( Watch = "Overworld.HeroFacing", Tooltip = "FacingDirection name of the hero" )
        FacingDirection getHeroFacing() const { return _mover.getLocomotion().getFacing(); }
        /** @brief 주인공이 지금 한 칸을 걷는 중이면 true 입니다. */
        FUNCTION( Watch = "Overworld.HeroWalking", Tooltip = "1 while the hero walks between tiles (0 once it stands on a tile)" )
        bool isHeroWalking() const { return _mover.getLocomotion().getState() == LocomotionState::Walk; }
        FUNCTION( Watch = "Overworld.HeroTileX", Tooltip = "Tile column of the hero" )
        int32 getHeroTileX() const { return _mover.getTileX(); }
        FUNCTION( Watch = "Overworld.HeroTileY", Tooltip = "Tile row of the hero (rows grow down)" )
        int32 getHeroTileY() const { return _mover.getTileY(); }
        /** @brief 대화가 열려 있으면 true 입니다(줄을 보이는 중이거나 선택을 기다리는 중). */
        FUNCTION( Watch = "Overworld.Talking", Tooltip = "1 while a talk with a villager is open" )
        bool isTalking() const { return _interaction._talkTarget.isValid(); }
        /**
         * @brief 다른 맵에서 워프해 온 주인공을 칸 @p tile 에 세웁니다. 월드 이동의 끝(`WorldSubsystem::requestTravelToMap`)이 부릅니다.
         * @details 이 판의 땅 맵이 @p mapPath 가 아니거나, 판이 열리지 않았거나, 칸이 걸을 수 없으면 데이터 오류로 알리고 false 입니다(주인공은 스폰 칸에 남는다).
         */
        [[nodiscard]] bool arriveAt( string_view mapPath, const int2& tile );

    protected:
        /** @brief 땅 · 소품 레이어로 걷는 맵을 만들고 주민 칸을 막은 뒤 주인공을 스폰 칸에 세웁니다. 레이어나 주인공이 없으면 판을 열지 않습니다. */
        [[nodiscard]] bool startGame() override;
        void               onStateRestored( bool bRestored ) override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        bool               hasPendingSpawn() const override { return _interaction._pendingTalk != TalkRequest::None || _interaction._pendingTravel != TravelRequest::None; }
        /** @brief 걸음 상태(키트 이동기의 바이트)를 씁니다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 틱이 쌓아 두고 플러시가 처리하는 대화 요청입니다. */
        ENUM()
        enum class TalkRequest : uint8
        {
            None = 0,
            Start,   ///< 바라보는 칸의 주민에게 말을 건다
            Advance, ///< 열린 대화의 다음 줄
            Relink,  ///< 복원한 판이다. 다음 규칙 걸음이 러너가 실어 온 열린 대화를 다시 잇는다(러너가 이 판보다 늦게 시작할 수 있다)
        };
        /** @brief 규칙 걸음이 받아 두고 플러시가 여는 이동입니다. */
        ENUM()
        enum class TravelRequest : uint8
        {
            None = 0,
            Warp,      ///< 다른 맵의 씬으로 간다(`_pendingWarpMap` · `_pendingWarpTile`)
            Encounter, ///< 전투 미니게임으로 들어간다
        };
        /** @brief 지금 열린 대화와 플러시에 쌓인 요청입니다. 싣지 않으며 `startGame` · `onStateRestored` 가 통째로 새로 둔다 — 칸을 더해도 초기화가 빠지지 않는다. */
        struct Interaction
        {
            GameObjectHandle _talkTarget{};    ///< 열린 대화의 주민(없으면 무효)
            GameObjectHandle _pendingTarget{}; ///< `TalkRequest::Start` 의 주민
            TalkRequest      _pendingTalk{ TalkRequest::None };
            TravelRequest    _pendingTravel{ TravelRequest::None };
            int2             _pendingWarpTile{}; ///< `TravelRequest::Warp` 의 도착 칸
            string           _pendingWarpMap{};  ///< `TravelRequest::Warp` 의 맵(에셋 id)
        };
        /** @brief 말 상대 한 명 — 선 칸과 대화 러너를 단 오브젝트입니다. */
        struct Villager
        {
            int2             _tile{};
            GameObjectHandle _object{};
        };

    private:
        /** @brief 핸들의 오브젝트에 붙은 타일맵 렌더러입니다. 없으면 이름과 함께 알리고 nullptr 입니다. */
        const TileMapComponent* findLayer( GameObjectHandle layer, const utf8* pRole ) const;
        /** @brief 씬의 대화 러너마다 그 오브젝트가 선 칸을 막고 말 상대로 적습니다. 맵 밖에 선 주민은 데이터 오류입니다. */
        [[nodiscard]] bool collectVillagers( GameObjectManager& manager );
        /** @brief 월드 자리가 든 칸입니다. */
        int2 computeTile( const float3& worldPosition ) const;
        /** @brief 칸 중심(발 높이)의 월드 자리입니다. */
        float3 computeTileCenter( int32 x, int32 y ) const;
        /** @brief 칸 @p tile 에 선 주민입니다. 없으면 nullptr 입니다. */
        const Villager* findVillager( const int2& tile ) const;
        /** @brief 주인공 폰입니다(`_hero` 오브젝트). 없으면 nullptr 입니다. */
        const PawnComponent* findHeroPawn() const;
        /** @brief 쌓인 대화 요청을 러너에 넘기고 러너 상태를 옮겨 적습니다. 게임 스레드에서만 부릅니다. */
        void processTalk( GameObjectManager& manager );
        /** @brief 대화 러너가 줄을 보이는 중인 주민을 열린 대화 상대로 다시 잡습니다(`TalkRequest::Relink`). 없으면 대화 밖입니다. */
        void relinkOpenTalk();
        /** @brief 걷는 중이면 두 칸 사이, 아니면 지금 칸 중심으로 주인공 자리를 맞춥니다. */
        void updateHeroPosition();
        /** @brief 주인공을 칸 @p tile 에 걸음 없이 세웁니다. 걸을 수 없는 칸이면 데이터 오류로 알리고 false 입니다. */
        [[nodiscard]] bool placeHero( const int2& tile );
        /** @brief 이동기의 워프 · 조우 요청을 받습니다. 같은 맵의 워프는 바로 옮기고, 나머지는 플러시가 열 이동으로 쌓습니다. */
        void consumeTravelRequests();
        /** @brief 쌓인 이동(다른 맵의 씬 · 전투 미니게임)을 요청합니다. 게임 스레드에서만 부릅니다. */
        void processTravel( GameObjectManager& manager );
        /** @brief 워프 대상 맵의 씬을 열고, 열리면 그 씬의 오버월드에 주인공을 세웁니다. */
        void travelToWarpMap();
        /** @brief 조우 미니게임으로 들어가기를 미니게임 흐름에 맡깁니다(하위 레벨 미니게임은 주인공 자리에 얹는다). */
        void enterEncounter( const GameObjectManager& manager ) const;

    private:
        PROPERTY( Category = "Overworld", DisplayName = "Ground", Tooltip = "Object with the ground TileMapComponent (the walk grid and its spawn)" )
        GameObjectHandle _ground{};
        PROPERTY( Category = "Overworld", DisplayName = "Props", Tooltip = "Object with the props TileMapComponent (houses, trees); its solid tiles block. None = no props layer" )
        GameObjectHandle _props{};
        PROPERTY( Category = "Overworld", DisplayName = "Hero", Tooltip = "Object with the hero PawnComponent" )
        GameObjectHandle _hero{};
        PROPERTY( Category = "Overworld", DisplayName = "Interact Button", Tooltip = "Pawn button that talks and advances a talk (input map action name)" )
        hashed_string _interactButton{};
        PROPERTY( Required, Category = "Overworld", DisplayName = "Mover", Tooltip = "Dead zone, step time and encounter rate of the hero; every value is required" )
        OverworldTileMoverRules _moverSettings{};
        PROPERTY( Category = "Overworld", DisplayName = "Encounter Minigame", Tooltip = "Minigame a wild encounter enters (the battle); required when the encounter rate is above 0" )
        hashed_string _encounterMinigame{};
        PROPERTY( RuntimeState )
        int2 _stepFromTile{ 0, 0 }; ///< 걷는 중인 걸음의 출발 칸
        PROPERTY( RuntimeState, Min = 0 )
        float32 _stepElapsed{ 0.0f }; ///< 걷는 중인 걸음의 지난 시간. 위 끝(걸음 시간)은 씬 설정이라 손 본문이 줄인다
        PROPERTY( RuntimeState, Min = 0, Watch = "Overworld.ShownLines", Tooltip = "Dialogue lines shown this session" )
        int32 _shownLineCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Overworld.FinishedTalks", Tooltip = "Talks finished this session" )
        int32 _finishedTalkCount{ 0 };

        PROPERTY( NoSave )
        TileMap _tileMap; ///< `startGame` 이 땅 · 소품 레이어와 주민 칸으로 다시 지어 싣지 않는다
        PROPERTY( RuntimeState )
        OverworldTileMover _mover{}; ///< 칸 사이 검사(워프 대기 ↔ 맵)는 그 형식의 `validateRead`
        PROPERTY( NoSave )
        vector<Villager> _listVillager;
        PROPERTY( NoSave )
        float3 _mapOrigin; ///< 땅 레이어의 왼위 모서리(월드)
        PROPERTY( NoSave )
        float3 _heroPosition; ///< 뷰가 읽는 주인공 발 자리(걸음 상태로 매 걸음 다시 계산한다)
        PROPERTY( NoSave )
        Interaction _interaction{};
        PROPERTY( NoSave )
        float32 _tileSize; ///< 땅 타일셋의 한 칸 크기
    };
} // namespace sw
