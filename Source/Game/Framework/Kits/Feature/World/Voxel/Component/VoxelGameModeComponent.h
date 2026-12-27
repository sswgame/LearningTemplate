/**
 * @file VoxelGameModeComponent.h
 * @brief 복셀 키트(`Game_Voxel`)의 디렉터입니다. 지형 생성, 꾸미기(광석, 눈), 블록 바꾸기, 청크 상주, 자동 플레이 빙의, 로그를 맡습니다(미니게임 `voxelcraft`).
 *
 * @details 언리얼의 GameMode와 GameState에 해당합니다. 씬에 하나만 둡니다. 키트 세 갈래의 가운데다: 규칙(블록 · 월드 · 지형 · 광선 — 키트 루트)을 들고 씬과 잇는다.
 *          몸, 손, 핫바는 플레이어 컴포넌트(`VoxelPlayerComponent`)가 맡고, 청크를 그리는 일은 클라이언트 모듈(`Game_Client_Voxel` 의 `VoxelWorldViewComponent` · `VoxelChunkComponent`)이
 *          이 디렉터의 읽기 API 로만 한다 — 전용 서버는 그 모듈을 짓지 않는다.
 *
 *          틱 규칙은 다음과 같습니다. 디렉터의 걸음은 `TickGroup::PrePhysics` 뒤의 틱 뒤 작업에서 몸 둘레의 청크만 월드에 올립니다(멀어진 청크는 내린다 — 바뀐 청크만 저장본에 남는다).
 *          플레이어와 청크(`DuringPhysics`)는 월드를 읽기만 하고, 블록 바꾸기는 틱이 끝난 뒤 게임 스레드에서만 합니다(`applyBlockEdit`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelFluid.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelMob.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRailCart.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSignal.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelTerrainRules.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/AutoPlayPossession.h"
#include "Game/Framework/Runtime/World/Environment/ITimeOfDaySource.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct LocalStoreCompletion;
    struct VoxelBlockDef;

    /**
     * @class VoxelGameModeComponent
     * @brief 월드 한 판을 맡습니다. 플레이가 시작되면 시드로 지형을 생성합니다.
     * @details 블록(부수거나 놓은 것 포함)은 PROPERTY 가 아니라 `writeState` 로 저장합니다.
     *          게임 상태 스냅샷의 컴포넌트 섹션에 실려서 핫 리로드와 세이브를 거쳐도 유지됩니다(게임 인스턴스의 `registerStatefulComponent`).
     *
     *          자동 플레이는 AI 조종자가 폰에 빙의하는 방식입니다. 자동 플레이 스위치(게임의 `SW_GAME_AUTOPLAY` 변수, 씬의 `_bAutoPlay`)가 바뀌면
     *          틱이 끝난 뒤 플러시에서 플레이어 폰의 조종자를 바꿉니다.
     *          켜면 `VoxelAutoPlayControllerComponent`(스폰한 오브젝트)에게, 끄면 플레이어 0의 조종자(`ControlSystem::getOrCreatePlayerController`)에게 넘깁니다.
     */
    REFLECT( Category = "Voxel", DisplayName = "Voxel Game Mode", Tooltip = "Owns the voxel world: terrain, block edits and chunk residency" )
    class SW_KIT_API VoxelGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( VoxelGameModeComponent ); ///< 개발 명령 `voxel.*` 가 씬의 디렉터를 찾는다(`findUnique`)

        explicit VoxelGameModeComponent( GameObject& owner );
        ~VoxelGameModeComponent() override;

        /**
         * @brief 블록 하나를 바꿉니다. 플레이어와 청크가 월드를 읽는 동안에는 쓰면 안 되므로, 틱이 끝난 뒤 게임 스레드에서만 부릅니다.
         * @return 좌표가 월드 밖이면 false 입니다.
         */
        [[nodiscard]] bool applyBlockEdit( const VoxelCoord& coord, VoxelBlockIndex block );

        /** @brief 몹 하나를 때립니다. `applyBlockEdit` 처럼 틱이 끝난 뒤에만 부릅니다. */
        void applyMobHit( uint32 spawnID, int32 damage ) { (void)_mobs.hit( spawnID, damage ); }
        /** @brief 몹 하나를 발 자리 @p position 에 세웁니다. 생성 감독이 센 수에는 들지 않는다. `applyBlockEdit` 처럼 틱이 끝난 뒤에만 부릅니다. */
        void addMob( uint32 spawnID, const float3& position ) { _mobs.add( spawnID, position ); }
        // ---- 수레. 바꾸는 함수는 틱이 끝난 뒤에만 부릅니다 ----
        [[nodiscard]] bool   placeCart( const VoxelCoord& cell ) { return _cart.place( _world, _railIndex, cell ); }
        [[nodiscard]] bool   removeCart() { return _cart.remove(); }
        [[nodiscard]] bool   boardCart() { return _cart.board(); }
        void                 dismountCart() { _cart.dismount(); }
        const VoxelRailCart& getCart() const { return _cart; }
        VoxelBlockIndex      getRailBlock() const { return _railIndex; }
        FUNCTION( Watch = "Voxel.Riding", Tooltip = "1 while the player rides the rail cart" )
        bool isRiding() const { return _cart.isRidden(); }
        FUNCTION( Watch = "Voxel.CartCount", Tooltip = "Rail carts in the world (0 or 1)" )
        int32 getCartCount() const { return _cart.isPlaced() ? 1 : 0; }
        FUNCTION( Watch = "Voxel.CartDistance", Tooltip = "Cells the rail cart has rolled" )
        float32 getCartDistance() const { return _cart.getDistance(); }
        /** @brief 잠을 잡니다. 밤이면 판 시계를 다음 아침 6 시로 넘깁니다. `applyBlockEdit` 처럼 틱이 끝난 뒤에만 부릅니다. */
        [[nodiscard]] bool sleepUntilMorning();

        // ---- 다른 컴포넌트가 읽는 값입니다(PrePhysics 뒤의 그룹에서 읽습니다) ----
        /** @brief 지금 시각(0 ~ 24)입니다. 판 시계가 없으면 낮 12 시입니다. */
        float32 getHourOfDay() const { return _hourOfDay; }
        /** @brief 해(`DaylightComponent`)가 묻는 시각입니다. */
        [[nodiscard]] bool tryGetHourOfDay( float32& outHourOfDay ) const
        {
            outHourOfDay = _hourOfDay;
            return true;
        }
        FUNCTION( Watch = "Voxel.IsNight", Tooltip = "1 from 20:00 until 05:00 on the game clock" )
        bool                   isNight() const { return VoxelLight::computeSkyLevel( _hourOfDay ) < VoxelLight::kMaxLevel; }
        const VoxelWorld&      getWorld() const { return _world; }
        const VoxelMobManager& getMobs() const { return _mobs; }
        FUNCTION( Watch = "Voxel.MobCount", Tooltip = "Night mobs alive in the world" )
        int32 getMobCount() const { return _mobs.getCount(); }
        FUNCTION( Watch = "Voxel.ResidentChunks", Tooltip = "Chunks loaded around the body" )
        uint32 getResidentChunkCount() const { return _world.getResidentChunkCount(); }
        /** @brief 상주 범위의 가운데 청크(몸이 든 청크)입니다. */
        int32 getCenterChunkX() const { return _centerChunkX; }
        int32 getCenterChunkZ() const { return _centerChunkZ; }
        /** @brief 뷰가 그릴 반경(청크)입니다 — 상주 반경보다 한 칸 안쪽이라 그리는 청크의 이웃은 늘 올라와 있다. */
        int32 getViewChunkRadius() const { return _residentChunkRadius - 1; }
        /**
         * @brief 처음 자리입니다: 판을 열 때 가운데에서 나선으로 찾아 둔 첫 땅(물이 아닌 곳)의 위쪽 위치입니다.
         * @details 부를 때마다 찾으면 가운데 청크가 내려간 뒤(멀리서 죽은 몸)에는 올라와 있는 청크의 가장자리를 고르고, 내려간 기둥을 반경만큼 훑는다.
         *          그 사이 처음 자리에 블록이 쌓였을 수 있으니 돌아온 몸은 청크가 올라온 뒤 블록 위로 올린다(`VoxelPlayerComponent`).
         */
        AbsolutePosition findSpawnPosition() const { return _spawnPosition.has_value() ? *_spawnPosition : searchSpawnPosition(); }
        void             logStatus() const override;
        FUNCTION( Watch = "Voxel.FlowingCells", Tooltip = "Cells of flowing water or lava (sources are not counted)" )
        uint32 getFlowingCellCount() const { return _fluid.getFlowingCellCount(); }
        FUNCTION( Watch = "Voxel.PoweredCells", Tooltip = "Switched-on levers, sensors, wires and pistons" )
        uint32 getPoweredCellCount() const { return _signal.getPoweredCount(); }

        // ---- 만든 섬. 게임 세이브와 따로 두는 저장 칸 여럿이다(포트나이트 크리에이티브의 섬 저장) ----
        static constexpr int32 kIslandSlotCount = 3;
        /** @brief 다음 저장 칸입니다(0 → 1 → 2 → 0). */
        static int32 computeNextIslandSlot( int32 slot ) { return ( slot + 1 ) % kIslandSlotCount; }
        FUNCTION( Watch = "Voxel.IslandSlot", Tooltip = "Selected island slot (0-based); save and load use it" )
        int32 getIslandSlot() const { return _islandSlot; }
        /** @brief 지금 섬을 지형 시드와 함께 로컬 저장에 씁니다. 틱이 끝난 뒤에만 부릅니다. */
        FUNCTION( Category = "Voxel", Exec )
        void saveIsland();
        /** @brief 저장한 섬을 읽어 옵니다. 읽기가 끝난 뒤의 걸음에 적용합니다. */
        FUNCTION( Category = "Voxel", Exec )
        void loadIsland();
        // 두 수는 로컬 저장소의 쓰기 · 읽기 완료(디스크 워커)를 따라 오른다 — 벽시계 감시 값이라 프레임 · 게임 초 시한으로 기다리면 시나리오 읽기 오류다. 활동 수는 없다(요청 하나가 곧 끝이다).
        FUNCTION( Watch = "Voxel.IslandSaves", Clock = Wall, Tooltip = "Islands written to the local store" )
        int32 getIslandSaveCount() const { return _islandSaveCount; }
        FUNCTION( Watch = "Voxel.IslandLoads", Clock = Wall, Tooltip = "Saved islands applied to the world" )
        int32 getIslandLoadCount() const { return _islandLoadCount; }
        /** @brief 이 지도와 맞지 않아 버린 섬 바이트의 수입니다. */
        int32 getIslandRejectCount() const { return _islandRejectCount; }
        /** @brief 섬 바이트(시드 + 월드 상태)를 @p outBytes 에 씁니다. */
        static void writeIsland( const VoxelWorld& world, uint32 seed, vector<uint8>& outBytes );
        /** @brief 섬 바이트를 읽습니다. 시드가 다르거나 바이트가 맞지 않으면 false 이고 월드는 그대로입니다. */
        [[nodiscard]] static bool readIsland( const vector<uint8>& bytes, uint32 seed, VoxelWorld& inoutWorld );
        /** @brief 지금 섬의 바이트입니다(온라인 공유가 올린다). `applyBlockEdit` 처럼 틱이 끝난 뒤에만 부릅니다. */
        void captureIsland( vector<uint8>& outBytes ) const { writeIsland( _world, _terrain._seed, outBytes ); }
        /**
         * @brief 밖에서 받은 섬 바이트(온라인 공유)를 맡깁니다. 로컬 칸 읽기와 같은 길로 다음 걸음에 검사해 적용하고, 이 지도와 맞지 않으면 버립니다(`Voxel.IslandRejects`).
         * @details 남이 만든 바이트라 믿지 않는다 — 팔레트 · 청크 범위 · 구간 길이는 `VoxelWorld::readState` 가 검사하고 거절하면 월드는 그대로다. 틱이 끝난 뒤에만 부릅니다.
         */
        void applyIslandBytes( vector<uint8> bytes ) { _listLoadedByte = std::move( bytes ); }

    protected:
        /** @brief 시드로 지형을 생성합니다. 블록 카탈로그가 없거나 블록 이름 PROPERTY 가 카탈로그에 없으면 오류를 남기고 false 를 반환합니다. */
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        /** @brief 빌린 공유 땅의 칸을 놓습니다(판 상태가 같은 오브젝트에서 먼저 닫혀도 땅 칸만 비운다). */
        void onEndPlay() override;
        void updateGame( GameSeconds frameTime ) override;
        void onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        void onViewsDespawned() override;
        /** @brief 자동 플레이 스위치와 플레이어 폰의 조종자가 맞지 않으면 true 입니다. 이 값을 보고 베이스가 틱 끝에 플러시를 예약합니다. */
        bool hasPendingSpawn() const override;
        /** @brief 블록(부수거나 놓은 것 포함)을 기록합니다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 몸(놓기 전이면 월드 가운데) 둘레의 청크만 월드에 올립니다. */
        void updateResidency();
        /** @brief 올라와 있는 청크에서, 가운데에서 시작해 나선으로 찾은 첫 땅의 위쪽 위치입니다. */
        AbsolutePosition searchSpawnPosition() const;

        /** @brief 유체 블록을 카탈로그 번호로 풀어 `_fluid` 에 넣습니다. 없는 블록이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool resolveFluidBlocks();
        /** @brief 섬 버튼을 읽고, 읽어 온 섬이 있으면 적용합니다. */
        void updateIsland();
        void onIslandWritten( const LocalStoreCompletion& completion );
        void onIslandRead( const LocalStoreCompletion& completion );

    private:
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Auto Play Controller", Tooltip = "AI controller (with its behavior tree) that takes the player pawn while auto play is on" )
        AssetRef<PrefabAsset> _autoPlayPrefab;
        PROPERTY( Category = "Scene", DisplayName = "Player", Tooltip = "Object with the VoxelPlayerComponent" )
        GameObjectHandle _player{};
        PROPERTY( Required, Category = "World", DisplayName = "Terrain", Tooltip = "Seed, heights, blocks and ores of the generated terrain; every value is required" )
        VoxelTerrainRules _terrain{};
        PROPERTY( Required, Category = "World", DisplayName = "Chunk Count X", Tooltip = "World width in chunks (each chunk is 16 blocks wide)", Min = 1 )
        int32 _chunkCountX{ 0 };
        PROPERTY( Required, Category = "World", DisplayName = "Chunk Count Z", Tooltip = "World depth in chunks (each chunk is 16 blocks wide)", Min = 1 )
        int32 _chunkCountZ{ 0 };
        PROPERTY( Required, Category = "World", DisplayName = "Resident Chunk Radius", Tooltip = "Chunks within this many chunks of the body stay loaded; chunks one closer are drawn", Min = 2 )
        int32 _residentChunkRadius{ 0 };
        PROPERTY( Required, Category = "World", DisplayName = "Chunk Loads Per Frame", Tooltip = "Missing chunks loaded (generated or read back) each frame, nearest to the body first", Min = 1 )
        int32 _chunkLoadsPerFrame{ 0 };
        PROPERTY( Category = "Fluid", DisplayName = "Lava Block", Tooltip = "Flowing lava block; empty means the world has no lava" )
        CatalogKey<VoxelBlockDef> _lavaBlock{};
        PROPERTY( Category = "Fluid", DisplayName = "Lava Solid Block", Tooltip = "Block lava turns into when it touches water" )
        CatalogKey<VoxelBlockDef> _lavaSolidBlock{};
        PROPERTY( Category = "Fluid", DisplayName = "Fluid Step", Tooltip = "Seconds between water flow steps", Min = 0.05, Units = s )
        Duration _fluidStep{ Duration::fromSeconds( 0.25 ) };
        PROPERTY( CustomState )
        VoxelFluid _fluid;
        PROPERTY( Transient )
        Countdown _fluidTimer;
        PROPERTY( CustomState )
        VoxelSignal _signal;
        PROPERTY( Transient )
        Countdown _signalTimer;
        PROPERTY( Required, Category = "Mobs", DisplayName = "Spawn Table", Tooltip = "Interval and cap of the night mobs (*.spawns.xml)" )
        AssetRef<SpawnTable> _mobSpawns{};
        PROPERTY( Required, Category = "Mobs", DisplayName = "Mob Rules", Tooltip = "Body, combat and spawn conditions; every value is required" )
        VoxelMobRules _mobRules{};
        PROPERTY( Transient )
        shared_ptr<const SpawnTable> _pSpawnTable;
        PROPERTY( CustomState )
        VoxelMobManager _mobs;
        PROPERTY( Required, Category = "Cart", DisplayName = "Rail Block", Tooltip = "Block the rail cart rolls on" )
        CatalogKey<VoxelBlockDef> _railBlock{};
        PROPERTY( Required, Category = "Cart", DisplayName = "Cart Rules", Tooltip = "Speed rules of the rail cart; every value is required" )
        VoxelRailCartRules _cartRules{};
        PROPERTY( CustomState )
        VoxelRailCart _cart;
        PROPERTY( Transient )
        VoxelBlockIndex _railIndex{ kVoxelAirBlock };
        PROPERTY( Category = "Debug", DisplayName = "Status Log Interval", Tooltip = "Seconds between status log lines", Min = 0.1, Units = s )
        Duration _statusLogInterval{ Duration::fromSeconds( 5 ) };

        PROPERTY( Interface = ITimeOfDaySource )
        TimeOfDayPort<VoxelGameModeComponent> _timeOfDayPort{ *this };
        PROPERTY( Transient )
        float32 _hourOfDay{ VoxelLight::kNoonHour }; ///< 걸음마다 판 시계에서 옮겨 적는다(다른 틱이 판 상태를 직접 읽지 않게)

        BoundAssetRef<VoxelBlockCatalog> _pCatalog; ///< 게임 기능 Voxel 이 건 블록 카탈로그 — 월드가 빌린다
        PROPERTY( CustomState )
        VoxelWorld _world;
        PROPERTY( Transient )
        AutoPlayPossession _autoPlay; ///< 자동 플레이 AI 조종자(스폰한 오브젝트라 정리 목록에 든다)
        PROPERTY( Transient )
        optional<AbsolutePosition> _spawnPosition{}; ///< 판을 열 때(가운데 둘레가 올라와 있을 때) 찾아 둔 처음 자리. 멀리서 죽어도 여기로 돌아온다
        PROPERTY( Transient )
        int32 _centerChunkX; ///< 상주 범위의 가운데 청크입니다(몸이 든 청크).
        PROPERTY( Transient )
        int32 _centerChunkZ;

        PROPERTY( Category = "Island", DisplayName = "Save Island Button", Tooltip = "Player pawn button that saves the island (empty: code only)" )
        hashed_string _saveIslandButton{};
        PROPERTY( Category = "Island", DisplayName = "Load Island Button", Tooltip = "Player pawn button that loads the saved island (empty: code only)" )
        hashed_string _loadIslandButton{};
        PROPERTY( Category = "Island", DisplayName = "Next Island Slot Button", Tooltip = "Player pawn button that selects the next island slot (empty: code only)" )
        hashed_string _nextIslandSlotButton{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _islandSlot{ 0 };
        PROPERTY( Transient )
        vector<uint8> _listLoadedByte{};
        PROPERTY( Transient )
        int32 _islandSaveCount{ 0 };
        PROPERTY( Transient )
        int32 _islandLoadCount{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "Voxel.IslandRejects", Tooltip = "Island bytes refused because they do not fit this map" )
        int32        _islandRejectCount{ 0 };
        Subscription _islandReadRequest{};
        Subscription _islandWriteRequest{};
    };
} // namespace sw
