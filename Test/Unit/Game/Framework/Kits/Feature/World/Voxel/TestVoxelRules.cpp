#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlueprint.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBody.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelMob.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRailCart.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelFluid.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRayHit.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSignal.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSurvivalState.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelTerrainRules.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalogTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/World/Voxel/VoxelWorldTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestVoxelRules )

using namespace sw;

namespace
{
    /** @struct VoxelGameModeComponentTestAccess @brief `VoxelGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelGameModeComponentTestAccess
    {
        static constexpr const utf8* kComputeNextIslandSlot = "computeNextIslandSlot";
        static constexpr const utf8* kWriteIsland = "writeIsland";
        static constexpr const utf8* kReadIsland = "readIsland";

        static int32 computeNextIslandSlot( int32 slot ) { return test::ReflectedMethod<int32( int32 )>::callStatic<VoxelGameModeComponent>( kComputeNextIslandSlot, slot ); }
        static void  writeIsland( const VoxelWorld& world, uint32 seed, vector<uint8>& outBytes ) { test::ReflectedMethod<void( const VoxelWorld&, uint32, vector<uint8>& )>::callStatic<VoxelGameModeComponent>( kWriteIsland, world, seed, outBytes ); }
        static bool  readIsland( const vector<uint8>& bytes, uint32 seed, VoxelWorld& inoutWorld ) { return test::ReflectedMethod<bool( const vector<uint8>&, uint32, VoxelWorld& )>::callStatic<VoxelGameModeComponent>( kReadIsland, bytes, seed, inoutWorld ); }
    };

    /** @struct VoxelTerrainRulesTestAccess @brief `VoxelTerrainRules` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelTerrainRulesTestAccess
    {
        static constexpr const utf8* kComputeCaveSpan = "computeCaveSpan";
        static constexpr const utf8* kFillChunk = "fillChunk";

        static int2               computeCaveSpan( int32 x, int32 z, int32 surfaceHeight, const VoxelTerrainRules& settings ) { return test::ReflectedMethod<int2( int32, int32, int32, const VoxelTerrainRules& )>::callStatic<VoxelTerrainRules>( kComputeCaveSpan, x, z, surfaceHeight, settings ); }
        static VoxelTerrainReport fillChunk( const VoxelWorld& world, const VoxelTerrainRules& settings, int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outListBlock ) { return test::ReflectedMethod<VoxelTerrainReport( const VoxelWorld&, const VoxelTerrainRules&, int32, int32, vector<VoxelBlockIndex>& )>::callStatic<VoxelTerrainRules>( kFillChunk, world, settings, chunkX, chunkZ, outListBlock ); }
    };

    /** @struct VoxelFluidTestAccess @brief `VoxelFluid` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelFluidTestAccess
    {
        static constexpr const utf8* kGetLevel = "getLevel";

        static uint8 getLevel( const VoxelFluid& self, const VoxelCoord& coord ) { return test::ReflectedMethod<uint8( const VoxelCoord& )>::call( self, kGetLevel, coord ); }
    };

    constexpr const utf8* kBodyVelocityField = "_velocity"; ///< `VoxelBody` 의 `PROPERTY( NoSave )` 칸
    constexpr const utf8* kBodySettingsField = "_settings"; ///< 같은 형식의 `PROPERTY( NoSave )` 칸

    const float3& getVelocity( const VoxelBody& body )
    {
        return test::ReflectedFieldRead::readReference<float3>( body, kBodyVelocityField );
    }
    const VoxelBodySettings& getSettings( const VoxelBody& body )
    {
        return test::ReflectedFieldRead::readReference<VoxelBodySettings>( body, kBodySettingsField );
    }

    /** @brief 올라온 청크에서 @p block 의 수를 셉니다(올라오지 않은 청크는 공기로 읽힌다). */
    uint32 countWorldBlocks( const VoxelWorld& world, VoxelBlockIndex block )
    {
        uint32 count = 0;
        for ( int32 z = 0; z < world.getSizeZ(); ++z )
        {
            for ( int32 y = 0; y < world.getSizeY(); ++y )
            {
                for ( int32 x = 0; x < world.getSizeX(); ++x )
                {
                    if ( world.getBlock( x, y, z ) == block )
                        ++count;
                }
            }
        }
        return count;
    }

    /** @brief 돌 · 물 · 유리 카탈로그와 2 x 2 청크 월드입니다(공기 생성 훅으로 모든 청크가 올라와 있다). 돌 바닥을 깔 수 있습니다. */
    struct VoxelFixture
    {
        VoxelBlockCatalog _catalog;
        VoxelWorld        _world;
        VoxelBlockIndex   _stone{ kVoxelAirBlock };
        VoxelBlockIndex   _water{ kVoxelAirBlock };
        VoxelBlockIndex   _glass{ kVoxelAirBlock };

        VoxelFixture()
            : _stone{ addBlock( "stone", true, true ) }
        {
            _water = tryAddBlock( "water", false, false, false ).value(); // 물은 부수지 못해 광선이 지나간다
            _glass = addBlock( "glass", true, false );
            SW_REQUIRE_TRUE( _world.initialize( 2, 2, _catalog ) );
            loadAll( _world );
        }

        /** @brief 공기 생성 훅을 걸고(저장본이 없는 청크는 공기) 모든 청크를 올립니다. */
        static void loadAll( VoxelWorld& world )
        {
            world.setChunkGenerator( []( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& ) {} );
            const int32 chunkCount = world.getChunkCountX() * world.getChunkCountZ();
            SW_REQUIRE_TRUE( world.updateResidency( 0, 0, MathUtil::max( world.getChunkCountX(), world.getChunkCountZ() ), chunkCount ) == static_cast<uint32>( chunkCount ) );
        }

        /** @brief 블록을 넣습니다. 넣지 못하면 멈춘다(픽스처 준비는 성공해야 한다). */
        VoxelBlockIndex addBlock( const utf8* pID, bool bSolid, bool bOpaque ) { return tryAddBlock( pID, bSolid, bOpaque ).value(); }

        expected<VoxelBlockIndex> tryAddBlock( const utf8* pID, bool bSolid, bool bOpaque, bool bBreakable = true )
        {
            VoxelBlockDef block;
            block._id      = hashed_string( pID );
            block._name    = pID;
            block._bSolid  = bSolid;
            block._bOpaque    = bOpaque;
            block._bBreakable = bBreakable;
            return VoxelBlockCatalogTestAccess::addBlock( _catalog, block );
        }

        void layFloor( int32 y )
        {
            for ( int32 z = 0; z < _world.getSizeZ(); ++z )
            {
                for ( int32 x = 0; x < _world.getSizeX(); ++x )
                {
                    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( _world, x, y, z, _stone ) );
                }
            }
        }

        /** @brief 2 x 2 청크의 판 번호입니다 — 바뀜을 앞뒤로 견준다. */
        struct ChunkRevisionSnapshot
        {
            uint32 _arrRevision[2][2]{};

            explicit ChunkRevisionSnapshot( const VoxelWorld& world )
            {
                for ( int32 z = 0; z < 2; ++z )
                {
                    for ( int32 x = 0; x < 2; ++x )
                    {
                        _arrRevision[z][x] = world.findChunk( x, z )->_revision;
                    }
                }
            }

            /** @brief 찍은 뒤 청크 ( @p x, @p z ) 가 새 판이 됐으면 true 입니다. */
            bool hasChanged( const VoxelWorld& world, int32 x, int32 z ) const { return world.findChunk( x, z )->_revision > _arrRevision[z][x]; }
        };

        /** @brief 세이브에서 첫 청크의 첫 구간이 시작하는 바이트 자리입니다. 머리 · 청크 수 · 팔레트 · 실린 청크 수 · 첫 청크 좌표를 같은 칸 함수로 써서 잰다. */
        static size_t measureRunsOffset( const VoxelWorld& world )
        {
            Archive               prefix;
            StateIO               io( prefix );
            int32                 chunkCountX = world.getChunkCountX();
            int32                 chunkCountZ = world.getChunkCountZ();
            vector<hashed_string> listPaletteID;
            for ( const VoxelBlockDef& block : world.getCatalog()->getBlocks() )
            {
                listPaletteID.push_back( block._id );
            }
            io.header( VoxelWorld::kStateFormat );
            io.value( chunkCountX );
            io.value( chunkCountZ );
            io.list( listPaletteID );
            uint32 savedChunkCount = 1;
            int32  firstChunkX     = 0;
            int32  firstChunkZ     = 0;
            io.value( savedChunkCount );
            io.value( firstChunkX );
            io.value( firstChunkZ );
            return prefix.getSize();
        }

        static vector<uint8> save( const VoxelWorld& world )
        {
            return StateBytesTestUtil::computeStateBytes( world );
        }
    };

    /** @brief 씬 데이터(`island.scene.xml`)와 같은 지형 설정입니다(코드에는 기본값이 없다 — 눈은 맨 위보다 높게 두고 광석은 테스트가 더한다). */
    struct VoxelTerrainTestUtil
    {
        /** @brief 픽스처(돌 · 물 · 유리)에 지형이 부르는 나머지 블록을 싣습니다. 지형은 설정의 블록이 모두 있어야 생성한다(`resolvePalette`). */
        static void addTerrainBlocks( VoxelFixture& fixture )
        {
            for ( const utf8* pID : { "grass", "dirt", "sand", "bedrock", "log", "snow" } )
            {
                (void)fixture.addBlock( pID, true, true );
            }
            (void)fixture.addBlock( "leaves", true, false );
        }

        static VoxelBlockIndex findBlock( const VoxelFixture& fixture, const utf8* pID ) { return fixture._catalog.findBlockIndex( hashed_string( pID ) ).value(); }

        static VoxelTerrainRules makeSettings()
        {
            VoxelTerrainRules settings;
            settings._seed            = 1337u;
            settings._baseHeight      = 18;
            settings._heightAmplitude = 18;
            settings._waterLevel      = 20;
            settings._dirtDepth       = 3;
            settings._noiseScale      = 1.0f / 48.0f;
            settings._octaveCount     = 4;
            settings._treeChance      = 0.012f;
            settings._grassBlock      = CatalogKey<VoxelBlockDef>{ hashed_string( "grass" ) };
            settings._dirtBlock       = CatalogKey<VoxelBlockDef>{ hashed_string( "dirt" ) };
            settings._stoneBlock      = CatalogKey<VoxelBlockDef>{ hashed_string( "stone" ) };
            settings._sandBlock       = CatalogKey<VoxelBlockDef>{ hashed_string( "sand" ) };
            settings._waterBlock      = CatalogKey<VoxelBlockDef>{ hashed_string( "water" ) };
            settings._bedrockBlock    = CatalogKey<VoxelBlockDef>{ hashed_string( "bedrock" ) };
            settings._logBlock        = CatalogKey<VoxelBlockDef>{ hashed_string( "log" ) };
            settings._leavesBlock     = CatalogKey<VoxelBlockDef>{ hashed_string( "leaves" ) };
            settings._snowBlock       = CatalogKey<VoxelBlockDef>{ hashed_string( "snow" ) };
            settings._snowHeight      = kVoxelChunkHeight;
            return settings;
        }
    };

    /** @brief 몸을 @p seconds 동안 1/60 초씩 움직입니다. */
    struct VoxelBodyTestUtil
    {
        /** @brief 씬 데이터(`island.scene.xml`)와 같은 크기 · 움직임의 몸입니다(코드에는 기본값이 없다). */
        static VoxelBody makeBody()
        {
            VoxelBody body;
            body.setSettings( makeSettings() );
            return body;
        }

        static VoxelBodySettings makeSettings()
        {
            VoxelBodySettings settings;
            settings._halfWidth          = 0.3f;
            settings._height             = 1.8f;
            settings._eyeHeight          = 1.62f;
            settings._gravity            = 28.0f;
            settings._jumpSpeed          = 8.4f;
            settings._walkSpeed          = 4.3f;
            settings._sprintSpeed        = 5.6f;
            settings._maxFallSpeed       = 50.0f;
            settings._groundAcceleration = 40.0f;
            settings._airAcceleration    = 10.0f;
            settings._swimSpeed          = 3.0f;
            settings._maxStep            = Duration::fromSeconds( 1.0 / 120.0 );
            return settings;
        }

        static void run( VoxelBody& body, const VoxelWorld& world, const float3& wish, bool bJump, float32 seconds )
        {
            constexpr float32 kFrame = 1.0f / 60.0f;
            for ( int32 frameIndex = 0; static_cast<float32>( frameIndex ) * kFrame < seconds; ++frameIndex )
            {
                body.step( world, wish, bJump, false, kFrame );
            }
        }
    };

    constexpr const utf8* kSurvivalItemXML = R"(<ItemCatalog>
  <Item id="stone" maxStack="64"/><Item id="cobblestone" maxStack="64"/><Item id="log" maxStack="64"/><Item id="planks" maxStack="64"/>
  <Item id="ore" maxStack="64"/><Item id="ingot" maxStack="64"/><Item id="apple" category="Food" maxStack="64"/>
  <Item id="pick" category="Pickaxe" slot="Tool" durability="2" maxStack="1" enhance="tool"><Stats tier="2" speed="4"/></Item>
  <EnhanceTable id="tool"><Level success="1"><Stats speed="4"/><Material item="ingot" count="1"/></Level></EnhanceTable>
</ItemCatalog>)";

    constexpr const utf8* kSurvivalRecipeXML = R"(<RecipeCatalog>
  <Recipe id="planks" known="true"><In item="log" count="1"/><Out item="planks" count="4"/></Recipe>
  <Recipe id="ingot" station="furnace" time="2" known="true"><In item="ore" count="1"/><Out item="ingot" count="1"/></Recipe>
</RecipeCatalog>)";

    constexpr const utf8* kSurvivalNeedXML = R"(<NeedCatalog>
  <Need id="health" max="20" rate="0.25" recoveryDelayUnits="8"/>
  <Need id="hunger" max="20" rate="-1"><Stage id="starving" from="0" to="0.01"><Drift need="health" rate="-1"/></Stage></Need>
  <Action id="apple"><Change need="hunger" amount="4"/></Action>
</NeedCatalog>)";

    struct VoxelSurvivalFixture
    {
        ItemCatalog   _items;
        RecipeCatalog _recipes;
        NeedCatalog   _needs;
        VoxelSurvivalState _survival;

        VoxelSurvivalFixture()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kSurvivalItemXML, "VoxelSurvivalTest" ) );
            SW_REQUIRE_TRUE( _recipes.loadFromDetachedText( kSurvivalRecipeXML, "VoxelSurvivalTest" ) );
            SW_REQUIRE_TRUE( _needs.loadFromDetachedText( kSurvivalNeedXML, "VoxelSurvivalTest" ) );
            _survival.initialize( _items, _recipes, _needs );
        }
    };

    struct VoxelRailCartTestUtil
    {
        static VoxelRailCartRules makeRules()
        {
            VoxelRailCartRules rules;
            rules._maxSpeed          = 8.0f;
            rules._pushAcceleration  = 4.0f;
            rules._friction          = 0.5f;
            rules._slopeAcceleration = 3.0f;
            return rules;
        }

        static bool isAt( const VoxelRailCart& cart, const float3& position ) { return ( cart.getPosition() - position ).getLength() < 0.001f; }
    };
} // namespace

// ---- 카탈로그 ----

// 모르는 id 는 공기(0)가 아니라 비어 있다 — 공기를 가짜 정상 값으로 쓰지 못하게.
SW_TEST_CASE( VoxelBlockCatalogTest, UnknownIDFindsNothing )
{
    VoxelFixture fixture;
    SW_EXPECT_FALSE( fixture._catalog.findBlockIndex( hashed_string( "nothing" ) ).has_value() );
    SW_EXPECT_FALSE( fixture._catalog.findBlockIndex( hashed_string{} ).has_value() );
}

// 번호 0 은 공기다. 번호는 저장되므로 겹친 id 가 앞 블록의 번호를 바꾸면 안 된다.
SW_TEST_CASE( VoxelBlockCatalogTest, IndexStartsAfterAirAndDuplicateIsRefused )
{
    VoxelFixture fixture;
    SW_EXPECT_EQUAL( 1, static_cast<int32>( fixture._stone ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( fixture._water ) );
    SW_EXPECT_TRUE( fixture._catalog.findBlockIndex( hashed_string( "glass" ) ).value() == fixture._glass );

    SW_EXPECT_FALSE( fixture.tryAddBlock( "stone", false, false ).has_value() ); // 겹친 id 는 공기 0 이 아니라 비어 있다
    SW_EXPECT_TRUE( fixture._catalog.isSolid( fixture._stone ) );
    SW_EXPECT_FALSE( fixture._catalog.isSolid( fixture._water ) );
    SW_EXPECT_FALSE( fixture._catalog.isOpaque( fixture._glass ) );
}

/** @brief [VoxelBlockCatalogTest] 얻는 블록(`drop`)은 같은 카탈로그의 블록이어야 한다 — 참조 표가 읽기를 막는다(쿠킹도 같은 표로 실패한다) */
SW_TEST_CASE( VoxelBlockCatalogTest, UnknownDropFailsTheLoad )
{
    VoxelBlockCatalog known;
    SW_EXPECT_TRUE( known.loadFromDetachedText( R"(<VoxelBlockCatalog><Block id="grass" name="Grass" tile="0" drop="dirt"/><Block id="dirt" name="Dirt" tile="2"/></VoxelBlockCatalog>)", "known" ) );
    VoxelBlockCatalog unknown;
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( unknown.loadFromDetachedText( R"(<VoxelBlockCatalog><Block id="grass" name="Grass" tile="0" drop="dirt"/></VoxelBlockCatalog>)", "unknown" ) );
}

// 블록 머티리얼의 아틀라스 칸(_atlasGrid)은 카탈로그를 따라야 한다 — 메셔는 카탈로그 열 수로 타일 칸 UV 를 싣고 셰이더는 머티리얼 값으로 푼다.
// 검사는 월드당 한 번: 머티리얼이 준비되기 전에는 그리지 않고, 다르면 오류 한 줄 뒤 계속 그리지 않는다(맞춰 쓰지 않는다).
SW_TEST_CASE( VoxelBlockCatalogTest, MaterialAtlasGridMustMatchTheCatalog )
{
    VoxelFixture                   fixture;
    const VoxelBlockCatalogRootDef rootDefaults{}; // 틀의 카탈로그는 루트 속성을 적지 않아 기본값이다
    const float4                   catalogGrid{ static_cast<float32>( rootDefaults._atlasColumns ), static_cast<float32>( rootDefaults._atlasRows ), static_cast<float32>( rootDefaults._tileTexels ), 0.0f };
    const float4                   otherGrid{ catalogGrid._x + 1.0f, catalogGrid._y, catalogGrid._z, 0.0f };

    VoxelAtlasGridValidation same;
    SW_EXPECT_FALSE( same.update( fixture._catalog, false, nullptr, nullptr, "same.material" ) ); // 준비 전 — 견주지 않고 그리지 않는다
    SW_EXPECT_TRUE( same.isPending() );
    SW_EXPECT_TRUE( same.update( fixture._catalog, true, &catalogGrid, &catalogGrid, "same.material" ) );

    SW_EXPECT_LOG( "VoxelBlockCatalog.AtlasGridMismatch" ); // 한 줄 — 아래에서 거듭 불러도 다시 견주지 않는다
    VoxelAtlasGridValidation other;
    SW_EXPECT_FALSE( other.update( fixture._catalog, true, &otherGrid, &otherGrid, "other.material" ) );
    SW_EXPECT_FALSE( other.update( fixture._catalog, true, &catalogGrid, &catalogGrid, "other.material" ) );
    SW_EXPECT_FALSE( other.isPending() );

    VoxelAtlasGridValidation missing; // 머티리얼에 칸이 없으면 다른 것이다
    SW_EXPECT_FALSE( missing.update( fixture._catalog, true, &catalogGrid, nullptr, "missing.material" ) );
}

// ---- 월드 ----

SW_TEST_CASE( VoxelWorldTest, OutsideReadsAirAndRefusesWrites )
{
    VoxelFixture fixture;
    SW_EXPECT_EQUAL( 32, fixture._world.getSizeX() );
    SW_EXPECT_TRUE( fixture._world.getBlock( -1, 0, 0 ) == kVoxelAirBlock );
    SW_EXPECT_FALSE( VoxelWorldTestAccess::setBlock( fixture._world, 32, 0, 0, fixture._stone ) );
    SW_EXPECT_FALSE( VoxelWorldTestAccess::setBlock( fixture._world, 0, kVoxelChunkHeight, 0, fixture._stone ) );
    SW_EXPECT_FALSE( fixture._world.isSolid( 5, -1, 5 ) ); // 월드 밖은 어느 쪽이든 비었다
    SW_EXPECT_FALSE( fixture._world.isSolid( -1, 5, 5 ) );
    SW_EXPECT_FALSE( fixture._world.isSolid( 5, 100, 5 ) ); // 위도 비었다
    SW_EXPECT_FALSE( fixture._world.findTopSolidY( 5, 5 ).has_value() );

    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 3, 5, fixture._stone ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 7, 5, fixture._water ) ); // 물은 단단하지 않다
    SW_EXPECT_TRUE( fixture._world.findTopSolidY( 5, 5 ) == 3 );
    SW_EXPECT_EQUAL( uint32( 1 ), countWorldBlocks( fixture._world, fixture._water ) );
}

SW_TEST_CASE( VoxelWorldTest, FallingBlocksSettleThroughAirAndWater )
{
    VoxelFixture  fixture;
    VoxelBlockDef sandDef;
    sandDef._id                = hashed_string( "sand" );
    sandDef._name              = "sand";
    sandDef._bFalls            = true;
    const VoxelBlockIndex sand = VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, sandDef ).value();
    fixture.layFloor( 0 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 2, 5, fixture._water ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 4, 5, sand ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 5, 5, sand ) );

    SW_EXPECT_EQUAL( uint32( 2 ), fixture._world.dropFallingBlocks( 5, 4, 5 ) );
    SW_EXPECT_TRUE( fixture._world.getBlock( 5, 1, 5 ) == sand );
    SW_EXPECT_TRUE( fixture._world.getBlock( 5, 2, 5 ) == sand );
    SW_EXPECT_TRUE( fixture._world.getBlock( 5, 4, 5 ) == kVoxelAirBlock );
    SW_EXPECT_TRUE( fixture._world.getBlock( 5, 5, 5 ) == kVoxelAirBlock );
    // 다시 불러도 움직일 것이 없다.
    SW_EXPECT_EQUAL( uint32( 0 ), fixture._world.dropFallingBlocks( 5, 1, 5 ) );
}

SW_TEST_CASE( VoxelWorldTest, BoundaryBlockAlsoAdvancesItsNeighborRevision )
{
    VoxelFixture                              fixture;
    const VoxelFixture::ChunkRevisionSnapshot loaded( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 0, 5, fixture._stone ) );
    // 광량이 청크를 넘어 번지므로 둘레 여덟 청크의 판도 오른다(VoxelWorld::setBlock).
    SW_EXPECT_TRUE( loaded.hasChanged( fixture._world, 0, 0 ) );
    SW_EXPECT_TRUE( loaded.hasChanged( fixture._world, 1, 0 ) );
    SW_EXPECT_TRUE( loaded.hasChanged( fixture._world, 0, 1 ) );
    SW_EXPECT_TRUE( loaded.hasChanged( fixture._world, 1, 1 ) );

    const VoxelFixture::ChunkRevisionSnapshot same( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 0, 5, fixture._stone ) ); // 같은 값은 판을 올리지 않는다
    SW_EXPECT_FALSE( same.hasChanged( fixture._world, 0, 0 ) );
    SW_EXPECT_FALSE( same.hasChanged( fixture._world, 1, 0 ) );
}

// 가림 · 발광이 그대로인 편집(공기 ↔ 물)은 빛이 번지지 않으니 제 청크와, 가장자리 칸이면 맞닿은 이웃만 다시 메싱한다.
SW_TEST_CASE( VoxelWorldTest, EditThatKeepsTheLightAdvancesOnlyTouchingChunks )
{
    VoxelFixture                              fixture;
    const VoxelFixture::ChunkRevisionSnapshot inner( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 1, 5, fixture._water ) );
    SW_EXPECT_TRUE( inner.hasChanged( fixture._world, 0, 0 ) );
    SW_EXPECT_FALSE( inner.hasChanged( fixture._world, 1, 0 ) );
    SW_EXPECT_FALSE( inner.hasChanged( fixture._world, 0, 1 ) );
    SW_EXPECT_FALSE( inner.hasChanged( fixture._world, 1, 1 ) );

    const VoxelFixture::ChunkRevisionSnapshot edge( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 15, 1, 5, fixture._water ) ); // 청크 (1, 0) 과 맞닿은 칸
    SW_EXPECT_TRUE( edge.hasChanged( fixture._world, 0, 0 ) );
    SW_EXPECT_TRUE( edge.hasChanged( fixture._world, 1, 0 ) );
    SW_EXPECT_FALSE( edge.hasChanged( fixture._world, 0, 1 ) );
    SW_EXPECT_FALSE( edge.hasChanged( fixture._world, 1, 1 ) );

    const VoxelFixture::ChunkRevisionSnapshot corner( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 15, 1, 15, fixture._water ) ); // 모서리 칸은 대각선 이웃의 꼭짓점 그늘에도 닿는다
    SW_EXPECT_TRUE( corner.hasChanged( fixture._world, 1, 0 ) );
    SW_EXPECT_TRUE( corner.hasChanged( fixture._world, 0, 1 ) );
    SW_EXPECT_TRUE( corner.hasChanged( fixture._world, 1, 1 ) );

    const VoxelFixture::ChunkRevisionSnapshot opaque( fixture._world );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 1, 5, fixture._stone ) ); // 가림이 바뀌면 둘레 청크의 광량이 바뀐다
    SW_EXPECT_TRUE( opaque.hasChanged( fixture._world, 1, 1 ) );
}

// 내렸다 다시 올리거나 월드를 다시 연 청크는 앞 판의 번호를 되풀이하지 않는다 — 뷰가 옛 메시를 같은 판으로 보지 않게.
SW_TEST_CASE( VoxelWorldTest, RevisionIsNeverReused )
{
    VoxelFixture                              fixture;
    const VoxelFixture::ChunkRevisionSnapshot loaded( fixture._world );
    VoxelWorldTestAccess::unloadChunk( fixture._world, 0, 0 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::loadChunk( fixture._world, 0, 0 ) );
    SW_EXPECT_TRUE( loaded.hasChanged( fixture._world, 0, 0 ) );

    const VoxelFixture::ChunkRevisionSnapshot reloaded( fixture._world );
    SW_REQUIRE_TRUE( fixture._world.initialize( 2, 2, fixture._catalog ) );
    VoxelFixture::loadAll( fixture._world );
    SW_EXPECT_TRUE( reloaded.hasChanged( fixture._world, 1, 1 ) );
}

SW_TEST_CASE( VoxelWorldTest, RefusesEmptyWorld )
{
    SW_EXPECT_LOG( "VoxelWorld.VoxelWorldRefusedChunkCounts" );
    const VoxelBlockCatalog catalog;
    VoxelWorld              world;
    SW_EXPECT_FALSE( world.initialize( 0, 1, catalog ) );
}

SW_TEST_CASE( VoxelWorldTest, StateRoundTripsAndBumpsRevisions )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 20, 9, 20, fixture._glass ) );
    const vector<uint8> savedBytes = VoxelFixture::save( fixture._world );

    VoxelFixture                              restored;
    const VoxelFixture::ChunkRevisionSnapshot before( restored._world );
    Archive                                   reading( savedBytes.data(), savedBytes.size() );
    SW_REQUIRE_TRUE( restored._world.readState( reading ) );
    SW_EXPECT_TRUE( restored._world.getBlock( 20, 9, 20 ) == restored._glass );
    SW_EXPECT_EQUAL( uint32( 32 * 32 ), countWorldBlocks( restored._world, restored._stone ) );
    SW_EXPECT_TRUE( before.hasChanged( restored._world, 1, 1 ) ); // 이미 만든 메시가 낡은 것이 된다
    SW_EXPECT_TRUE( VoxelFixture::save( restored._world ) == savedBytes );
}

SW_TEST_CASE( VoxelWorldTest, IslandBytesLoadOnlyOnTheSameSeed )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 20, 9, 20, fixture._glass ) );
    vector<uint8> bytes;
    VoxelGameModeComponentTestAccess::writeIsland( fixture._world, 7, bytes );

    VoxelFixture restored;
    SW_EXPECT_FALSE( VoxelGameModeComponentTestAccess::readIsland( bytes, 8, restored._world ) );
    SW_EXPECT_TRUE( restored._world.getBlock( 20, 9, 20 ) == kVoxelAirBlock );
    SW_REQUIRE_TRUE( VoxelGameModeComponentTestAccess::readIsland( bytes, 7, restored._world ) );
    SW_EXPECT_TRUE( restored._world.getBlock( 20, 9, 20 ) == restored._glass );
}

// 온라인으로 받은 섬은 남이 만든 바이트다. 어느 길이에서 잘렸든, 시드 뒤가 다른 형식의 바이트든 거절하고 월드를 그대로 둔다(구간 · 팔레트 · 청크 좌표는 `CraftedStateLeavesTheWorldAlone`).
SW_TEST_CASE( VoxelWorldTest, BrokenIslandBytesAreRefused )
{
    constexpr uint32 kSeed = 7;
    VoxelFixture     fixture;
    fixture.layFloor( 2 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 20, 9, 20, fixture._glass ) );
    vector<uint8> bytes;
    VoxelGameModeComponentTestAccess::writeIsland( fixture._world, kSeed, bytes );

    VoxelFixture target;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( target._world, 2, 2, 2, target._stone ) );
    const vector<uint8> beforeBytes = VoxelFixture::save( target._world );
    for ( size_t size = 0; size < bytes.size(); ++size )
    {
        const vector<uint8> truncatedBytes( bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>( size ) );
        SW_EXPECT_FALSE( VoxelGameModeComponentTestAccess::readIsland( truncatedBytes, kSeed, target._world ) );
    }

    // 멀쩡한 섬 뒤에 다른 바이트를 붙였다
    vector<uint8> trailingBytes = bytes;
    trailingBytes.push_back( uint8( 0 ) );
    SW_EXPECT_FALSE( VoxelGameModeComponentTestAccess::readIsland( trailingBytes, kSeed, target._world ) );

    // 시드는 맞지만 그 뒤가 섬 상태가 아니다(다른 파일을 올렸다)
    SW_EXPECT_LOG( "StateIO.HeaderTagMismatch" );
    vector<uint8> foreignList( bytes.size(), uint8( 0xA5 ) );
    Memory::copy( foreignList.data(), bytes.data(), sizeof( uint32 ) );
    SW_EXPECT_FALSE( VoxelGameModeComponentTestAccess::readIsland( foreignList, kSeed, target._world ) );

    SW_EXPECT_TRUE( VoxelFixture::save( target._world ) == beforeBytes ); // 거절은 월드를 바꾸지 않는다
    SW_REQUIRE_TRUE( VoxelGameModeComponentTestAccess::readIsland( bytes, kSeed, target._world ) );
    SW_EXPECT_TRUE( target._world.getBlock( 20, 9, 20 ) == target._glass );
}

SW_TEST_CASE( VoxelWorldTest, IslandSlotsCycleBackToTheFirst )
{
    SW_EXPECT_EQUAL( VoxelGameModeComponentTestAccess::computeNextIslandSlot( 0 ), 1 );
    SW_EXPECT_EQUAL( VoxelGameModeComponentTestAccess::computeNextIslandSlot( VoxelGameModeComponent::kIslandSlotCount - 1 ), 0 );
}

SW_TEST_CASE( VoxelBodyTest, BuriedBodyIsLiftedOnTopOfTheBlocks )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 3, 5, fixture._stone ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 4, 5, fixture._stone ) );
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 5.5f, 3.2f, 5.5f } );
    body.liftOutOfBlocks( fixture._world );
    SW_EXPECT_NEAR( 5.0f, body.getPosition()._y, 0.01f );
    SW_EXPECT_FALSE( body.isBlockedAt( fixture._world, body.getPosition() ) );
}

SW_TEST_CASE( VoxelWorldTest, CraftedStateLeavesTheWorldAlone )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 1, 1, 1, fixture._stone ) ); // 청크 (0, 0) 만 바뀌었다 — 세이브에 청크 하나
    const vector<uint8> savedBytes = VoxelFixture::save( fixture._world );

    // 청크 수가 줄었다(감사 A-6): 실린 청크가 줄어든 월드 안이거나 밖이어도 공기면 읽고, 밖에 블록이 남으면 버리지 않고 거절한다
    VoxelFixture target;
    VoxelWorld   other;
    SW_REQUIRE_TRUE( other.initialize( 1, 1, target._catalog ) );
    Archive inside( savedBytes.data(), savedBytes.size() );
    SW_EXPECT_TRUE( other.readState( inside ) );
    VoxelFixture outsideAir;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( outsideAir._world, 20, 9, 20, outsideAir._stone ) ); // 청크 (1, 1) 을 바꿨다가 되돌린다 — 실리지만 공기다
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( outsideAir._world, 20, 9, 20, kVoxelAirBlock ) );
    const vector<uint8> outsideAirBytes = VoxelFixture::save( outsideAir._world );
    Archive             emptyOutside( outsideAirBytes.data(), outsideAirBytes.size() );
    SW_EXPECT_TRUE( other.readState( emptyOutside ) );
    VoxelFixture outside;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( outside._world, 20, 9, 20, outside._stone ) ); // 청크 (1, 1)
    const vector<uint8> outsideBytes = VoxelFixture::save( outside._world );
    Archive             wrongSize( outsideBytes.data(), outsideBytes.size() );
    SW_EXPECT_FALSE( other.readState( wrongSize ) );

    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( target._world, 2, 2, 2, target._stone ) );

    // 팔레트 밖 번호 — 머리 · 청크 수 · 팔레트 · 실린 청크 수 · 첫 청크 좌표 뒤 첫 구간의 번호(uint16 낮은 바이트)다
    const size_t  firstBlockOffset = VoxelFixture::measureRunsOffset( fixture._world );
    vector<uint8> badBlockBytes     = savedBytes;
    badBlockBytes[firstBlockOffset] = 200;
    Archive badBlock( badBlockBytes.data(), badBlockBytes.size() );
    SW_EXPECT_FALSE( target._world.readState( badBlock ) );

    // 더 새 판 — 머리의 판 칸(태그 uint32 뒤)을 올린다
    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    vector<uint8> newerVersionBytes     = savedBytes;
    newerVersionBytes[sizeof( uint32 )] = 1;
    Archive newerVersion( newerVersionBytes.data(), newerVersionBytes.size() );
    SW_EXPECT_FALSE( target._world.readState( newerVersion ) );

    // 잘린 바이트
    Archive truncated( savedBytes.data(), savedBytes.size() - 1 );
    SW_EXPECT_FALSE( target._world.readState( truncated ) );

    // 청크를 넘는 구간 — 첫 구간 길이를 부풀린다
    vector<uint8> longRunBytes                                               = savedBytes;
    longRunBytes[firstBlockOffset + sizeof( uint16 ) + sizeof( uint32 ) - 1] = 0x7f;
    Archive longRun( longRunBytes.data(), longRunBytes.size() );
    SW_EXPECT_FALSE( target._world.readState( longRun ) );

    // 월드 밖 청크 좌표 — 첫 청크 x 를 저장된 청크 수(2)로 바꾼다
    vector<uint8> badChunkBytes                                         = savedBytes;
    badChunkBytes[firstBlockOffset - sizeof( int32 ) - sizeof( int32 )] = 2;
    Archive badChunk( badChunkBytes.data(), badChunkBytes.size() );
    SW_EXPECT_FALSE( target._world.readState( badChunk ) );

    SW_EXPECT_TRUE( target._world.getBlock( 2, 2, 2 ) == target._stone ); // 거절은 상태를 바꾸지 않는다
}

// 청크 사전: 가운데에서 반경 안만 올라오고, 한 번에 올리는 수는 한도를 지키며 가까운 청크부터다. 올라오지 않은 청크는 공기로 읽히고 쓰기를 거절한다.
SW_TEST_CASE( VoxelWorldTest, ResidencyLoadsOnlyTheRadiusNearestFirst )
{
    VoxelFixture fixture;
    VoxelWorld   world;
    SW_REQUIRE_TRUE( world.initialize( 8, 8, fixture._catalog ) );
    world.setChunkGenerator( [&fixture]( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& outListBlock )
    { outListBlock[0] = fixture._stone; } ); // 청크마다 모서리 블록 하나
    SW_EXPECT_EQUAL( uint32( 3 ), world.updateResidency( 4, 4, 2, 3 ) );
    SW_EXPECT_EQUAL( uint32( 3 ), world.getResidentChunkCount() );
    SW_EXPECT_TRUE( VoxelWorldTestAccess::isChunkResident( world, 4, 4 ) ); // 가운데가 먼저다
    SW_EXPECT_EQUAL( uint32( 25 - 3 ), world.updateResidency( 4, 4, 2, 100 ) );
    SW_EXPECT_EQUAL( uint32( 25 ), world.getResidentChunkCount() );
    SW_EXPECT_FALSE( VoxelWorldTestAccess::isChunkResident( world, 7, 4 ) );
    SW_EXPECT_TRUE( world.getBlock( 4 * kVoxelChunkSize, 0, 4 * kVoxelChunkSize ) == fixture._stone );
    SW_EXPECT_TRUE( world.getBlock( 7 * kVoxelChunkSize, 0, 4 * kVoxelChunkSize ) == kVoxelAirBlock );
    SW_EXPECT_FALSE( VoxelWorldTestAccess::setBlock( world, 7 * kVoxelChunkSize, 5, 4 * kVoxelChunkSize, fixture._stone ) );
    SW_EXPECT_EQUAL( uint32( 0 ), world.updateResidency( 4, 4, 2, 100 ) ); // 바뀐 것이 없다
    // 같은 인자의 호출을 건너뛰어도, 밖에서 청크를 내리면 다음 호출이 다시 올린다
    VoxelWorldTestAccess::unloadChunk( world, 5, 5 );
    SW_EXPECT_EQUAL( uint32( 1 ), world.updateResidency( 4, 4, 2, 100 ) );
    SW_EXPECT_TRUE( VoxelWorldTestAccess::isChunkResident( world, 5, 5 ) );

    // 가운데가 옮겨 가면 밖의 청크는 내려간다(바뀌지 않았으니 저장본은 없다)
    (void)world.updateResidency( 0, 0, 1, 100 );
    SW_EXPECT_EQUAL( uint32( 4 ), world.getResidentChunkCount() ); // 월드 모서리라 2 x 2
    SW_EXPECT_EQUAL( uint32( 0 ), world.getStoredChunkCount() );
}

/** @brief [VoxelWorldTest] 월드 안인데 청크가 올라오지 않은 기둥만 기다린다 — 그 자리의 몸은 걷지 않고, 올라온 청크 · 월드 밖(떨어지는 자리)은 기다리지 않는다 */
SW_TEST_CASE( VoxelWorldTest, OnlyAnUnloadedChunkInsideTheWorldIsAwaited )
{
    VoxelFixture fixture;
    VoxelWorld   world;
    SW_REQUIRE_TRUE( world.initialize( 4, 4, fixture._catalog ) );
    world.setChunkGenerator( []( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& ) {} );
    (void)world.updateResidency( 0, 0, 0, 100 ); // 청크 (0, 0) 하나
    SW_EXPECT_FALSE( world.isAwaitingChunk( 3, kVoxelChunkSize - 1 ) );
    SW_EXPECT_TRUE( world.isAwaitingChunk( kVoxelChunkSize, 3 ) ); // 청크 (1, 0)
    SW_EXPECT_TRUE( world.isAwaitingChunk( 3 * kVoxelChunkSize + 1, 3 * kVoxelChunkSize + 1 ) );
    SW_EXPECT_FALSE( world.isAwaitingChunk( -1, 3 ) ); // 월드 밖
    SW_EXPECT_FALSE( world.isAwaitingChunk( 3, world.getSizeZ() ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::loadChunk( world, 1, 0 ) );
    SW_EXPECT_FALSE( world.isAwaitingChunk( kVoxelChunkSize, 3 ) );
}

// 내릴 때는 바뀐 청크만 저장본에 남고, 다시 올리면 생성 훅 대신 저장본을 푼다. 세이브에도 바뀐 청크만 실린다.
SW_TEST_CASE( VoxelWorldTest, UnloadStoresOnlyChangedChunksAndReloadRestoresThem )
{
    VoxelFixture  fixture;
    VoxelWorld    world;
    atomic<int32> generatedCount{ 0 }; // 생성 훅은 여러 워커가 함께 부른다
    SW_REQUIRE_TRUE( world.initialize( 4, 4, fixture._catalog ) );
    world.setChunkGenerator( [&fixture, &generatedCount]( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& outListBlock )
    {
        generatedCount.fetch_add( 1, std::memory_order_relaxed );
        outListBlock[0] = fixture._stone;
    } );
    (void)world.updateResidency( 1, 1, 1, 100 );
    SW_REQUIRE_EQUAL( 9, generatedCount.load( std::memory_order_relaxed ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( world, 20, 7, 20, fixture._glass ) ); // 청크 (1, 1)

    (void)world.updateResidency( 3, 3, 0, 100 ); // 아홉 청크 모두 내린다
    SW_EXPECT_FALSE( VoxelWorldTestAccess::isChunkResident( world, 1, 1 ) );
    SW_EXPECT_EQUAL( uint32( 1 ), world.getStoredChunkCount() );

    generatedCount.store( 0, std::memory_order_relaxed );
    (void)world.updateResidency( 1, 1, 1, 100 );
    SW_EXPECT_EQUAL( 8, generatedCount.load( std::memory_order_relaxed ) ); // (1, 1) 은 저장본에서 왔다
    SW_EXPECT_TRUE( world.getBlock( 20, 7, 20 ) == fixture._glass );
    SW_EXPECT_TRUE( world.getBlock( kVoxelChunkSize, 0, kVoxelChunkSize ) == fixture._stone );
    (void)world.updateResidency( 3, 3, 0, 100 ); // 바뀌지 않은 채 다시 내려도 저장본은 하나 그대로다
    SW_EXPECT_EQUAL( uint32( 1 ), world.getStoredChunkCount() );

    // 세이브는 저장본 하나만 싣는다 — 같은 생성 훅의 새 월드가 읽으면 바뀐 블록과 생성 블록이 함께 나온다
    const vector<uint8> savedBytes = VoxelFixture::save( world );
    VoxelWorld          restored;
    SW_REQUIRE_TRUE( restored.initialize( 4, 4, fixture._catalog ) );
    restored.setChunkGenerator( []( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& ) {} );
    Archive reading( savedBytes.data(), savedBytes.size() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( uint32( 1 ), restored.getStoredChunkCount() );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::loadChunk( restored, 1, 1 ) );
    SW_EXPECT_TRUE( restored.getBlock( 20, 7, 20 ) == fixture._glass );
    SW_EXPECT_TRUE( VoxelFixture::save( restored ) == savedBytes );
}

// 세이브는 블록을 id 팔레트로 적는다 — blocks.xml 중간에 블록이 끼어 순서가 바뀌어도 옛 세이브는 같은 블록으로 읽혀야 한다.
SW_TEST_CASE( VoxelWorldTest, SaveSurvivesCatalogReorder )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 20, 9, 20, fixture._glass ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 4, 5, fixture._water ) );
    const vector<uint8> savedBytes = VoxelFixture::save( fixture._world );

    // 새 블록을 맨 앞에 넣고 나머지 순서도 뒤집은 카탈로그다
    VoxelBlockCatalog reordered;
    VoxelWorld        world;
    const auto        addBlock = [&reordered]( const utf8* pID )
    {
        VoxelBlockDef block;
        block._id   = hashed_string( pID );
        block._name = pID;
        return VoxelBlockCatalogTestAccess::addBlock( reordered, block ).value();
    };
    const VoxelBlockIndex sand  = addBlock( "sand" );
    const VoxelBlockIndex glass = addBlock( "glass" );
    const VoxelBlockIndex water = addBlock( "water" );
    const VoxelBlockIndex stone = addBlock( "stone" );
    SW_REQUIRE_TRUE( stone != fixture._stone && glass != fixture._glass );
    SW_REQUIRE_TRUE( world.initialize( 2, 2, reordered ) );

    Archive reading( savedBytes.data(), savedBytes.size() );
    SW_REQUIRE_TRUE( world.readState( reading ) );
    VoxelFixture::loadAll( world ); // 바닥을 깐 네 청크 모두 저장본에서 올라온다
    SW_EXPECT_TRUE( world.getBlock( 20, 9, 20 ) == glass );
    SW_EXPECT_TRUE( world.getBlock( 3, 4, 5 ) == water );
    SW_EXPECT_EQUAL( uint32( 32 * 32 ), countWorldBlocks( world, stone ) );
    SW_EXPECT_EQUAL( uint32( 0 ), countWorldBlocks( world, sand ) );
}

// 도는 월드의 카탈로그가 다시 읽히면 디렉터가 상태를 왕복시킨다 — 새 카탈로그에 묶고 읽으면 올라와 있던 청크의 블록 번호도 id 로 다시 짝지어진다.
SW_TEST_CASE( VoxelWorldTest, RebindingTheCatalogKeepsTheBlocksByID )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 20, 9, 20, fixture._glass ) );
    const vector<uint8> savedBytes = VoxelFixture::save( fixture._world );

    VoxelBlockCatalog reordered;
    for ( const utf8* pID : { "sand", "glass", "water", "stone" } )
    {
        VoxelBlockDef block;
        block._id   = hashed_string( pID );
        block._name = pID;
        SW_REQUIRE_TRUE( VoxelBlockCatalogTestAccess::addBlock( reordered, block ).has_value() );
    }
    fixture._world.relinkCatalog( reordered );
    Archive reading( savedBytes.data(), savedBytes.size() );
    SW_REQUIRE_TRUE( fixture._world.readState( reading ) );
    SW_EXPECT_TRUE( fixture._world.getBlock( 20, 9, 20 ) == reordered.findBlockIndex( hashed_string( "glass" ) ).value() );
    SW_EXPECT_EQUAL( uint32( 32 * 32 ), countWorldBlocks( fixture._world, reordered.findBlockIndex( hashed_string( "stone" ) ).value() ) );
}

// 지금 카탈로그에 없는 블록 id 는 공기로 바꾸지 않고 세이브를 거절한다.
SW_TEST_CASE( VoxelWorldTest, SaveWithUnknownBlockIsRefused )
{
    VoxelFixture        fixture;
    const vector<uint8> savedBytes = VoxelFixture::save( fixture._world );

    VoxelBlockCatalog onlyStone;
    VoxelBlockDef     block;
    block._id   = hashed_string( "stone" );
    block._name = "stone";
    SW_REQUIRE_TRUE( VoxelBlockCatalogTestAccess::addBlock( onlyStone, block ).has_value() );
    VoxelWorld world;
    SW_REQUIRE_TRUE( world.initialize( 2, 2, onlyStone ) );
    Archive reading( savedBytes.data(), savedBytes.size() );
    SW_EXPECT_FALSE( world.readState( reading ) );
}

// ---- 광선 ----

SW_TEST_CASE( VoxelRaycastTest, HitsTheFirstSolidWithFaceAndPlaceCell )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 2, 2, fixture._stone ) );
    VoxelRayHit hit;
    SW_REQUIRE_TRUE( VoxelRayHit::raycast( fixture._world, float3{ 0.5f, 2.5f, 2.5f }, float3{ 1.0f, 0.0f, 0.0f }, 10.0f, hit ) );
    SW_EXPECT_TRUE( hit._block == ( VoxelCoord{ 5, 2, 2 } ) );
    SW_EXPECT_TRUE( hit._previous == ( VoxelCoord{ 4, 2, 2 } ) ); // 블록을 놓을 자리다
    SW_EXPECT_TRUE( hit._normal == ( VoxelCoord{ -1, 0, 0 } ) );
    SW_EXPECT_NEAR( 4.5f, hit._distance, 1.0e-4f );
    SW_EXPECT_TRUE( hit._blockIndex == fixture._stone );
}

SW_TEST_CASE( VoxelRaycastTest, RangeAndBadInputsMiss )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 5, 2, 2, fixture._stone ) );
    VoxelRayHit  hit;
    const float3 origin{ 0.5f, 2.5f, 2.5f };
    SW_EXPECT_FALSE( VoxelRayHit::raycast( fixture._world, origin, float3{ 1.0f, 0.0f, 0.0f }, 4.0f, hit ) ); // 닿기 전에 끝난다
    SW_EXPECT_FALSE( VoxelRayHit::raycast( fixture._world, origin, float3{ -1.0f, 0.0f, 0.0f }, 10.0f, hit ) );
    SW_EXPECT_FALSE( VoxelRayHit::raycast( fixture._world, origin, float3{ 0.0f, 0.0f, 0.0f }, 10.0f, hit ) );
    SW_EXPECT_FALSE( VoxelRayHit::raycast( fixture._world, origin, float3{ 1.0f, 0.0f, 0.0f }, 0.0f, hit ) );
    SW_EXPECT_FALSE( VoxelRayHit::raycast( fixture._world, float3{ 0.5f, 90.0f, 0.5f }, float3{ 0.0f, 1.0f, 0.0f }, 100.0f, hit ) ); // 위로 빠져나간다
}

SW_TEST_CASE( VoxelRaycastTest, WaterStopsOnlyWhenAsked )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 2, 2, 2, fixture._water ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 4, 2, 2, fixture._stone ) );
    const float3 origin{ 0.5f, 2.5f, 2.5f };
    VoxelRayHit  hit;
    SW_REQUIRE_TRUE( VoxelRayHit::raycast( fixture._world, origin, float3{ 1.0f, 0.0f, 0.0f }, 10.0f, hit ) );
    SW_EXPECT_EQUAL( 4, hit._block._x );
    SW_REQUIRE_TRUE( VoxelRayHit::raycast( fixture._world, origin, float3{ 1.0f, 0.0f, 0.0f }, 10.0f, hit, true ) );
    SW_EXPECT_EQUAL( 2, hit._block._x );
}

SW_TEST_CASE( VoxelRaycastTest, BreakableNonSolidBlocksCanBeAimedAt )
{
    VoxelFixture          fixture;
    const VoxelBlockIndex rail = fixture.addBlock( "rail", false, false );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 2, 2, rail ) );
    VoxelRayHit hit;
    SW_REQUIRE_TRUE( VoxelRayHit::raycast( fixture._world, float3{ 0.5f, 2.5f, 2.5f }, float3{ 1.0f, 0.0f, 0.0f }, 10.0f, hit ) );
    SW_EXPECT_EQUAL( 3, hit._block._x );
}

SW_TEST_CASE( VoxelRaycastTest, StartingInsideABlockHasNoFace )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 1, 1, 1, fixture._stone ) );
    VoxelRayHit hit;
    SW_REQUIRE_TRUE( VoxelRayHit::raycast( fixture._world, float3{ 1.5f, 1.5f, 1.5f }, float3{ 0.0f, 1.0f, 0.0f }, 5.0f, hit ) );
    SW_EXPECT_TRUE( hit._normal == ( VoxelCoord{ 0, 0, 0 } ) );
    SW_EXPECT_NEAR( 0.0f, hit._distance, 1.0e-6f );
}

// ---- 몸 ----

SW_TEST_CASE( VoxelBodyTest, FallsOntoTheFloorAndStands )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 5.5f, 8.0f, 5.5f } );
    VoxelBodyTestUtil::run( body, fixture._world, float3{}, false, 2.0f );
    SW_EXPECT_TRUE( body.isOnGround() );
    SW_EXPECT_NEAR( 3.0f, body.getPosition()._y, 0.01f );
    SW_EXPECT_NEAR( 0.0f, getVelocity( body )._y, 0.5f );
    SW_EXPECT_FALSE( body.isBlockedAt( fixture._world, body.getPosition() ) );
}

// 빠르게 떨어져도 한 걸음이 짧아 얇은 바닥을 뚫지 않는다.
SW_TEST_CASE( VoxelBodyTest, LongFrameDoesNotTunnelThroughTheFloor )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 5.5f, 60.0f, 5.5f } );
    for ( int32 frame = 0; frame < 40; ++frame )
    {
        body.step( fixture._world, float3{}, false, false, 0.25f );
    }
    SW_EXPECT_NEAR( 3.0f, body.getPosition()._y, 0.01f );
    SW_EXPECT_TRUE( body.isOnGround() );
}

SW_TEST_CASE( VoxelBodyTest, JumpNeedsTheGroundAndClearsOneBlock )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 5.5f, 3.5f, 5.5f } ); // 공중이다
    body.step( fixture._world, float3{}, true, false, 1.0f / 60.0f );
    SW_EXPECT_TRUE( getVelocity( body )._y <= 0.0f ); // 공중에서는 뛰지 못한다

    VoxelBodyTestUtil::run( body, fixture._world, float3{}, false, 1.0f );
    SW_REQUIRE_TRUE( body.isOnGround() );
    float32 peak = 0.0f;
    body.step( fixture._world, float3{}, true, false, 1.0f / 60.0f );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        body.step( fixture._world, float3{}, false, false, 1.0f / 60.0f );
        peak = MathUtil::max( peak, body.getPosition()._y );
    }
    SW_EXPECT_TRUE( peak > 4.0f ); // 블록 하나를 넘는다
}

SW_TEST_CASE( VoxelBodyTest, WallStopsOneAxisAndSlidesOnTheOther )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    for ( int32 z = 0; z < 32; ++z )
    {
        SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 8, 3, z, fixture._stone ) );
        SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 8, 4, z, fixture._stone ) );
    }
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 6.5f, 3.0f, 5.5f } );
    VoxelBodyTestUtil::run( body, fixture._world, float3{ 0.7f, 0.0f, 0.7f }, false, 1.5f );
    SW_EXPECT_TRUE( body.getPosition()._x < 8.0f - getSettings( body )._halfWidth + 0.01f );
    SW_EXPECT_TRUE( body.getPosition()._x > 7.5f );
    SW_EXPECT_NEAR( 0.0f, getVelocity( body )._x, 1.0e-3f );
    SW_EXPECT_TRUE( body.getPosition()._z > 7.0f ); // 벽을 따라 미끄러졌다
}

SW_TEST_CASE( VoxelBodyTest, WaterSlowsAndJumpSwimsUp )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    for ( int32 y = 3; y < 20; ++y )
    {
        for ( int32 z = 0; z < 16; ++z )
        {
            for ( int32 x = 0; x < 16; ++x )
            {
                SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, y, z, fixture._water ) );
            }
        }
    }
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setWaterBlock( fixture._water );
    body.setPosition( float3{ 5.5f, 10.0f, 5.5f } );
    VoxelBodyTestUtil::run( body, fixture._world, float3{}, false, 0.2f );
    SW_REQUIRE_TRUE( body.isInWater() );
    SW_EXPECT_TRUE( getVelocity( body )._y >= -getSettings( body )._swimSpeed );

    const float32 startY = body.getPosition()._y;
    VoxelBodyTestUtil::run( body, fixture._world, float3{}, true, 1.0f );
    SW_EXPECT_TRUE( body.getPosition()._y > startY );

    VoxelBody dry = VoxelBodyTestUtil::makeBody(); // 물 블록을 알려 주지 않은 몸은 헤엄치지 않는다
    dry.setPosition( float3{ 5.5f, 10.0f, 5.5f } );
    VoxelBodyTestUtil::run( dry, fixture._world, float3{}, false, 0.2f );
    SW_EXPECT_FALSE( dry.isInWater() );
}

// 가장자리를 넘은 몸은 보이지 않는 바닥에 서지 않고 월드 아래로 떨어진다(디렉터의 되돌림 높이 -10 에 닿는다). 세이브의 큰 값 · NaN 위치는 받지 않는다.
SW_TEST_CASE( VoxelBodyTest, BodyPastTheEdgeFallsOutOfTheWorld )
{
    VoxelFixture fixture;
    fixture.layFloor( 2 );
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ -2.0f, 3.0f, 5.5f } ); // 바닥이 깔린 월드의 옆 밖
    VoxelBodyTestUtil::run( body, fixture._world, float3{}, false, 2.0f );
    SW_EXPECT_FALSE( body.isOnGround() );
    SW_EXPECT_TRUE( body.getPosition()._y < -10.0f );

    SW_EXPECT_TRUE( VoxelBody::isAcceptablePosition( float3{ -2.0f, -20.0f, 5.5f } ) );
    SW_EXPECT_FALSE( VoxelBody::isAcceptablePosition( float3{ 1.0e9f, 3.0f, 5.5f } ) );
    SW_EXPECT_FALSE( VoxelBody::isAcceptablePosition( float3{ std::numeric_limits<float32>::quiet_NaN(), 3.0f, 5.5f } ) );
}

SW_TEST_CASE( VoxelBodyTest, OverlapIgnoresTheTouchingFace )
{
    VoxelBody body = VoxelBodyTestUtil::makeBody();
    body.setPosition( float3{ 0.5f, 1.0f, 0.5f } );
    SW_EXPECT_TRUE( body.overlapsBlock( VoxelCoord{ 0, 1, 0 } ) );
    SW_EXPECT_TRUE( body.overlapsBlock( VoxelCoord{ 0, 2, 0 } ) );
    SW_EXPECT_FALSE( body.overlapsBlock( VoxelCoord{ 0, 0, 0 } ) ); // 발밑 블록에 닿기만 한다
    SW_EXPECT_FALSE( body.overlapsBlock( VoxelCoord{ 1, 1, 0 } ) );
}

// ---- 가방 · 도구 · 제작 ----

/** @brief [VoxelSurvivalTest] 아이템 표의 능력치 이름은 아이템과 강화 단계 모두 본다 */
SW_TEST_CASE( VoxelSurvivalTest, ItemStatNamesAreChecked )
{
    VoxelSurvivalFixture fixture;
    SW_EXPECT_TRUE( fixture._items.validateStatNames( VoxelSurvivalState::kArrStatName ) );

    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    ItemCatalog itemTypo;
    SW_REQUIRE_TRUE( itemTypo.loadFromDetachedText( R"(<ItemCatalog><Item id="pick"><Stats teir="2"/></Item></ItemCatalog>)", "VoxelSurvivalTest" ) );
    SW_EXPECT_FALSE( itemTypo.validateStatNames( VoxelSurvivalState::kArrStatName ) );
    ItemCatalog levelTypo;
    SW_REQUIRE_TRUE( levelTypo.loadFromDetachedText( R"(<ItemCatalog><Item id="ingot"/><EnhanceTable id="tool"><Level success="1"><Stats sped="4"/><Material item="ingot" count="1"/></Level></EnhanceTable></ItemCatalog>)", "VoxelSurvivalTest" ) );
    SW_EXPECT_FALSE( levelTypo.validateStatNames( VoxelSurvivalState::kArrStatName ) );
}

SW_TEST_CASE( VoxelSurvivalTest, StarvingDrainsHealthAndEatingStopsIt )
{
    VoxelSurvivalFixture fixture;
    VoxelSurvivalState&       survival = fixture._survival;
    SW_EXPECT_EQUAL( 2, survival.give( hashed_string( "apple" ), 2 ) );
    SW_EXPECT_FALSE( survival.eatSelected() ); // 가득 차 있으면 먹지 않는다
    survival.advanceNeeds( 25.0f ); // 허기가 바닥난다
    SW_EXPECT_NEAR( 0.0f, survival.getHunger(), 0.001f );
    survival.advanceNeeds( 5.0f );
    const float32 starved = survival.getHealth();
    SW_EXPECT_TRUE( starved < 20.0f ); // 저절로 차는 속도보다 굶주림이 크다
    SW_REQUIRE_TRUE( survival.eatSelected() );
    SW_EXPECT_EQUAL( 1, survival.countItem( hashed_string( "apple" ) ) );
    SW_EXPECT_NEAR( 4.0f, survival.getHunger(), 0.001f );
    survival.damage( 100.0f );
    SW_EXPECT_NEAR( 0.0f, survival.getHealth(), 0.001f );
    survival.revive();
    SW_EXPECT_NEAR( 20.0f, survival.getHealth(), 0.001f );
    SW_EXPECT_NEAR( 20.0f, survival.getHunger(), 0.001f );
}

SW_TEST_CASE( VoxelSurvivalTest, BagSwapBringsStoredStacksToTheSelectedSlot )
{
    VoxelSurvivalFixture fixture;
    VoxelSurvivalState&       survival = fixture._survival;
    SW_EXPECT_EQUAL( 0, survival.getSelectedIndex() );
    SW_EXPECT_FALSE( survival.swapSelectedWithBag() ); // 가방이 비었다
    for ( int32 slot = 0; slot < VoxelSurvivalState::kHotbarSlotCount; ++slot )
    {
        SW_EXPECT_EQUAL( 64, survival.give( hashed_string( "stone" ), 64 ) );
    }
    SW_EXPECT_EQUAL( 1, survival.give( hashed_string( "pick" ), 1 ) );
    SW_REQUIRE_TRUE( survival.swapSelectedWithBag() );
    SW_EXPECT_TRUE( survival.getSelectedSlot()._itemID == hashed_string( "pick" ) );
    SW_EXPECT_EQUAL( 9 * 64, survival.countItem( hashed_string( "stone" ) ) );

    survival.selectRelative( -1 );
    SW_EXPECT_EQUAL( VoxelSurvivalState::kHotbarSlotCount - 1, survival.getSelectedIndex() );
    survival.select( 99 );
    SW_EXPECT_EQUAL( VoxelSurvivalState::kHotbarSlotCount - 1, survival.getSelectedIndex() );
}

SW_TEST_CASE( VoxelSurvivalTest, ToolTierDecidesDropAndSpeedAndWearsTheTool )
{
    VoxelSurvivalFixture fixture;
    VoxelSurvivalState&       survival = fixture._survival;
    VoxelBlockDef        stone;
    stone._id       = hashed_string( "stone" );
    stone._hardness = 2.0f;
    stone._tool     = hashed_string( "Pickaxe" );
    stone._toolTier = 1;

    const VoxelSurvivalState::Mining hand = survival.evaluateMining( stone );
    SW_EXPECT_FALSE( hand._bDrops );
    SW_EXPECT_FALSE( hand._bUsesDurability );
    SW_EXPECT_NEAR( 6.0f, hand._seconds, 0.001f );

    SW_EXPECT_EQUAL( 1, survival.give( hashed_string( "pick" ), 1 ) );
    const VoxelSurvivalState::Mining tool = survival.evaluateMining( stone );
    SW_EXPECT_TRUE( tool._bDrops );
    SW_EXPECT_TRUE( tool._bUsesDurability );
    SW_EXPECT_NEAR( 0.5f, tool._seconds, 0.001f );

    stone._toolTier = 3; // 곡괭이 등급(2)보다 높다
    SW_EXPECT_FALSE( survival.evaluateMining( stone )._bDrops );

    survival.applyMining( tool, hashed_string( "cobblestone" ) );
    SW_EXPECT_NEAR( 1.0f, survival.getSelectedSlot()._durability, 0.001f );
    SW_EXPECT_EQUAL( 1, survival.countItem( hashed_string( "cobblestone" ) ) );
    survival.applyMining( tool, hashed_string( "cobblestone" ) ); // 마지막 내구 — 도구가 부서진다
    SW_EXPECT_EQUAL( 0, survival.countItem( hashed_string( "pick" ) ) );
}

SW_TEST_CASE( VoxelSurvivalTest, HandCraftIsImmediateAndFurnaceWaitsInTheQueue )
{
    VoxelSurvivalFixture fixture;
    VoxelSurvivalState&       survival = fixture._survival;
    SW_EXPECT_EQUAL( 1, survival.give( hashed_string( "log" ), 1 ) );
    SW_EXPECT_EQUAL( 2, survival.give( hashed_string( "ore" ), 2 ) );
    SW_EXPECT_TRUE( survival.craft( hashed_string{} ) == CraftResult::Ok );
    SW_EXPECT_EQUAL( 4, survival.countItem( hashed_string( "planks" ) ) );
    SW_EXPECT_EQUAL( 0, survival.getQueueSize() );

    SW_EXPECT_TRUE( survival.craft( hashed_string( "furnace" ) ) == CraftResult::Ok );
    SW_EXPECT_EQUAL( 1, survival.getQueueSize() );
    SW_EXPECT_EQUAL( 0, survival.countItem( hashed_string( "ingot" ) ) );
    survival.update( 1.0f );
    SW_EXPECT_EQUAL( 0, survival.countItem( hashed_string( "ingot" ) ) );
    survival.update( 1.5f );
    SW_EXPECT_EQUAL( 1, survival.countItem( hashed_string( "ingot" ) ) );
    SW_EXPECT_EQUAL( 0, survival.getQueueSize() );
    SW_EXPECT_TRUE( survival.craft( hashed_string( "anvil" ) ) == CraftResult::WrongStation );
}

SW_TEST_CASE( VoxelSurvivalTest, EnchantNeedsMaterialAndStateRoundTrips )
{
    VoxelSurvivalFixture fixture;
    VoxelSurvivalState&       survival = fixture._survival;
    SW_EXPECT_EQUAL( 1, survival.give( hashed_string( "pick" ), 1 ) );
    SW_EXPECT_TRUE( survival.enchant() != InventoryCommandResult::Ok ); // 재료가 없다
    SW_EXPECT_EQUAL( 1, survival.give( hashed_string( "ingot" ), 1 ) );
    SW_EXPECT_TRUE( survival.enchant() == InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 1, survival.getSelectedSlot()._enhanceLevel );
    SW_EXPECT_EQUAL( 0, survival.countItem( hashed_string( "ingot" ) ) );
    VoxelBlockDef stone;
    stone._hardness = 2.0f;
    stone._tool     = hashed_string( "Pickaxe" );
    SW_EXPECT_NEAR( 0.25f, survival.evaluateMining( stone )._seconds, 0.001f ); // 속도 4 + 강화 4

    survival.select( 3 );
    Archive written;
    survival.writeState( written );

    VoxelSurvivalState restored;
    restored.initialize( fixture._items, fixture._recipes, fixture._needs );
    SW_REQUIRE_TRUE( StateBytesTestUtil::readFrom( written, restored ) );
    SW_EXPECT_EQUAL( 3, restored.getSelectedIndex() );
    SW_EXPECT_EQUAL( 1, restored.countItem( hashed_string( "pick" ) ) );

    VoxelSurvivalState unopened;
    SW_EXPECT_FALSE( StateBytesTestUtil::readFrom( written, unopened ) );
}

// ---- 지형 ----

SW_TEST_CASE( VoxelTerrainTest, SameSeedSameWorldAndColumnsAreLayered )
{
    VoxelFixture fixture;
    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    const VoxelBlockIndex grass   = VoxelTerrainTestUtil::findBlock( fixture, "grass" );
    const VoxelBlockIndex dirt    = VoxelTerrainTestUtil::findBlock( fixture, "dirt" );
    const VoxelBlockIndex bedrock = VoxelTerrainTestUtil::findBlock( fixture, "bedrock" );

    VoxelTerrainRules settings = VoxelTerrainTestUtil::makeSettings();
    settings._treeChance       = 0.0f;
    const auto loadTerrain     = [&fixture, &settings]( VoxelWorld& world )
    {
        SW_REQUIRE_TRUE( world.initialize( 2, 2, fixture._catalog ) );
        world.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
        SW_REQUIRE_EQUAL( uint32( 4 ), world.updateResidency( 0, 0, 1, 4 ) );
    };
    VoxelWorld world;
    loadTerrain( world );
    vector<VoxelBlockIndex>  listBlock;
    const VoxelTerrainReport report = VoxelTerrainRulesTestAccess::fillChunk( world, settings, 0, 0, listBlock );
    SW_EXPECT_TRUE( report._minHeight <= report._maxHeight );
    SW_EXPECT_EQUAL( uint32( 0 ), report._treeCount );
    SW_EXPECT_TRUE( listBlock == world.findChunk( 0, 0 )->_listBlock ); // 생성 훅이 낸 청크와 같다
    SW_EXPECT_TRUE( world.getBlock( 3, 0, 3 ) == bedrock );
    SW_EXPECT_TRUE( countWorldBlocks( world, grass ) > 0 );
    SW_EXPECT_TRUE( countWorldBlocks( world, dirt ) > 0 );
    SW_EXPECT_EQUAL( uint32( 0 ), world.getStoredChunkCount() ); // 생성한 청크는 바뀐 청크가 아니다

    const int32 surface = VoxelTerrainRules::computeSurfaceHeight( 3, 3, settings );
    SW_EXPECT_TRUE( report._minHeight <= surface && surface <= report._maxHeight );
    SW_EXPECT_TRUE( world.findTopSolidY( 3, 3 ) == surface ); // 나무가 없으면 맨 위 단단한 블록이 지면이다

    VoxelWorld again;
    loadTerrain( again );
    for ( int32 chunkZ = 0; chunkZ < 2; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < 2; ++chunkX )
        {
            SW_EXPECT_TRUE( again.findChunk( chunkX, chunkZ )->_listBlock == world.findChunk( chunkX, chunkZ )->_listBlock );
        }
    }
}

// 설정의 블록이 카탈로그에 없으면 그 층을 공기로 건너뛰지 않고 풀기가 거절한다. 시작 검사와 청크 생성이 같은 함수를 쓴다.
SW_TEST_CASE( VoxelTerrainTest, MissingTerrainBlockRefusesPalette )
{
    SW_EXPECT_LOG( "VoxelTerrain.BlockNotInCatalog" );
    VoxelFixture            fixture; // 돌 · 물 · 유리뿐이다
    const VoxelTerrainRules settings = VoxelTerrainTestUtil::makeSettings();
    SW_EXPECT_FALSE( VoxelTerrainRules::resolvePalette( fixture._catalog, settings ).has_value() );
    vector<VoxelBlockIndex> listBlock;
    (void)VoxelTerrainRulesTestAccess::fillChunk( fixture._world, settings, 0, 0, listBlock );
    SW_EXPECT_TRUE( VectorUtil::allOf( listBlock, []( VoxelBlockIndex block )
    { return block == kVoxelAirBlock; } ) );

    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    const optional<VoxelTerrainRules::Palette> palette = VoxelTerrainRules::resolvePalette( fixture._catalog, settings );
    SW_REQUIRE_TRUE( palette.has_value() );
    SW_EXPECT_TRUE( palette->_snow == VoxelTerrainTestUtil::findBlock( fixture, "snow" ) );
}

// 청크마다 따로 생성해도 청크 경계를 넘는 나무가 맞물린다 — 나무 자리는 이웃 청크를 읽지 않고 정해지고, 잎은 걸친 청크마다 같은 자리에 온다.
SW_TEST_CASE( VoxelTerrainTest, TreesMatchAcrossChunksGeneratedApart )
{
    VoxelFixture fixture;
    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    const VoxelBlockIndex log      = VoxelTerrainTestUtil::findBlock( fixture, "log" );
    const VoxelBlockIndex leaves   = VoxelTerrainTestUtil::findBlock( fixture, "leaves" );
    VoxelTerrainRules     settings = VoxelTerrainTestUtil::makeSettings();
    settings._treeChance           = 0.3f;
    settings._waterLevel           = 0; // 물 · 모래가 없어 모든 기둥이 풀이다
    settings._heightAmplitude      = 0;
    VoxelWorld world;
    SW_REQUIRE_TRUE( world.initialize( 2, 1, fixture._catalog ) );
    // 경계(x = 15 | 16)에 맞닿은 두 기둥: 한쪽에 줄기가 있으면 맞은편 같은 높이는 잎이다(잎 덩어리 반경 안). 경계에 나무가 서는 씨앗이 나올 때까지 씨앗을 바꿔 본다.
    uint32 matchedCount = 0;
    for ( uint32 seed = 1; seed <= 64 && matchedCount == 0; ++seed )
    {
        settings._seed = seed;
        vector<VoxelBlockIndex> listLeft;
        vector<VoxelBlockIndex> listRight;
        (void)VoxelTerrainRulesTestAccess::fillChunk( world, settings, 0, 0, listLeft );
        (void)VoxelTerrainRulesTestAccess::fillChunk( world, settings, 1, 0, listRight );
        for ( int32 z = 0; z < kVoxelChunkSize; ++z )
        {
            for ( int32 y = settings._baseHeight + 4; y < kVoxelChunkHeight; ++y ) // 줄기 맨 위 아래 두 칸까지가 잎 높이다
            {
                const VoxelBlockIndex leftEdge  = listLeft[VoxelWorld::Chunk::computeLocalIndex( kVoxelChunkSize - 1, y, z )];
                const VoxelBlockIndex rightEdge = listRight[VoxelWorld::Chunk::computeLocalIndex( 0, y, z )];
                if ( leftEdge == log )
                {
                    SW_EXPECT_TRUE( rightEdge == leaves );
                    ++matchedCount;
                }
                if ( rightEdge == log )
                {
                    SW_EXPECT_TRUE( leftEdge == leaves );
                    ++matchedCount;
                }
            }
        }
    }
    SW_EXPECT_TRUE( matchedCount > 0 );
}

/** @brief [VoxelTerrainTest] 광석 자리는 지형 씨앗을 따른다: 같은 씨앗이면 같은 자리, 다른 씨앗이면 다른 자리다(감사 K-8 — 씨앗 없는 해시로 꾸미면 씨앗을 바꿔도 그대로다) */
SW_TEST_CASE( VoxelTerrainTest, DecorationsFollowSeed )
{
    VoxelFixture fixture;
    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    const VoxelBlockIndex coal             = fixture.addBlock( "coal", true, true );
    const auto            computeOreDigest = [&]( uint32 seed )
    {
        VoxelWorld world;
        SW_EXPECT_TRUE( world.initialize( 2, 2, fixture._catalog ) );
        VoxelTerrainRules settings = VoxelTerrainTestUtil::makeSettings();
        settings._seed             = seed;
        settings._treeChance       = 0.0f;
        settings._heightAmplitude  = 0; // 평지 — 지면은 씨앗과 무관해 광석 자리만 씨앗을 따르는지 본다
        VoxelOreLayer ore;
        ore._block     = CatalogKey<VoxelBlockDef>{ hashed_string( "coal" ) };
        ore._chance    = 0.05f;
        ore._maxHeight = kVoxelChunkHeight;
        settings._listOreLayer.push_back( ore );
        world.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
        (void)world.updateResidency( 0, 0, 1, 4 );
        uint64 digest = 14695981039346656037ull;
        int32  count  = 0;
        for ( int32 z = 0; z < world.getSizeZ(); ++z )
        {
            for ( int32 x = 0; x < world.getSizeX(); ++x )
            {
                for ( int32 y = 0; y < kVoxelChunkHeight; ++y )
                {
                    if ( world.getBlock( x, y, z ) != coal )
                        continue;
                    ++count;
                    digest = ( digest ^ static_cast<uint64>( ( x * kVoxelChunkHeight + y ) * 4096 + z ) ) * 1099511628211ull;
                }
            }
        }
        SW_EXPECT_TRUE( count > 0 );
        return digest;
    };
    const uint64 first = computeOreDigest( 7u );
    SW_EXPECT_EQUAL( first, computeOreDigest( 7u ) );
    SW_EXPECT_TRUE( first != computeOreDigest( 8u ) );
}

SW_TEST_CASE( VoxelTerrainTest, BiomesAndCavesAreDeterministicAndStayDeep )
{
    VoxelTerrainRules settings = VoxelTerrainTestUtil::makeSettings();
    SW_EXPECT_TRUE( VoxelTerrainRules::computeBiome( 5, 5, settings ) == VoxelBiome::Plains ); // 0 이면 끈다
    settings._biomeScale  = 0.05f;
    settings._desertBelow = 0.5f;
    settings._snowyAbove  = 0.5f;
    settings._caveScale   = 0.05f;
    settings._caveWidth   = 0.1f;
    uint32 desertCount = 0;
    uint32 snowyCount  = 0;
    uint32 caveCount   = 0;
    for ( int32 z = 0; z < 128; ++z )
    {
        for ( int32 x = 0; x < 128; ++x )
        {
            const VoxelBiome biome = VoxelTerrainRules::computeBiome( x, z, settings );
            desertCount += biome == VoxelBiome::Desert ? 1u : 0u;
            snowyCount += biome == VoxelBiome::Snowy ? 1u : 0u;
            const int2 cave = VoxelTerrainRulesTestAccess::computeCaveSpan( x, z, 30, settings );
            if ( cave._x == cave._y )
                continue;
            ++caveCount;
            SW_EXPECT_TRUE( 2 <= cave._x && cave._y <= 30 - VoxelTerrainRules::kCaveDepth + 1 );
            SW_EXPECT_TRUE( cave._x < cave._y && cave._y - cave._x <= 3 ); // 굴 높이는 세 칸까지다
            const int2 shallow = VoxelTerrainRulesTestAccess::computeCaveSpan( x, z, VoxelTerrainRules::kCaveDepth + 1, settings );
            SW_EXPECT_TRUE( shallow._x == shallow._y ); // 지면이 낮으면 팔 자리가 없다
        }
    }
    SW_EXPECT_TRUE( desertCount > 0 );
    SW_EXPECT_TRUE( snowyCount > 0 );
    SW_EXPECT_TRUE( caveCount > 0 );
}

/** @brief [VoxelTerrainTest] 한 번에 여러 청크를 올려도 청크마다 하나씩 생성한 블록 · 하나씩 올린 판 번호와 같다 — 워커 도착 순서가 결과에 들지 않는다 */
SW_TEST_CASE( VoxelTerrainTest, LoadingManyChunksMatchesLoadingOneByOne )
{
    constexpr int32   kChunkCount = 6;
    VoxelTerrainRules settings    = VoxelTerrainTestUtil::makeSettings();
    settings._caveScale           = 0.05f;
    settings._caveWidth           = 0.1f;
    VoxelFixture fixture;
    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    VoxelWorld together;
    VoxelWorld oneByOne;
    SW_REQUIRE_TRUE( together.initialize( kChunkCount, kChunkCount, fixture._catalog ) );
    SW_REQUIRE_TRUE( oneByOne.initialize( kChunkCount, kChunkCount, fixture._catalog ) );
    together.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
    oneByOne.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
    SW_EXPECT_EQUAL( uint32( kChunkCount * kChunkCount ), together.updateResidency( 2, 3, kChunkCount, kChunkCount * kChunkCount ) );
    while ( oneByOne.updateResidency( 2, 3, kChunkCount, 1 ) != 0 )
    {
    }
    for ( int32 chunkZ = 0; chunkZ < kChunkCount; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < kChunkCount; ++chunkX )
        {
            const VoxelWorld::Chunk* const pTogether = together.findChunk( chunkX, chunkZ );
            const VoxelWorld::Chunk* const pOneByOne = oneByOne.findChunk( chunkX, chunkZ );
            SW_REQUIRE_TRUE( pTogether != nullptr && pOneByOne != nullptr );
            vector<VoxelBlockIndex> listBlock;
            (void)VoxelTerrainRulesTestAccess::fillChunk( together, settings, chunkX, chunkZ, listBlock );
            SW_EXPECT_TRUE( pTogether->_listBlock == listBlock );
            SW_EXPECT_TRUE( pOneByOne->_listBlock == listBlock );
            SW_EXPECT_EQUAL( pOneByOne->_revision, pTogether->_revision );
        }
    }
}

/**
 * @brief [VoxelTerrainTest] 백그라운드에 맡긴 청크는 그 자리에서 올린 것과 블록이 같고, 맡긴 뒤 읽은 세이브의 청크는 저장본으로 올라온다
 * @details 변이: 거둘 때 저장본을 보지 않으면 세이브의 블록이 생성한 지형으로 돌아간다.
 */
SW_TEST_CASE( VoxelTerrainTest, BackgroundResidencyMatchesImmediateResidency )
{
    constexpr int32         kChunkCount    = 6;
    constexpr int32         kAllChunkCount = kChunkCount * kChunkCount;
    const VoxelTerrainRules settings       = VoxelTerrainTestUtil::makeSettings();
    VoxelFixture            fixture;
    VoxelTerrainTestUtil::addTerrainBlocks( fixture );
    const shared_ptr<const VoxelBlockCatalog> pCatalog{ shared_ptr<const VoxelBlockCatalog>{}, &fixture._catalog }; // 소유하지 않는 별칭 - 픽스처가 더 오래 산다
    VoxelWorld                                immediate;
    VoxelWorld                                background;
    for ( VoxelWorld* pWorld : { &immediate, &background } )
    {
        SW_REQUIRE_TRUE( pWorld->initialize( kChunkCount, kChunkCount, fixture._catalog ) );
        pWorld->setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
    }
    SW_REQUIRE_EQUAL( static_cast<uint32>( kAllChunkCount ), immediate.updateResidency( 2, 3, kChunkCount, kAllChunkCount ) );
    const VoxelCoord editedCoord{ kVoxelChunkSize * 4 + 3, kVoxelChunkHeight - 1, kVoxelChunkSize * 5 + 7 };
    SW_REQUIRE_TRUE( immediate.setBlock( editedCoord, fixture._glass ) );

    SW_REQUIRE_EQUAL( uint32( 1 ), background.updateResidency( 2, 3, 0, 1 ) ); // 몸이 설 청크만 그 자리에서
    background.requestResidency( 2, 3, kChunkCount, pCatalog );
    SW_EXPECT_EQUAL( FrameJob::isBackgroundAvailable() ? uint32( 1 ) : static_cast<uint32>( kAllChunkCount ), background.getResidentChunkCount() );
    const vector<uint8> bytes = VoxelFixture::save( immediate );
    Archive             saved( bytes.data(), bytes.size() );
    SW_REQUIRE_TRUE( background.readState( saved ) );
    TaskSubsystem* const pTasks = GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
    if ( pTasks != nullptr )
        pTasks->waitAll( "VoxelTerrainTest" );
    (void)background.updateResidency( 2, 3, kChunkCount, 1 ); // 다 채운 것을 한 번에 올린다
    SW_EXPECT_EQUAL( static_cast<uint32>( kAllChunkCount ), background.getResidentChunkCount() );
    SW_EXPECT_EQUAL( fixture._glass, background.getBlock( editedCoord ) );
    for ( int32 chunkZ = 0; chunkZ < kChunkCount; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < kChunkCount; ++chunkX )
        {
            const VoxelWorld::Chunk* const pImmediate  = immediate.findChunk( chunkX, chunkZ );
            const VoxelWorld::Chunk* const pBackground = background.findChunk( chunkX, chunkZ );
            SW_REQUIRE_TRUE( pImmediate != nullptr && pBackground != nullptr );
            SW_EXPECT_TRUE( pImmediate->_listBlock == pBackground->_listBlock );
        }
    }
    SW_EXPECT_EQUAL( uint32( 0 ), background.updateResidency( 2, 3, kChunkCount, 1 ) );

    // 도는 동안 월드를 다시 열면 앞 판의 청크는 올라오지 않는다.
    SW_REQUIRE_TRUE( background.initialize( kChunkCount, kChunkCount, fixture._catalog ) );
    background.setChunkGenerator( VoxelTerrainRules::makeChunkGenerator( settings ) );
    background.requestResidency( 2, 3, kChunkCount, pCatalog );
    SW_REQUIRE_TRUE( background.initialize( kChunkCount, kChunkCount, fixture._catalog ) );
    SW_EXPECT_EQUAL( uint32( 1 ), background.updateResidency( 2, 3, kChunkCount, 1 ) );
}

SW_TEST_CASE( VoxelFluidTest, WaterSpreadsToItsReachAndDriesWithoutASource )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    VoxelFluid fluid;
    fluid.setBlocks( VoxelFluid::Blocks{ fixture._water, kVoxelAirBlock, kVoxelAirBlock } );
    const VoxelCoord source{ 16, 1, 16 };
    SW_REQUIRE_TRUE( fixture._world.setBlock( source, fixture._water ) );
    fluid.notifyEdit( source );
    for ( int32 step = 0; step < 16; ++step )
    {
        (void)fluid.step( fixture._world );
    }
    SW_EXPECT_EQUAL( uint8( 7 ), VoxelFluidTestAccess::getLevel( fluid, VoxelCoord{ 23, 1, 16 } ) );
    SW_EXPECT_EQUAL( kVoxelAirBlock, fixture._world.getBlock( 24, 1, 16 ) );

    SW_REQUIRE_TRUE( fixture._world.setBlock( source, kVoxelAirBlock ) );
    fluid.notifyEdit( source );
    for ( int32 step = 0; step < 64; ++step )
    {
        (void)fluid.step( fixture._world );
    }
    SW_EXPECT_EQUAL( uint32( 0 ), fluid.getFlowingCellCount() );
    SW_EXPECT_EQUAL( kVoxelAirBlock, fixture._world.getBlock( 20, 1, 16 ) );
}

// 이웃 청크가 내려가 있는 가장자리의 흐름은 마르거나 멈춘 채 잊히지 않고, 이웃이 올라오면 이어서 흐른다.
SW_TEST_CASE( VoxelFluidTest, EdgeFlowWaitsForTheNeighborChunk )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    VoxelFluid fluid;
    fluid.setBlocks( VoxelFluid::Blocks{ fixture._water, kVoxelAirBlock, kVoxelAirBlock } );
    (void)fixture._world.updateResidency( 0, 0, 0, 4 ); // 청크 (0, 0) 만 남긴다
    SW_REQUIRE_TRUE( fixture._world.isAwaitingChunk( 16, 8 ) );
    const VoxelCoord source{ 13, 1, 8 };
    SW_REQUIRE_TRUE( fixture._world.setBlock( source, fixture._water ) );
    fluid.notifyEdit( source );
    for ( int32 step = 0; step < 16; ++step )
    {
        (void)fluid.step( fixture._world );
    }
    SW_EXPECT_EQUAL( uint8( 2 ), VoxelFluidTestAccess::getLevel( fluid, VoxelCoord{ 15, 1, 8 } ) );
    SW_EXPECT_EQUAL( fixture._water, fixture._world.getBlock( 15, 1, 8 ) );

    (void)fixture._world.updateResidency( 0, 0, 2, 4 ); // 이웃이 올라온다(바닥은 저장본에서 돌아온다)
    for ( int32 step = 0; step < 16; ++step )
    {
        (void)fluid.step( fixture._world );
    }
    SW_EXPECT_EQUAL( fixture._water, fixture._world.getBlock( 16, 1, 8 ) );
    SW_EXPECT_EQUAL( uint8( 7 ), VoxelFluidTestAccess::getLevel( fluid, VoxelCoord{ 20, 1, 8 } ) );
    SW_EXPECT_EQUAL( kVoxelAirBlock, fixture._world.getBlock( 21, 1, 8 ) );
}

SW_TEST_CASE( VoxelFluidTest, LavaHardensNextToWaterAndFallsFirst )
{
    VoxelFixture          fixture;
    const VoxelBlockIndex lava = fixture.addBlock( "lava", false, false );
    fixture.layFloor( 0 );
    VoxelFluid fluid;
    fluid.setBlocks( VoxelFluid::Blocks{ fixture._water, lava, fixture._stone } );
    SW_REQUIRE_TRUE( fixture._world.setBlock( VoxelCoord{ 4, 3, 4 }, fixture._water ) );
    fluid.notifyEdit( VoxelCoord{ 4, 3, 4 } );
    (void)fluid.step( fixture._world );
    SW_EXPECT_EQUAL( fixture._water, fixture._world.getBlock( 4, 2, 4 ) );
    SW_EXPECT_EQUAL( kVoxelAirBlock, fixture._world.getBlock( 5, 3, 4 ) ); // 떨어질 수 있으면 옆으로 번지지 않는다

    SW_REQUIRE_TRUE( fixture._world.setBlock( VoxelCoord{ 10, 1, 10 }, lava ) );
    SW_REQUIRE_TRUE( fixture._world.setBlock( VoxelCoord{ 11, 1, 10 }, fixture._water ) );
    fluid.notifyEdit( VoxelCoord{ 10, 1, 10 } );
    (void)fluid.step( fixture._world );
    SW_EXPECT_EQUAL( fixture._stone, fixture._world.getBlock( 10, 1, 10 ) );
}

SW_TEST_CASE( VoxelBlueprintTest, CapturesSolidCellsRelativeToTheAnchor )
{
    VoxelFixture fixture;
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 8, 1, 8, fixture._stone ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 9, 2, 8, fixture._glass ) );
    VoxelBlueprint blueprint;
    SW_EXPECT_EQUAL( uint32( 2 ), blueprint.capture( fixture._world, VoxelCoord{ 8, 1, 8 }, 2, 4 ) );
    SW_EXPECT_TRUE( blueprint.getCells()[0]._offset == ( VoxelCoord{ 0, 0, 0 } ) );
    SW_EXPECT_TRUE( blueprint.getCells()[1]._offset == ( VoxelCoord{ 1, 1, 0 } ) );
}

SW_TEST_CASE( VoxelMobTest, NightSpawnsMobsThatChaseStrikeAndBurnAtDawn )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    SpawnTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"(<SpawnTable pacing="Interval" minInterval="1" maxInterval="1" maxAlive="1"><Entry id="walker" weight="1"/></SpawnTable>)", "VoxelMobTest" ) );
    VoxelMobRules rules;
    rules._body             = VoxelBodyTestUtil::makeSettings();
    rules._health           = 4;
    rules._damage           = 2;
    rules._attackInterval   = Duration::fromSeconds( 1.0 );
    rules._attackRange      = 1.5f;
    rules._spawnMinDistance = 4.0f;
    rules._spawnMaxDistance = 6.0f;
    rules._spawnMaxLight    = 7;
    VoxelMobManager mobs;
    mobs.initialize( table, rules, 7u );
    const float3 target{ 16.5f, 1.01f, 16.5f };
    mobs.update( fixture._world, target, true, VoxelLight::kMaxLevel, 1.5f );
    SW_EXPECT_EQUAL( 0, mobs.getCount() ); // 낮의 트인 땅에는 생기지 않는다
    for ( int32 step = 0; step < 600 && mobs.getDealtDamage() == 0; ++step )
    {
        mobs.update( fixture._world, target, true, VoxelLight::kNightSkyLevel, 0.05f );
    }
    SW_REQUIRE_TRUE( mobs.getCount() == 1 );
    SW_EXPECT_EQUAL( 2, mobs.getDealtDamage() ); // 다가와 때렸다

    const float3  feet = mobs.getMobs()[0]._body.getPosition();
    float32       distance{ 0.0f };
    const uint32  spawnID = mobs.findHit( float3{ feet._x, feet._y + 1.0f, feet._z - 3.0f }, float3{ 0.0f, 0.0f, 1.0f }, 6.0f, distance );
    SW_REQUIRE_TRUE( spawnID != 0 );
    SW_EXPECT_NEAR( 3.0f - rules._body._halfWidth, distance, 0.01f );

    VoxelMobManager restored;
    restored.initialize( table, rules, 7u );
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( mobs, restored ) );
    SW_EXPECT_EQUAL( 1, restored.getCount() );

    mobs.update( fixture._world, target, true, VoxelLight::kMaxLevel, 0.05f );
    SW_EXPECT_EQUAL( 0, mobs.getCount() ); // 해가 뜨면 탄다
    SW_REQUIRE_TRUE( restored.hit( spawnID, 3 ) );
    SW_EXPECT_EQUAL( 1, restored.getCount() );
    SW_REQUIRE_TRUE( restored.hit( spawnID, 3 ) );
    SW_EXPECT_EQUAL( 0, restored.getCount() );

    // 섬을 불러오면 앞 섬의 몹을 걷는다. 준 피해의 합은 남아 플레이어가 줄어든 만큼 회복하지 않는다.
    mobs.add( 98u, target );
    mobs.add( 99u, target );
    SW_EXPECT_EQUAL( 2, mobs.getCount() );
    mobs.removeAll();
    SW_EXPECT_EQUAL( 0, mobs.getCount() );
    SW_EXPECT_EQUAL( 2, mobs.getDealtDamage() );
}

SW_TEST_CASE( VoxelRailCartTest, FollowsStraightTurnAndSlopesToTheDeadEnd )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    const VoxelBlockIndex rail = fixture.addBlock( "rail", false, false );
    for ( const VoxelCoord& cell : { VoxelCoord{ 2, 1, 2 }, VoxelCoord{ 3, 1, 2 }, VoxelCoord{ 4, 1, 2 }, VoxelCoord{ 4, 1, 3 }, VoxelCoord{ 4, 2, 4 }, VoxelCoord{ 4, 2, 5 }, VoxelCoord{ 4, 1, 6 } } )
    {
        SW_REQUIRE_TRUE( fixture._world.setBlock( cell, rail ) );
    }
    VoxelRailCart cart;
    cart.initialize( VoxelRailCartTestUtil::makeRules() );
    SW_EXPECT_FALSE( cart.place( fixture._world, rail, VoxelCoord{ 2, 2, 2 } ) ); // 레일이 아니다
    SW_REQUIRE_TRUE( cart.place( fixture._world, rail, VoxelCoord{ 2, 1, 2 } ) );
    cart.update( fixture._world, rail, float3{ 1.0f, 0.0f, 0.0f }, 0.05f );
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( cart, float3{ 2.5f, 1.0f, 2.5f } ) ); // 타지 않으면 밀리지 않는다
    SW_REQUIRE_TRUE( cart.board() );
    const float3 end{ 4.5f, 1.0f, 6.5f };
    for ( int32 step = 0; step < 600 && VoxelRailCartTestUtil::isAt( cart, end ) == false; ++step )
    {
        cart.update( fixture._world, rail, float3{ 1.0f, 0.0f, 0.0f }, 0.05f );
    }
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( cart, end ) );
    SW_EXPECT_NEAR( 0.0f, cart.getSpeed(), 0.001f );
    for ( int32 step = 0; step < 20; ++step )
    {
        cart.update( fixture._world, rail, float3{ 1.0f, 0.0f, 0.0f }, 0.05f );
    }
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( cart, end ) ); // 막다른 끝에서 계속 밀어도 되돌아가지 않는다
}

SW_TEST_CASE( VoxelRailCartTest, RollsBackDownAndStopsWhenTheRailIsRemoved )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    const VoxelBlockIndex rail = fixture.addBlock( "rail", false, false );
    for ( const VoxelCoord& cell : { VoxelCoord{ 2, 1, 2 }, VoxelCoord{ 3, 2, 2 }, VoxelCoord{ 4, 3, 2 } } )
    {
        SW_REQUIRE_TRUE( fixture._world.setBlock( cell, rail ) );
    }
    VoxelRailCart cart;
    cart.initialize( VoxelRailCartTestUtil::makeRules() );
    SW_REQUIRE_TRUE( cart.place( fixture._world, rail, VoxelCoord{ 2, 1, 2 } ) );
    SW_REQUIRE_TRUE( cart.board() );
    for ( int32 step = 0; step < 200 && cart.getPosition()._y < 1.3f; ++step )
    {
        cart.update( fixture._world, rail, float3{ 1.0f, 0.0f, 0.0f }, 0.05f );
    }
    SW_REQUIRE_TRUE( cart.getPosition()._y >= 1.3f );

    VoxelRailCart restored;
    restored.initialize( VoxelRailCartTestUtil::makeRules() );
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( cart, restored ) );
    SW_EXPECT_TRUE( restored.isRidden() );
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( restored, cart.getPosition() ) );

    for ( int32 step = 0; step < 200; ++step )
    {
        cart.update( fixture._world, rail, float3{}, 0.05f );
    }
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( cart, float3{ 2.5f, 1.0f, 2.5f } ) ); // 뒤로 굴러 처음 칸에 섰다

    SW_REQUIRE_TRUE( fixture._world.setBlock( VoxelCoord{ 3, 2, 2 }, kVoxelAirBlock ) );
    restored.update( fixture._world, rail, float3{ 1.0f, 0.0f, 0.0f }, 0.05f );
    SW_EXPECT_TRUE( VoxelRailCartTestUtil::isAt( restored, float3{ 2.5f, 1.0f, 2.5f } ) );
    SW_EXPECT_NEAR( 1.0f, restored.findDismountPosition( fixture._world )._y, 0.001f );
    SW_REQUIRE_TRUE( restored.remove() );
    SW_EXPECT_FALSE( restored.isRidden() );
}

SW_TEST_CASE( VoxelLightTest, RoofedCellsDarkenAndTorchesLight )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    VoxelLight light;
    light.compute( fixture._world, 0, 0, 32, 32 );
    SW_EXPECT_EQUAL( VoxelLight::kMaxLevel, light.getLevel( 8, 1, 8 ) );

    // 9x9 지붕 아래 가운데는 지붕 밖 하늘빛이 다섯 칸을 걸어 들어온다.
    for ( int32 z = 4; z <= 12; ++z )
    {
        for ( int32 x = 4; x <= 12; ++x )
        {
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 2, z, fixture._stone ) );
        }
    }
    light.compute( fixture._world, 0, 0, 32, 32 );
    SW_EXPECT_EQUAL( uint8( 10 ), light.getLevel( 8, 1, 8 ) );
    SW_EXPECT_EQUAL( uint8( 0 ), light.getLevel( 8, 2, 8 ) );

    VoxelBlockDef torch;
    torch._id                        = hashed_string( "torch" );
    torch._name                      = "torch";
    torch._bOpaque                   = false;
    torch._bSolid                    = false;
    torch._light                     = 14;
    const VoxelBlockIndex torchIndex = VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, torch ).value();
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 8, 1, 8, torchIndex ) );
    light.compute( fixture._world, 0, 0, 32, 32 );
    SW_EXPECT_EQUAL( uint8( 14 ), light.getLevel( 8, 1, 8 ) );
    SW_EXPECT_EQUAL( uint8( 13 ), light.getLevel( 9, 1, 8 ) );

    // 밤의 트인 하늘에서도 횃불은 하늘빛보다 밝다.
    light.compute( fixture._world, 0, 0, 32, 32, VoxelLight::computeSkyLevel( 22.0f ) );
    SW_EXPECT_EQUAL( VoxelLight::kNightSkyLevel, light.getLevel( 30, 1, 30 ) );
    SW_EXPECT_EQUAL( uint8( 14 ), light.getLevel( 8, 1, 8 ) );
    SW_EXPECT_EQUAL( VoxelLight::kMaxLevel, VoxelLight::computeSkyLevel( 12.0f ) );
}

/** @brief [VoxelLightTest] 하늘빛을 경계 칸에서만 번지게 해도 모든 칸의 광량이 "더 밝아지는 칸이 없을 때까지 되풀이" 한 기준과 같다(지붕 · 굴 · 월드 끝 · 횃불 · 불투명 광원, 낮과 밤) */
SW_TEST_CASE( VoxelLightTest, LevelsMatchTheRelaxedReference )
{
    VoxelFixture fixture;
    const auto   addLight = [&fixture]( const utf8* pID, bool bOpaque, int32 light )
    {
        VoxelBlockDef block;
        block._id      = hashed_string( pID );
        block._name    = pID;
        block._bOpaque = bOpaque;
        block._bSolid  = bOpaque;
        block._light   = light;
        return VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, block ).value();
    };
    const VoxelBlockIndex torch = addLight( "torch", false, 14 );
    const VoxelBlockIndex dim   = addLight( "dim", false, 3 ); // 밤 하늘빛보다 어둡다
    const VoxelBlockIndex lamp  = addLight( "lamp", true, 12 );
    fixture.layFloor( 0 );
    for ( int32 z = 0; z < 12; ++z )
    {
        for ( int32 x = 0; x < 12; ++x )
        {
            const bool bHole = x == 5 && z == 7;
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 5, z, bHole ? kVoxelAirBlock : fixture._stone ) );
            if ( x == 3 || z == 9 )
                SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 2, z, fixture._glass ) );
            if ( ( x * 7 + z * 5 ) % 11 == 0 )
                SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 1, z, fixture._stone ) );
        }
    }
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 9, 3, 2, torch ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 14, 1, 4, dim ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 2, 4, 10, lamp ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 13, 9, 13, torch ) ); // 가장 높은 블록 — 그 위로도 번진다

    constexpr int32 kSize      = 2 + VoxelLight::kReach * 2; // 결과 상자 2 x 2 와 둘레
    constexpr int32 kOrigin    = -VoxelLight::kReach;        // 월드 밖도 상자에 든다
    const auto      toIndex    = []( int32 x, int32 y, int32 z ) { return static_cast<size_t>( ( y * kSize + z ) * kSize + x ); };
    const uint8     arrSky[]   = { VoxelLight::kMaxLevel, VoxelLight::kNightSkyLevel };
    constexpr int32 kStep[][3] = {
        { 1, 0, 0 },
        { -1, 0, 0 },
        { 0, 1, 0 },
        { 0, -1, 0 },
        { 0, 0, 1 },
        { 0, 0, -1 }
    };
    for ( const uint8 sky : arrSky )
    {
        vector<uint8> listExpected( static_cast<size_t>( kSize * kSize * kVoxelChunkHeight ), uint8{} );
        vector<uint8> listOpaque( listExpected.size(), uint8{} );
        for ( int32 z = 0; z < kSize; ++z )
        {
            for ( int32 x = 0; x < kSize; ++x )
            {
                bool bOpen = true;
                for ( int32 y = kVoxelChunkHeight - 1; y >= 0; --y )
                {
                    const VoxelBlockIndex      block   = fixture._world.getBlock( kOrigin + x, y, kOrigin + z );
                    const VoxelBlockDef* const pBlock  = fixture._catalog.findBlock( block );
                    const bool                 bOpaque = pBlock != nullptr && pBlock->_bOpaque;
                    bOpen                              = bOpen && bOpaque == false;
                    listOpaque[toIndex( x, y, z )]     = bOpaque ? uint8{ 1 } : uint8{};
                    listExpected[toIndex( x, y, z )]   = MathUtil::max( bOpen ? sky : uint8{}, pBlock != nullptr ? static_cast<uint8>( pBlock->_light ) : uint8{} );
                }
            }
        }
        for ( bool bChanged = true; bChanged; )
        {
            bChanged = false;
            for ( int32 y = 0; y < kVoxelChunkHeight; ++y )
            {
                for ( int32 z = 0; z < kSize; ++z )
                {
                    for ( int32 x = 0; x < kSize; ++x )
                    {
                        const size_t cell = toIndex( x, y, z );
                        for ( const auto& step : kStep )
                        {
                            const int32 nextX   = x + step[0];
                            const int32 nextY   = y + step[1];
                            const int32 nextZ   = z + step[2];
                            const bool  bInside = 0 <= nextX && nextX < kSize && 0 <= nextZ && nextZ < kSize && 0 <= nextY && nextY < kVoxelChunkHeight;
                            if ( bInside == false || listOpaque[toIndex( nextX, nextY, nextZ )] != 0 )
                                continue;
                            uint8& next = listExpected[toIndex( nextX, nextY, nextZ )];
                            if ( listExpected[cell] <= next + 1 )
                                continue;
                            next     = static_cast<uint8>( listExpected[cell] - 1 );
                            bChanged = true;
                        }
                    }
                }
            }
        }

        VoxelLight light;
        light.compute( fixture._world, 0, 0, 2, 2, sky );
        uint32 wrongCount = 0;
        for ( int32 y = 0; y < kVoxelChunkHeight; ++y )
        {
            for ( int32 z = 0; z < kSize; ++z )
            {
                for ( int32 x = 0; x < kSize; ++x )
                {
                    if ( light.getLevel( kOrigin + x, y, kOrigin + z ) != listExpected[toIndex( x, y, z )] )
                        ++wrongCount;
                }
            }
        }
        SW_EXPECT_EQUAL( uint32( 0 ), wrongCount );
    }
}

SW_TEST_CASE( VoxelSignalTest, LeverPowersWireAndStickyPistonLiftsTheBlockAbove )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    const auto addRole = [&fixture]( const utf8* pID, VoxelSignalRole role )
    {
        VoxelBlockDef block;
        block._id     = hashed_string( pID );
        block._name   = pID;
        block._signal = role;
        return VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, block ).value();
    };
    const VoxelBlockIndex leverOff = addRole( "lever", VoxelSignalRole::LeverOff );
    const VoxelBlockIndex leverOn  = addRole( "lever_on", VoxelSignalRole::LeverOn );
    const VoxelBlockIndex wire     = addRole( "wire", VoxelSignalRole::Wire );
    const VoxelBlockIndex wireOn   = addRole( "wire_on", VoxelSignalRole::WireOn );
    const VoxelBlockIndex piston   = addRole( "piston", VoxelSignalRole::Piston );
    const VoxelBlockIndex pistonOn = addRole( "piston_on", VoxelSignalRole::PistonOn );
    VoxelSignal           signal;
    signal.setBlocks( fixture._catalog );
    const auto place = [&fixture, &signal]( const VoxelCoord& coord, VoxelBlockIndex block )
    {
        SW_REQUIRE_TRUE( fixture._world.setBlock( coord, block ) );
        signal.notifyEdit( fixture._world, coord );
    };
    const VoxelCoord   farFeet{ 20, 1, 20 };
    vector<VoxelCoord> listMoved;
    place( VoxelCoord{ 2, 1, 2 }, leverOff );
    place( VoxelCoord{ 3, 1, 2 }, wire );
    place( VoxelCoord{ 4, 1, 2 }, piston );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 4, 2, 2, fixture._stone ) );

    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_EQUAL( uint32( 0 ), signal.getPoweredCount() );
    SW_EXPECT_TRUE( listMoved.empty() );

    place( VoxelCoord{ 2, 1, 2 }, VoxelSignal::findToggled( fixture._catalog, leverOff ).value() );
    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_EQUAL( uint32( 3 ), signal.getPoweredCount() );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 1, 2 } ) == wireOn );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 4, 1, 2 } ) == pistonOn );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 4, 3, 2 } ) == fixture._stone );
    // 옮긴 두 칸을 알린다 — 부르는 쪽이 유체의 흐름 단계를 고친다
    SW_REQUIRE_TRUE( listMoved.size() == 2 );
    SW_EXPECT_TRUE( listMoved[0] == ( VoxelCoord{ 4, 2, 2 } ) && listMoved[1] == ( VoxelCoord{ 4, 3, 2 } ) );

    // 입력이 그대로인 걸음은 아무것도 바꾸지 않고 켜진 수를 그대로 둔다
    signal.step( fixture._world, farFeet, listMoved );
    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_TRUE( listMoved.empty() );
    SW_EXPECT_EQUAL( uint32( 3 ), signal.getPoweredCount() );

    place( VoxelCoord{ 2, 1, 2 }, VoxelSignal::findToggled( fixture._catalog, leverOn ).value() );
    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 4, 1, 2 } ) == piston );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 4, 2, 2 } ) == fixture._stone );
}

// 섬 바이트에는 회로 칸이 없다. 불러온 월드에서 칸을 다시 모으면 손대지 않아도 회로가 돈다.
SW_TEST_CASE( VoxelSignalTest, LoadedIslandCircuitRunsWithoutAnEdit )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    const auto addRole = [&fixture]( const utf8* pID, VoxelSignalRole role )
    {
        VoxelBlockDef block;
        block._id     = hashed_string( pID );
        block._name   = pID;
        block._signal = role;
        return VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, block ).value();
    };
    const VoxelBlockIndex leverOn = addRole( "lever_on", VoxelSignalRole::LeverOn );
    const VoxelBlockIndex wire    = addRole( "wire", VoxelSignalRole::Wire );
    const VoxelBlockIndex wireOn  = addRole( "wire_on", VoxelSignalRole::WireOn );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 2, 3, 5, leverOn ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 3, 5, wire ) );
    Archive written;
    fixture._world.writeState( written );
    Archive reader( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( fixture._world.readState( reader ) );

    VoxelSignal signal;
    signal.setBlocks( fixture._catalog );
    signal.collectCells( fixture._world );
    vector<VoxelCoord> listMoved;
    signal.step( fixture._world, VoxelCoord{ 20, 1, 20 }, listMoved );
    SW_EXPECT_EQUAL( uint32( 2 ), signal.getPoweredCount() );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 3, 5 } ) == wireOn );
}

// 피스톤은 단단하고 부술 수 있는 블록만 옮긴다. 기반암과 물은 밀리지 않고, 막고 있던 것이 사라지면 다음 걸음에 펴진다.
SW_TEST_CASE( VoxelSignalTest, PistonLeavesBedrockAndWaterInPlace )
{
    VoxelFixture fixture;
    fixture.layFloor( 0 );
    const VoxelBlockIndex bedrock = fixture.tryAddBlock( "bedrock", true, true, false ).value();
    const auto            addRole = [&fixture]( const utf8* pID, VoxelSignalRole role )
    {
        VoxelBlockDef block;
        block._id     = hashed_string( pID );
        block._name   = pID;
        block._signal = role;
        return VoxelBlockCatalogTestAccess::addBlock( fixture._catalog, block ).value();
    };
    const VoxelBlockIndex leverOn  = addRole( "lever_on", VoxelSignalRole::LeverOn );
    const VoxelBlockIndex piston   = addRole( "piston", VoxelSignalRole::Piston );
    const VoxelBlockIndex pistonOn = addRole( "piston_on", VoxelSignalRole::PistonOn );
    VoxelSignal           signal;
    signal.setBlocks( fixture._catalog );
    const auto place = [&fixture, &signal]( const VoxelCoord& coord, VoxelBlockIndex block )
    {
        SW_REQUIRE_TRUE( fixture._world.setBlock( coord, block ) );
        signal.notifyEdit( fixture._world, coord );
    };
    const VoxelCoord   farFeet{ 20, 1, 20 };
    vector<VoxelCoord> listMoved;
    place( VoxelCoord{ 2, 1, 2 }, leverOn );
    place( VoxelCoord{ 3, 1, 2 }, piston );
    place( VoxelCoord{ 2, 1, 6 }, leverOn );
    place( VoxelCoord{ 3, 1, 6 }, piston );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 2, 2, bedrock ) );
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 2, 6, fixture._water ) );

    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_TRUE( listMoved.empty() );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 2, 2 } ) == bedrock );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 1, 2 } ) == piston );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 2, 6 } ) == fixture._water );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 1, 6 } ) == piston );

    // 물이 마르면(회로 블록이 아닌 칸이라 알림이 없다) 피스톤 위 칸이 입력이라 다음 걸음이 다시 계산한다
    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, 3, 2, 6, kVoxelAirBlock ) );
    signal.step( fixture._world, farFeet, listMoved );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 1, 6 } ) == pistonOn );
    SW_EXPECT_TRUE( fixture._world.getBlock( VoxelCoord{ 3, 1, 2 } ) == piston );
}

SW_TEST_FILE_END()
