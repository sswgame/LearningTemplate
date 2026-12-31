/**
 * @file VoxelGameModeComponentDevCommands.cpp
 * @brief `VoxelGameModeComponent` 의 개발 명령과 칸을 읽는 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 블록 좌표를 손으로 읽고 대상 없이 이 씬의 디렉터를 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 *          지형에 기대지 않는 자리를 시나리오가 직접 짓게 한다 — 바꾸기는 모두 디렉터의 `applyBlockEdit` 를 지나 낙하 · 유체 · 신호가 함께 돈다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVoxelDevCommandsField{};
        template <>
        constexpr PrivateField<&VoxelGameModeComponent::_mobs> kVoxelDevCommandsField<struct VoxelMobs>{};
        template <>
        constexpr PrivateField<&VoxelPlayerComponent::_body> kVoxelDevCommandsField<struct VoxelPlayerBody>{};

        struct VoxelGameModeComponentDevCommandsInternal
        {
            static constexpr size_t  kCoordParts    = 3;
            static constexpr int32   kMaxCoord      = 1 << 16;    ///< 읽는 좌표의 상한(월드 안인지는 `applyBlockEdit` 가 본다)
            static constexpr int64   kMaxFillCells  = 32768;      ///< `voxel.fill` 한 번의 칸 수 상한
            static constexpr uint32  kDevMobSpawnID = 0x40000000; ///< 생성 감독의 번호(1 부터)와 겹치지 않는 몹 번호의 시작
            static constexpr float32 kCellCenter    = 0.5f;
            static constexpr float32 kFeetOffset    = 0.01f;

            template <typename TComponent>
            [[nodiscard]] static TComponent* findOnly( const GameObjectManager* pManager )
            {
                return pManager != nullptr ? pManager->getComponentRegistry().findUnique<TComponent>() : nullptr;
            }

            /** @brief 지형이 선 디렉터를 찾습니다. */
            [[nodiscard]] static expected<VoxelGameModeComponent*, DevCommandFailure> findDirector()
            {
                VoxelGameModeComponent* const pGameMode = findOnly<VoxelGameModeComponent>( engine::ActiveSceneUtil::findActiveObjectManager() );
                if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                    return DevCommandFailure::make( "voxel: no started voxel game mode in the active scene" );
                return pGameMode;
            }

            /** @brief @p first 자리부터 `<x> <y> <z>` 를 읽습니다. */
            [[nodiscard]] static bool readCoord( const vector<string>& listArgument, size_t first, VoxelCoord& outCoord )
            {
                const bool bPlaneRead = DevCommandRegistrySubsystem::readIntArgument( listArgument[first], 0, kMaxCoord, outCoord._x ) &&
                                        DevCommandRegistrySubsystem::readIntArgument( listArgument[first + 2], 0, kMaxCoord, outCoord._z );
                return bPlaneRead && DevCommandRegistrySubsystem::readIntArgument( listArgument[first + 1], 0, kVoxelChunkHeight - 1, outCoord._y );
            }

            /** @brief 블록 이름의 번호입니다(`air` 는 빈 칸). 카탈로그에 없으면 비어 있습니다. */
            [[nodiscard]] static optional<VoxelBlockIndex> findBlock( const VoxelWorld& world, string_view blockName )
            {
                if ( blockName == "air" )
                    return kVoxelAirBlock;
                const VoxelBlockCatalog* const pCatalog = world.getCatalog();
                return pCatalog != nullptr ? pCatalog->findBlockIndex( hashed_string( blockName ) ) : nullopt;
            }

            /** @brief 두 칸이 만드는 상자(양 끝 포함)를 한 블록으로 채웁니다. 아래에서 위로 채워 떨어지는 블록이 받침 뒤에 놓인다. */
            static DevCommandResult fillBox( const VoxelCoord& first, const VoxelCoord& last, string_view blockName )
            {
                const expected<VoxelGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const optional<VoxelBlockIndex> block = findBlock( ( *director )->getWorld(), blockName );
                if ( block.has_value() == false )
                    return DevCommandFailure::make( "voxel: no such block in the block catalog" );
                const VoxelCoord low{ MathUtil::min( first._x, last._x ), MathUtil::min( first._y, last._y ), MathUtil::min( first._z, last._z ) };
                const VoxelCoord high{ MathUtil::max( first._x, last._x ), MathUtil::max( first._y, last._y ), MathUtil::max( first._z, last._z ) };
                const int64      cellCount = static_cast<int64>( high._x - low._x + 1 ) * ( high._y - low._y + 1 ) * ( high._z - low._z + 1 );
                if ( cellCount > kMaxFillCells )
                    return DevCommandFailure::make( "voxel: the box has too many cells" );
                for ( int32 y = low._y; y <= high._y; ++y )
                {
                    for ( int32 z = low._z; z <= high._z; ++z )
                    {
                        for ( int32 x = low._x; x <= high._x; ++x )
                        {
                            if ( ( *director )->applyBlockEdit( VoxelCoord{ x, y, z }, *block ) == false )
                                return DevCommandFailure::make( "voxel: a cell is outside the loaded chunks" );
                        }
                    }
                }
                return DevCommandReply::okFormat( "voxel: wrote %# cells", static_cast<uint32>( cellCount ) );
            }

            static DevCommandResult runSet( const vector<string>& listArgument )
            {
                VoxelCoord cell{};
                if ( readCoord( listArgument, 0, cell ) == false )
                    return DevCommandFailure::invalidArguments();
                return fillBox( cell, cell, listArgument[kCoordParts] );
            }

            static DevCommandResult runFill( const vector<string>& listArgument )
            {
                VoxelCoord first{};
                VoxelCoord last{};
                if ( readCoord( listArgument, 0, first ) == false || readCoord( listArgument, kCoordParts, last ) == false )
                    return DevCommandFailure::invalidArguments();
                return fillBox( first, last, listArgument[kCoordParts * 2] );
            }

            /** @brief 칸 @p cell 의 바닥 가운데에 선 발 자리입니다. */
            static float3 computeFeet( const VoxelCoord& cell )
            {
                return float3{ static_cast<float32>( cell._x ) + kCellCenter, static_cast<float32>( cell._y ) + kFeetOffset, static_cast<float32>( cell._z ) + kCellCenter };
            }

            static DevCommandResult runMob( const vector<string>& listArgument )
            {
                VoxelCoord cell{};
                if ( readCoord( listArgument, 0, cell ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<VoxelGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                uint32 spawnID = kDevMobSpawnID;
                for ( const VoxelMob& mob : ( *director )->getMobs().getMobs() )
                {
                    if ( mob._spawnID >= spawnID )
                        spawnID = mob._spawnID + 1;
                }
                // 생성 감독이 센 수에는 들지 않는다.
                kVoxelDevCommandsField<VoxelMobs>.edit( **director ).add( spawnID, computeFeet( cell ) );
                return DevCommandReply::okFormat( "voxel: placed mob %#", spawnID );
            }

            static DevCommandResult runMove( const vector<string>& listArgument )
            {
                VoxelCoord cell{};
                if ( readCoord( listArgument, 0, cell ) == false )
                    return DevCommandFailure::invalidArguments();
                VoxelPlayerComponent* const pPlayer = findOnly<VoxelPlayerComponent>( engine::ActiveSceneUtil::findActiveObjectManager() );
                if ( pPlayer == nullptr || pPlayer->isBodyPlaced() == false )
                    return DevCommandFailure::make( "voxel: no placed player body in the active scene" );
                kVoxelDevCommandsField<VoxelPlayerBody>.edit( *pPlayer ).setPosition( computeFeet( cell ) );
                return DevCommandReply::ok( "voxel: moved the player body" );
            }

            /** @brief 몸의 눈에서 칸의 가운데를 보게 합니다. */
            static DevCommandResult runLook( const vector<string>& listArgument )
            {
                VoxelCoord cell{};
                if ( readCoord( listArgument, 0, cell ) == false )
                    return DevCommandFailure::invalidArguments();
                VoxelPlayerComponent* const pPlayer = findOnly<VoxelPlayerComponent>( engine::ActiveSceneUtil::findActiveObjectManager() );
                PawnComponent* const        pPawn   = pPlayer != nullptr ? pPlayer->getOwner().getComponent<PawnComponent>() : nullptr;
                if ( pPawn == nullptr )
                    return DevCommandFailure::make( "voxel: no player pawn in the active scene" );
                const float3 center = computeFeet( cell ) + float3{ 0.0f, kCellCenter - kFeetOffset, 0.0f };
                const float3 toCell = center - pPlayer->getBody().getEyePosition();
                pPawn->requestControlRotation( OrientationUtil::computeYaw( toCell ), OrientationUtil::computePitch( toCell ) );
                return DevCommandReply::ok( "voxel: the player looks at the cell" );
            }

            /** @brief 감시 값의 열쇠 `x,y,z` 를 읽고 지형이 선 월드를 찾습니다. */
            [[nodiscard]] static const VoxelWorld* findKeyCell( const AutomationWatchQuery& query, VoxelCoord& outCell )
            {
                vector<string>                                             listPart;
                const expected<VoxelGameModeComponent*, DevCommandFailure> director = findDirector();
                for ( const string_view part : StringUtil::split( query._key, "," ) )
                {
                    listPart.push_back( string( part ) );
                }
                if ( director.has_value() == false || listPart.size() != kCoordParts )
                    return nullptr;
                return readCoord( listPart, 0, outCell ) ? &( *director )->getWorld() : nullptr;
            }

            [[nodiscard]] static bool readBlockAt( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                VoxelCoord              cell{};
                const VoxelWorld* const pWorld = findKeyCell( query, cell );
                if ( pWorld == nullptr || pWorld->getCatalog() == nullptr )
                    return false;
                const VoxelBlockDef* const pBlock = pWorld->getCatalog()->findBlock( pWorld->getBlock( cell ) );
                outValue.setText( pBlock != nullptr ? pBlock->_id.c_str() : "air" );
                return true;
            }

            [[nodiscard]] static bool readLightAt( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                VoxelCoord              cell{};
                const VoxelWorld* const pWorld = findKeyCell( query, cell );
                if ( pWorld == nullptr )
                    return false;
                VoxelLight light;
                light.compute( *pWorld, cell._x, cell._z, 1, 1 );
                outValue.setNumber( static_cast<float64>( light.getLevel( cell._x, cell._y, cell._z ) ) );
                return true;
            }

            [[nodiscard]] static bool readBlockCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<VoxelGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return false;
                const VoxelWorld&               world = ( *director )->getWorld();
                const optional<VoxelBlockIndex> block = findBlock( world, query._key );
                if ( block.has_value() == false )
                    return false;
                int64 count = 0;
                for ( int32 chunkZ = 0; chunkZ < world.getChunkCountZ(); ++chunkZ )
                {
                    for ( int32 chunkX = 0; chunkX < world.getChunkCountX(); ++chunkX )
                    {
                        const VoxelWorld::Chunk* const pChunk = world.findChunk( chunkX, chunkZ );
                        if ( pChunk != nullptr )
                        {
                            count += ContainerUtil::countIf( pChunk->_listBlock, [&block]( const VoxelBlockIndex blockIndex )
                            { return blockIndex == *block; } );
                        }
                    }
                }
                outValue.setNumber( static_cast<float64>( count ) );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( VoxelSet, "voxel.set", "voxel.set <x> <y> <z> <block>", "Write one block (air clears it); sand, fluids and signals react as if a player had done it",
                    &VoxelGameModeComponentDevCommandsInternal::runSet );
    SW_DEV_COMMAND( VoxelFill, "voxel.fill", "voxel.fill <x> <y> <z> <x> <y> <z> <block>", "Fill the box between two cells (both ends included) with one block",
                    &VoxelGameModeComponentDevCommandsInternal::runFill );
    SW_DEV_COMMAND( VoxelMob, "voxel.mob", "voxel.mob <x> <y> <z>", "Place one night mob standing in the cell (daylight still removes it under open sky)",
                    &VoxelGameModeComponentDevCommandsInternal::runMob );
    SW_DEV_COMMAND( VoxelMove, "voxel.move", "voxel.move <x> <y> <z>", "Put the player's feet in the cell", &VoxelGameModeComponentDevCommandsInternal::runMove );
    SW_DEV_COMMAND( VoxelLook, "voxel.look", "voxel.look <x> <y> <z>", "Turn the player to look at the middle of the cell", &VoxelGameModeComponentDevCommandsInternal::runLook );

    SW_AUTOMATION_QUERY_WATCH( voxelBlockAt, "Voxel.BlockAt", "Block id of the cell key (\"x,y,z\"), air when empty", &VoxelGameModeComponentDevCommandsInternal::readBlockAt, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( voxelLightAt, "Voxel.LightAt", "Daytime light level (0 to 15) of the cell key (\"x,y,z\")", &VoxelGameModeComponentDevCommandsInternal::readLightAt, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( voxelBlockCount, "Voxel.BlockCount", "Blocks of the id key in the loaded chunks", &VoxelGameModeComponentDevCommandsInternal::readBlockCount, false, true, Simulation );
} // namespace sw
