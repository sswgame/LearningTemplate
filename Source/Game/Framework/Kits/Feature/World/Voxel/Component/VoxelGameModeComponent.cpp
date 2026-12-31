#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelTerrainRules.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        constexpr float32 kSpawnLift = 0.01f;

        constexpr StateFormatDesc kVoxelStateFormat{ "VOXL" };
        constexpr float32         kWakeHour = 6.0f; ///< 침대에서 일어나는 시각
        constexpr const utf8*     kIslandSlot[VoxelGameModeComponent::kIslandSlotCount]{ "voxel/island0", "voxel/island1", "voxel/island2" };
        constexpr LocalStoreSeal  kIslandSeal = LocalStoreSeal::None; ///< 남에게 건네는 파일이다. 읽기가 팔레트 · 범위를 검사한다

        /** @brief 고른 칸의 저장소 이름입니다. 복원한 값이 범위 밖이면 가장자리 칸을 씁니다. */
        const utf8* findIslandSlot( int32 index )
        {
            return kIslandSlot[MathUtil::clamp( index, 0, VoxelGameModeComponent::kIslandSlotCount - 1 )];
        }
    } // namespace

    VoxelGameModeComponent::VoxelGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _fluid{}
        , _fluidTimer{}
        , _signalTimer{}
        , _signal{}
        , _pSpawnTable{}
        , _mobs{}
        , _cart{}
        , _pCatalog{}
        , _world{}
        , _autoPlay{}
        , _centerChunkX{ 0 }
        , _centerChunkZ{ 0 }
    {
    }

    VoxelGameModeComponent::~VoxelGameModeComponent() = default;

    void VoxelGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "VoxelGameMode.WorldReadyWASDMove", "[Voxel] world is ready - WASD move, mouse look, Space jump, Shift sprint, LMB hold to break, RMB place, 1-9 or wheel hotbar, Esc mouse" );
    }

    void VoxelGameModeComponent::onEndPlay()
    {
        _world.releaseLand();
        GameModeComponent::onEndPlay();
    }

    void VoxelGameModeComponent::updateGame( GameSeconds frameTime )
    {
        updateIsland();
        // 상주 갱신은 몸 자리만 본다
        updateResidency();
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState != nullptr && pState->isInitialized() )
            _hourOfDay = pState->getClock().getHour();
        const VoxelPlayerComponent* const pTarget = findOn<VoxelPlayerComponent>( _player );
        if ( pTarget != nullptr && pTarget->isBodyPlaced() )
            _mobs.update( _world, pTarget->getBody().getPosition(), pTarget->isCreative() == false, VoxelLight::computeSkyLevel( _hourOfDay ), frameTime.count() );
        _cart.update( _world, _railIndex, pTarget != nullptr ? pTarget->getCartDrive() : float3{}, frameTime.count() );
        if ( _fluidTimer.updateRepeat( frameTime, _fluidStep, true ) )
            (void)_fluid.step( _world );
        if ( _signalTimer.updateRepeat( frameTime, _fluidStep, true ) )
        {
            const VoxelPlayerComponent* pPlayer = findOn<VoxelPlayerComponent>( _player );
            const float3                feet    = pPlayer != nullptr ? pPlayer->getBody().getPosition() : float3{};
            vector<VoxelCoord>          listMoved; // 피스톤이 블록을 옮긴 걸음에만 채워진다
            _signal.step( _world, VoxelCoord::fromPosition( feet ), listMoved );
            for ( const VoxelCoord& coord : listMoved )
            {
                _fluid.notifyEdit( coord ); // 옮겨진 칸의 흐름 단계를 지우고 둘레의 물을 다시 흐르게 한다
            }
        }
        SW_PROFILE_COUNT( "GT.VoxelWorld.residentChunks", _world.getResidentChunkCount() ); // 감사 K-12 전후 비교
        SW_PROFILE_COUNT( "GT.VoxelWorld.storedChunks", _world.getStoredChunkCount() );
    }

    void VoxelGameModeComponent::onViewsDespawned()
    {
        _autoPlay.reset(); // 자동 플레이 AI 오브젝트도 걷혔다 — 다음 플러시가 다시 세운다
    }

    bool VoxelGameModeComponent::hasPendingSpawn() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && _autoPlay.isStale( *pManager, findOn<PawnComponent>( _player ), isAutoPlayOn() );
    }

    bool VoxelGameModeComponent::resolveFluidBlocks()
    {
        VoxelFluid::Blocks blocks;
        const auto         resolve = [this]( const CatalogKey<VoxelBlockDef>& key, VoxelBlockIndex& outBlock )
        {
            const optional<VoxelBlockIndex> index = _pCatalog->findBlockIndex( key.key() );
            if ( index.has_value() == false )
            {
                SW_LOG_ERROR_ID( "VoxelGameMode.FluidBlockNotInCatalog", "[Voxel] fluid block '%#' is not in the block catalog", key.c_str() );
                return false;
            }
            outBlock = *index;
            return true;
        };
        if ( resolve( _terrain._waterBlock, blocks._water ) == false )
            return false;
        const bool bLavaUnresolved = _lavaBlock.empty() == false && ( resolve( _lavaBlock, blocks._lava ) == false || resolve( _lavaSolidBlock, blocks._lavaWaterResult ) == false );
        if ( bLavaUnresolved )
            return false;
        _fluid.setBlocks( blocks );
        return true;
    }

    bool VoxelGameModeComponent::applyBlockEdit( const VoxelCoord& coord, VoxelBlockIndex block )
    {
        // 바뀐 청크와 경계면에 맞닿은 이웃 청크의 판 번호는 월드가 올립니다. 뷰가 그 번호를 보고 다시 메싱합니다.
        if ( _world.setBlock( coord, block ) == false )
            return false;
        // 놓은 모래는 그 자리에서, 파낸 자리 위의 모래는 빈 곳으로 내려앉는다.
        _world.dropFallingBlocks( coord._x, coord._y, coord._z );
        _fluid.notifyEdit( coord );
        _signal.notifyEdit( _world, coord );
        return true;
    }

    bool VoxelGameModeComponent::sleepUntilMorning()
    {
        GameStateComponent* const pState    = GameStateComponent::findOnOwner( *this );
        const bool                bHasClock = pState != nullptr && pState->isInitialized();
        if ( bHasClock == false || isNight() == false )
            return false;
        pState->getClock().advanceToHour( kWakeHour );
        _hourOfDay = pState->getClock().getHour();
        return true;
    }

    void VoxelGameModeComponent::writeIsland( const VoxelWorld& world, uint32 seed, vector<uint8>& outBytes )
    {
        Archive archive;
        {
            StateIO io( archive );
            io.value( seed );
        }
        world.writeState( archive );
        outBytes = archive.releaseBytes();
    }

    bool VoxelGameModeComponent::readIsland( const vector<uint8>& bytes, uint32 seed, VoxelWorld& inoutWorld )
    {
        if ( bytes.empty() )
            return false;
        Archive archive( bytes.data(), bytes.size() );
        uint32  savedSeed = 0;
        {
            StateIO io( archive );
            io.value( savedSeed );
            if ( io.isOk() == false || savedSeed != seed )
                return false; // 바뀌지 않은 청크는 시드로 다시 만든다 — 다른 시드의 섬은 섞인다
        }
        return inoutWorld.readState( archive );
    }

    void VoxelGameModeComponent::saveIsland()
    {
        LocalStoreSubsystem* const pStore = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        if ( pStore == nullptr )
        {
            SW_LOG_WARNING_ID( "VoxelGameMode.IslandNoStore", "[Voxel] 로컬 저장이 없어 섬을 저장하지 않는다" );
            return;
        }
        vector<uint8> bytes;
        writeIsland( _world, _terrain._seed, bytes );
        LocalStoreWriteParams params{};
        params._seal        = kIslandSeal;
        _islandWriteRequest = pStore->submitWrite( findIslandSlot( _islandSlot ), std::move( bytes ), params,
                                                   SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &VoxelGameModeComponent::onIslandWritten, this ) );
    }

    void VoxelGameModeComponent::loadIsland()
    {
        LocalStoreSubsystem* const pStore = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        if ( pStore == nullptr )
        {
            SW_LOG_WARNING_ID( "VoxelGameMode.IslandNoStoreToRead", "[Voxel] 로컬 저장이 없어 섬을 읽지 않는다" );
            return;
        }
        _islandReadRequest = pStore->submitRead( findIslandSlot( _islandSlot ), kIslandSeal,
                                                 SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &VoxelGameModeComponent::onIslandRead, this ) );
    }

    void VoxelGameModeComponent::onIslandWritten( const LocalStoreCompletion& completion )
    {
        if ( completion._result == LocalStoreResult::Ok )
            ++_islandSaveCount;
        else
            SW_LOG_WARNING_ID( "VoxelGameMode.IslandSaveFailed", "[Voxel] 섬 슬롯 '%#' 을 쓰지 못했다", completion._slot.c_str() );
    }

    void VoxelGameModeComponent::onIslandRead( const LocalStoreCompletion& completion )
    {
        if ( completion._result == LocalStoreResult::Ok )
            _listLoadedByte = completion._bytes; // 월드는 다음 걸음(`updateIsland`)에서 바꾼다
        else
            SW_LOG_WARNING_ID( "VoxelGameMode.IslandMissing", "[Voxel] 섬 슬롯 '%#' 이 없거나 깨졌다", completion._slot.c_str() );
    }

    void VoxelGameModeComponent::updateIsland()
    {
        const PawnComponent* const pPawn = findOn<PawnComponent>( _player );
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( pPawn->findButton( _saveIslandButton ) ) )
            saveIsland();
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( pPawn->findButton( _loadIslandButton ) ) )
            loadIsland();
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( pPawn->findButton( _nextIslandSlotButton ) ) )
        {
            _islandSlot = computeNextIslandSlot( _islandSlot );
            SW_LOG_INFO_ID( "VoxelGameMode.IslandSlotSelected", "[Voxel] 섬 저장 칸 %# 을 골랐다", _islandSlot );
            const string text = SW_LOCALIZED_MESSAGE( "Voxel", "IslandSlot" ).addInteger( "slot", _islandSlot + 1 ).addInteger( "count", kIslandSlotCount ).str();
            (void)LocalPlayerNotificationUtil::post( pPawn->getOwner(), text, Duration::fromSeconds( 3 ), UINotificationType::Info );
        }
        if ( _listLoadedByte.empty() )
            return;
        const bool bRead = readIsland( _listLoadedByte, _terrain._seed, _world );
        _listLoadedByte.clear();
        if ( bRead == false )
        {
            ++_islandRejectCount;
            SW_LOG_WARNING_ID( "VoxelGameMode.IslandRejected", "[Voxel] 저장한 섬이 이 지도(시드 · 크기 · 블록)와 맞지 않아 그대로 둔다" );
            return;
        }
        // 흐르던 물 · 신호 · 수레 · 몹은 바뀌기 전 블록을 가리킨다(앞 섬의 몹은 새 섬의 블록 속에 남는다)
        _fluid.clear();
        _signal.setBlocks( *_pCatalog );
        _signal.collectCells( _world );
        _mobs.removeAll();
        (void)_cart.remove(); // 수레가 없으면 할 일이 없다
        VoxelPlayerComponent* const pPlayer = findOn<VoxelPlayerComponent>( _player );
        if ( pPlayer != nullptr && pPlayer->isBodyPlaced() )
            pPlayer->liftOutOfBlocks( _world );
        ++_islandLoadCount;
    }

    AbsolutePosition VoxelGameModeComponent::searchSpawnPosition() const
    {
        const optional<AbsolutePosition> ground = findOpenGround( 0, _world.getSizeX() / 2 );
        if ( ground.has_value() )
            return *ground;
        return AbsolutePosition{
            float3{ static_cast<float32>( _world.getSizeX() / 2 ) + 0.5f, static_cast<float32>( kVoxelChunkHeight ) - 2.0f, static_cast<float32>( _world.getSizeZ() / 2 ) + 0.5f }
        };
    }

    optional<AbsolutePosition> VoxelGameModeComponent::findOpenGround( int32 firstRadius, int32 endRadius ) const
    {
        // 물 아래 땅은 위가 물이라 빠진다.
        const int32 centerX = _world.getSizeX() / 2;
        const int32 centerZ = _world.getSizeZ() / 2;
        for ( int32 radius = firstRadius; radius < endRadius; ++radius )
        {
            for ( int32 dz = -radius; dz <= radius; ++dz )
            {
                for ( int32 dx = -radius; dx <= radius; ++dx )
                {
                    if ( MathUtil::max( MathUtil::abs( dx ), MathUtil::abs( dz ) ) != radius )
                        continue;
                    const int32           x            = centerX + dx;
                    const int32           z            = centerZ + dz;
                    const optional<int32> topY         = _world.findTopSolidY( x, z );
                    const bool            bOpenAirSpot = topY.has_value() && _world.getBlock( x, *topY + 1, z ) == kVoxelAirBlock;
                    if ( bOpenAirSpot )
                    {
                        return AbsolutePosition{
                            float3{ static_cast<float32>( x ) + 0.5f, static_cast<float32>( *topY + 1 ) + kSpawnLift, static_cast<float32>( z ) + 0.5f }
                        };
                    }
                }
            }
        }
        return nullopt;
    }

    void VoxelGameModeComponent::openWorldAtSpawn()
    {
        const int32 centerX = _world.getSizeX() / 2;
        const int32 centerZ = _world.getSizeZ() / 2;
        _centerChunkX       = VoxelWorld::toChunkCoord( centerX );
        _centerChunkZ       = VoxelWorld::toChunkCoord( centerZ );
        // 몸이 이 프레임에 서므로 처음 자리는 지금 정한다. 고리를 하나씩 올리며 그 안에 다 든 거리만 훑으면 전부 올린 뒤 찾은 자리와 같다.
        const int32                offsetX       = centerX % kVoxelChunkSize;
        const int32                offsetZ       = centerZ % kVoxelChunkSize;
        const int32                nearestEdge   = MathUtil::min( MathUtil::min( offsetX, offsetZ ), kVoxelChunkSize - 1 - MathUtil::max( offsetX, offsetZ ) );
        const int32                allChunkCount = _world.getChunkCountX() * _world.getChunkCountZ();
        int32                      firstRadius   = 0;
        optional<AbsolutePosition> ground;
        for ( int32 ring = 0; ring <= _residentChunkRadius && ground.has_value() == false; ++ring )
        {
            (void)_world.updateResidency( _centerChunkX, _centerChunkZ, ring, allChunkCount );
            const int32 endRadius = MathUtil::min( ring * kVoxelChunkSize + nearestEdge + 1, _world.getSizeX() / 2 );
            ground                = findOpenGround( firstRadius, endRadius );
            firstRadius           = endRadius;
        }
        _spawnPosition = ground.has_value() ? *ground : searchSpawnPosition(); // 땅이 없으면 상주 반경이 모두 올라와 있다
        _world.requestResidency( _centerChunkX, _centerChunkZ, _residentChunkRadius, getCatalogSnapshot() );
    }

    void VoxelGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kVoxelStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() && _pCatalog != nullptr )
            _world.relinkCatalog( *_pCatalog ); // 다시 읽힌 카탈로그면 새 판으로 읽는다(거절하면 베이스가 앞 판 바이트를 다시 읽는다)
        io.value( _world );
        io.value( _fluid );
        io.value( _signal );
        io.value( _mobs );
        io.value( _cart );
        io.end();
    }

    // ------------------------------------------------------------------------------
    // 지형
    // ------------------------------------------------------------------------------
    bool VoxelGameModeComponent::startGame()
    {
        if ( followBoundCatalog( _pCatalog ) == false )
            return false;
        if ( _pCatalog->getBlocks().empty() )
        {
            SW_LOG_ERROR_ID( "VoxelGameMode.BlockCatalogEmpty", "[Voxel] the block catalog lists no block - the world cannot start" );
            return false;
        }
        if ( VoxelTerrainRules::resolvePalette( *_pCatalog, _terrain ).has_value() == false )
            return false; // 없는 블록마다 오류를 남겼다
        if ( _world.initialize( _chunkCountX, _chunkCountZ, *_pCatalog ) == false )
            return false;
        // 같은 오브젝트에 판 상태가 열려 있으면 월드 발자국(블록 하나 = 땅 한 칸)을 공유 땅에서 빌린다. 판 상태가 없으면 단독으로 돈다(`LandBinding`).
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState != nullptr && pState->getLand().isInitialized() )
        {
            LandRegistry& land = pState->getLand();
            if ( MathUtil::isNearlyEqual( land.getCellSize(), 1.0f ) == false )
            {
                SW_LOG_ERROR_ID( "VoxelGameMode.LandCellSizeMismatch", "[Voxel] the shared land cell (%#) is not one block (1 m) - the world cannot claim land", land.getCellSize() );
                return false;
            }
            if ( _world.claimLand( land, land.computeCell( AbsolutePosition{
                                             float3{ 0.0f, 0.0f, 0.0f }
            } ) ) == false )
            {
                SW_LOG_ERROR_ID( "VoxelGameMode.LandTaken", "[Voxel] the %# x %# block world is outside the shared land or used by another kit - the world cannot start", _world.getSizeX(), _world.getSizeZ() );
                return false;
            }
        }
        if ( resolveFluidBlocks() == false )
            return false;
        const optional<VoxelBlockIndex> rail = _pCatalog->findBlockIndex( _railBlock.key() );
        if ( rail.has_value() == false )
        {
            SW_LOG_ERROR_ID( "VoxelGameMode.RailBlockNotInCatalog", "[Voxel] rail block '%#' is not in the block catalog", _railBlock.c_str() );
            return false;
        }
        _railIndex = *rail;
        _cart.initialize( _cartRules );
        _fluid.clear();
        _signal.clear();
        _signal.setBlocks( *_pCatalog );
        // 지형은 청크를 올릴 때 생성한다(생성 훅).
        _world.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( _terrain ) );
        openWorldAtSpawn();
        SW_LOG_INFO_ID( "VoxelGameMode.TerrainXXHeights", "[Voxel] terrain %# x %# x %# - %# chunks resident within %# of chunk (%#, %#)", _world.getSizeX(), _world.getSizeY(),
                        _world.getSizeZ(), _world.getResidentChunkCount(), _residentChunkRadius, _centerChunkX, _centerChunkZ );
        _pSpawnTable = _mobSpawns.load().snapshot();
        if ( _pSpawnTable == nullptr )
        {
            SW_LOG_ERROR_ID( "VoxelGameMode.MobSpawnTableNotLoaded", "[Voxel] mob spawn table '%#' did not load", _mobSpawns.path() );
            return false;
        }
        _mobs.initialize( *_pSpawnTable, _mobRules, _terrain._seed );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 청크 상주와 플러시(틱 뒤 게임 스레드)
    // ------------------------------------------------------------------------------
    void VoxelGameModeComponent::onFlush( GameObjectManager& manager, bool /*bRespawnViews*/ )
    {
        // 스폰하는 것은 자동 플레이 조종자뿐이고 폰을 쥔 조종자로 안다
        PawnComponent* const pPawn = findOn<PawnComponent>( _player );
        if ( _autoPlay.isStale( manager, pPawn, isAutoPlayOn() ) == false )
            return;
        // 조종자와 그 행동 트리는 프리팹 데이터다. 오브젝트 이름(`VoxelAutoPlay`)은 시나리오가 본다. 한 번에 하나라 열쇠 하나다.
        (void)_autoPlay.sync( manager, *pPawn, isAutoPlayOn(), [this, &manager]
        { return spawnPrefab( manager, _autoPlayPrefab.path(), SpawnedChildKey::make( 0, 0 ), "VoxelAutoPlay" ); } );
    }

    void VoxelGameModeComponent::updateResidency()
    {
        // 몸을 놓기 전에는 처음 올린 월드 가운데 둘레를 그대로 둔다. 상주 반경은 몸 · 광선이 닿는 거리보다 넓다(씬 데이터, 최소 2).
        const VoxelPlayerComponent* pPlayer = findOn<VoxelPlayerComponent>( _player );
        if ( pPlayer != nullptr && pPlayer->isBodyPlaced() )
        {
            const float3& position = pPlayer->getBody().getPosition();
            _centerChunkX          = VoxelWorld::toChunkCoord( GridTopology::floorToCoordinate( position._x ) );
            _centerChunkZ          = VoxelWorld::toChunkCoord( GridTopology::floorToCoordinate( position._z ) );
        }
        (void)_world.updateResidency( _centerChunkX, _centerChunkZ, _residentChunkRadius, _chunkLoadsPerFrame ); // 바뀐 수는 쓰지 않는다 — 뷰는 올라온 청크를 직접 본다
    }

    void VoxelGameModeComponent::logStatus() const
    {
        const VoxelPlayerComponent* pPlayer = findOn<VoxelPlayerComponent>( _player );
        if ( pPlayer == nullptr )
            return;
        const VoxelBody&     body = pPlayer->getBody();
        const InventorySlot& hand = pPlayer->getSurvival().getSelectedSlot();
        SW_LOG_INFO_ID( "VoxelGameMode.BrokenPlacedHandX", "[Voxel] at (%#, %#, %#)%#%# · broken %# · placed %# · hand %# x%#", static_cast<int32>( body.getPosition()._x ), static_cast<int32>( body.getPosition()._y ),
                        static_cast<int32>( body.getPosition()._z ), body.isOnGround() ? " on ground" : "", body.isInWater() ? " swimming" : "", pPlayer->getBrokenCount(),
                        pPlayer->getPlacedCount(), hand._itemID.c_str(), hand._count );
    }
} // namespace sw
