#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Scene/SceneContentPreload.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMeshCollisionAsset )

using namespace sw;

namespace
{
    /** @struct MeshCollisionAssetTestAccess @brief `MeshCollisionAsset` 의 비공개 함수를 테스트에 엽니다. */
    struct MeshCollisionAssetTestAccess
    {
        static constexpr const utf8* kMakeBytes = "makeBytes";
        static constexpr const utf8* kReadFromBytes = "readFromBytes";

        static void makeBytes( const MeshCollisionAsset& self, vector<uint8>& outBytes ) { test::ReflectedMethod<void( vector<uint8>& )>::call( self, kMakeBytes, outBytes ); }
        static bool readFromBytes( MeshCollisionAsset& self, const uint8* pData, size_t size ) { return test::ReflectedMethod<bool( const uint8*, size_t )>::call( self, kReadFromBytes, pData, size ); }
    };

    struct MeshCollisionTestUtil
    {
        /** @brief 변을 나눠 쓰는 사각형(정점 여섯, 구간 `floor`)과 넓이 없는 삼각형 하나, 떨어진 삼각형 하나(구간 `step`)인 메시입니다. */
        static MeshAssetData makeMesh()
        {
            MeshAssetData mesh{};
            const float3  arrPosition[] = {
                float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 1.0f },
                float3{ 5.0f, 1.0f, 0.0f }, float3{ 6.0f, 1.0f, 0.0f }, float3{ 5.0f, 1.0f, 1.0f },
            };
            for ( const float3& position : arrPosition )
            {
                mesh._listVertex.push_back( MeshVertex::make( position, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
            }
            mesh._listIndex = { 0, 1, 2, 1, 3, 2, 3, 4, 5, 6, 7, 8 }; // 둘째 삼각형은 정점 1 과 3 이 같은 자리다
            mesh._listSection.push_back( makeSection( "floor", 0, 9 ) );
            mesh._listSection.push_back( makeSection( "step", 9, 3 ) );
            return mesh;
        }

        static MeshSection makeSection( const utf8* pName, uint32 firstIndex, uint32 indexCount )
        {
            MeshSection section;
            section._name       = hashed_string( pName );
            section._firstIndex = firstIndex;
            section._indexCount = indexCount;
            return section;
        }

        /**
         * @brief @p shape 바디 하나만 있는 씬에 위에서 격자로 광선을 쏩니다. 맞지 않은 광선은 `_fraction` 이 음수입니다.
         * @details 면 셰이프는 정적, 부피 셰이프는 동적 바디다 — @p outMass 로 되살린 껍질의 밀도까지 견준다.
         */
        static bool castGrid( const PhysicsShapeDesc3D& shape, vector<PhysicsCastHit3D>& outListHit, float32& outMass )
        {
            const PhysicsSubsystem&             system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
            const unique_ptr<IPhysicsScene3D>   pScene = PhysicsBackend::createScene3D( system.getSettings() );
            if ( pScene == nullptr )
                return false;
            PhysicsBodyDesc3D desc;
            desc._listShape.push_back( shape );
            desc._type                   = shape.isTriangleSurface() ? PhysicsBodyType::Static : PhysicsBodyType::Dynamic;
            const PhysicsBodyHandle body = pScene->createBody( desc );
            if ( body.isValid() == false )
                return false;
            outMass = pScene->getBodyMass( body );
            constexpr float32 kStep   = 0.25f;
            constexpr uint32  kCountX = 26; // x -0.125 ~ 6.125 — 바닥 사각형과 계단 삼각형을 덮는다
            constexpr uint32  kCountZ = 5;
            outListHit.clear();
            for ( uint32 x = 0; x < kCountX; ++x )
            {
                for ( uint32 z = 0; z < kCountZ; ++z )
                {
                    const float3     origin{ static_cast<float32>( x ) * kStep - 0.125f, 5.0f, static_cast<float32>( z ) * kStep - 0.125f };
                    PhysicsCastHit3D hit;
                    if ( pScene->raycast( origin, float3{ 0.0f, -1.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) == false )
                        hit._fraction = -1.0f;
                    outListHit.push_back( hit );
                }
            }
            return true;
        }
    };
    using Util = MeshCollisionTestUtil;
} // namespace

/**
 * @brief [MeshCollisionAssetTest] 같은 자리의 정점은 한 점이 되고 넓이 없는 삼각형은 빠지며, 구간은 남은 삼각형을 가리킨다
 * @details 음성 대조: 구간을 메시의 자리 그대로 옮기면 빠진 삼각형만큼 밀려 `step` 이 없는 자리를 가리킨다.
 */
SW_TEST_CASE( MeshCollisionAssetTest, WeldsAndRebasesSections )
{
    const MeshCollisionAsset asset = MeshCollisionAsset::makeFromMesh( Util::makeMesh() );
    SW_EXPECT_EQUAL( size_t{ 7 }, asset._listPoint.size() );
    SW_EXPECT_EQUAL( size_t{ 9 }, asset._listIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 9 }, asset.findIndices( hashed_string{} ).size() );
    SW_EXPECT_EQUAL( size_t{ 6 }, asset.findIndices( hashed_string( "floor" ) ).size() );
    const span<const uint32> listStep = asset.findIndices( hashed_string( "step" ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listStep.size() );
    for ( const uint32 index : listStep )
    {
        SW_EXPECT_EQUAL( 1.0f, asset._listPoint[index]._y );
    }
    SW_EXPECT_TRUE( asset.findIndices( hashed_string( "roof" ) ).empty() );
}

/** @brief [MeshCollisionAssetTest] 쓴 바이트를 읽으면 같은 값이고, 잘린 바이트와 범위 밖 인덱스는 거절하며 앞 내용을 지킨다 */
SW_TEST_CASE( MeshCollisionAssetTest, BytesRoundTripAndRejectDamage )
{
    const MeshCollisionAsset asset = MeshCollisionAsset::makeFromMesh( Util::makeMesh() );
    vector<uint8>            bytes;
    MeshCollisionAssetTestAccess::makeBytes( asset, bytes );
    MeshCollisionAsset reread;
    SW_REQUIRE_TRUE( MeshCollisionAssetTestAccess::readFromBytes( reread, bytes.data(), bytes.size() ) );
    SW_EXPECT_TRUE( reread._listPoint == asset._listPoint );
    SW_EXPECT_TRUE( reread._listIndex == asset._listIndex );
    SW_REQUIRE_EQUAL( asset._listSection.size(), reread._listSection.size() );
    SW_EXPECT_TRUE( reread._listSection[1]._name == hashed_string( "step" ) );
    SW_EXPECT_EQUAL( asset._listSection[1]._firstIndex, reread._listSection[1]._firstIndex );

    SW_EXPECT_LOG( "MeshCollisionAsset.Malformed" );
    SW_EXPECT_FALSE( MeshCollisionAssetTestAccess::readFromBytes( reread, bytes.data(), bytes.size() - 1 ) );
    MeshCollisionAsset damaged = asset;
    damaged._listIndex[0]      = 100;
    MeshCollisionAssetTestAccess::makeBytes( damaged, bytes );
    SW_EXPECT_LOG( "MeshCollisionAsset.Malformed" );
    SW_EXPECT_FALSE( MeshCollisionAssetTestAccess::readFromBytes( reread, bytes.data(), bytes.size() ) );
    SW_EXPECT_TRUE( reread._listIndex == asset._listIndex );

    // 다른 물리 라이브러리 판으로 구운 파일은 읽지 않는다.
    MeshCollisionAsset stale = asset;
    ++stale._cookVersion;
    MeshCollisionAssetTestAccess::makeBytes( stale, bytes );
    SW_EXPECT_LOG( "MeshCollisionAsset.Malformed" );
    SW_EXPECT_FALSE( MeshCollisionAssetTestAccess::readFromBytes( reread, bytes.data(), bytes.size() ) );

    // 깨진 구운 바이트는 백엔드에 넘기기 전에 거절한다(Jolt 는 검사하지 않고 죽는다).
    MeshCollisionAsset corrupt = asset;
    SW_REQUIRE_FALSE( corrupt._cookedMesh.empty() );
    corrupt._cookedMesh[0] = static_cast<uint8>( corrupt._cookedMesh[0] ^ 0xFFu );
    MeshCollisionAssetTestAccess::makeBytes( corrupt, bytes );
    SW_EXPECT_LOG( "MeshCollisionAsset.Malformed" );
    SW_EXPECT_FALSE( MeshCollisionAssetTestAccess::readFromBytes( reread, bytes.data(), bytes.size() ) );
}

/**
 * @brief [MeshCollisionAssetTest] 쿠킹은 같은 메시면 같은 바이트이고, 되살린 셰이프(삼각 메시 전체 · 구간 · 볼록 껍질)는 같은 점으로 그 자리에서 지은 셰이프와 광선 결과 · 재질 · 질량이 같다
 */
SW_TEST_CASE( MeshCollisionAssetTest, CookedShapesAnswerLikeBuiltShapes )
{
    const test::ScopedScratchDomain domain;
    const string                    collisionID = test::ScopedScratchDomain::makeID( "cooked.meshcollision" ).str();
    const MeshCollisionAsset        asset       = MeshCollisionAsset::makeFromMesh( Util::makeMesh() );
    vector<uint8>                   bytes;
    vector<uint8>                   bytesAgain;
    MeshCollisionAssetTestAccess::makeBytes( asset, bytes );
    MeshCollisionAssetTestAccess::makeBytes( MeshCollisionAsset::makeFromMesh( Util::makeMesh() ), bytesAgain );
    SW_EXPECT_TRUE( bytes == bytesAgain );
    SW_REQUIRE_TRUE( asset.saveToFile( domain.makeDiskPath( "cooked.meshcollision" ) ) );

    struct Case
    {
        PhysicsShapeType3D _type;
        const utf8*        _pSection;
    };
    const Case arrCase[] = {
        { PhysicsShapeType3D::TriangleMesh,     ""},
        { PhysicsShapeType3D::TriangleMesh, "step"},
        {   PhysicsShapeType3D::ConvexHull,     ""},
    };
    for ( const Case& testCase : arrCase )
    {
        PhysicsShapeDesc3D cooked;
        cooked._type          = testCase._type;
        cooked._meshCollision = AssetRef<MeshCollisionAsset>( collisionID );
        cooked._meshSection   = hashed_string( testCase._pSection );
        PhysicsShapeDesc3D built;
        built._type                        = testCase._type;
        built._listPoint                   = asset._listPoint;
        const span<const uint32> listIndex = asset.findIndices( hashed_string( testCase._pSection ) );
        built._listIndex.assign( listIndex.begin(), listIndex.end() );
        SW_REQUIRE_FALSE( cooked.loadGeometry()._cooked.empty() );
        SW_REQUIRE_TRUE( built.loadGeometry()._cooked.empty() );

        vector<PhysicsCastHit3D> listCookedHit;
        vector<PhysicsCastHit3D> listBuiltHit;
        float32                  cookedMass = 0.0f;
        float32                  builtMass  = 0.0f;
        SW_REQUIRE_TRUE( Util::castGrid( cooked, listCookedHit, cookedMass ) );
        SW_REQUIRE_TRUE( Util::castGrid( built, listBuiltHit, builtMass ) );
        SW_EXPECT_EQUAL( builtMass, cookedMass );
        SW_REQUIRE_EQUAL( listBuiltHit.size(), listCookedHit.size() );
        uint32 hitCount = 0;
        for ( size_t index = 0; index < listBuiltHit.size(); ++index )
        {
            hitCount += listBuiltHit[index]._fraction >= 0.0f ? 1u : 0u;
            SW_EXPECT_EQUAL( listBuiltHit[index]._fraction, listCookedHit[index]._fraction );
            SW_EXPECT_TRUE( listBuiltHit[index]._normal == listCookedHit[index]._normal );
            SW_EXPECT_TRUE( listBuiltHit[index]._material == listCookedHit[index]._material );
        }
        SW_EXPECT_TRUE( hitCount > 0 );
    }
}

/**
 * @brief [MeshCollisionAssetTest] 실행 중에 구운 볼록 껍질(파괴 잎 셰이프)은 삼각형이 없어도 셰이프가 되고, 같은 점으로 그 자리에서 지은 껍질과 광선 결과 · 질량이 같다. 못 짓는 점이면 껍질이 빈다
 * @details 음성 대조: `loadGeometry` 가 볼록 껍질에도 삼각형을 요구하면 구운 껍질의 바디가 만들어지지 않는다.
 */
SW_TEST_CASE( MeshCollisionAssetTest, RuntimeHullAnswersLikeBuiltHull )
{
    PhysicsShapeDesc3D built;
    built._type = PhysicsShapeType3D::ConvexHull;
    for ( uint32 corner = 0; corner < 8; ++corner )
    {
        built._listPoint.push_back( float3{ ( corner & 1u ) != 0 ? 3.0f : 0.0f, ( corner & 2u ) != 0 ? 1.0f : 0.0f, ( corner & 4u ) != 0 ? 1.0f : 0.0f } );
    }
    PhysicsShapeDesc3D cooked;
    cooked._type       = PhysicsShapeType3D::ConvexHull;
    cooked._pBuiltMesh = sw::make_shared<MeshCollisionAsset>( MeshCollisionAsset::makeConvexHull( built._listPoint ) );
    SW_REQUIRE_FALSE( cooked.loadGeometry()._cooked.empty() );

    vector<PhysicsCastHit3D> listCookedHit;
    vector<PhysicsCastHit3D> listBuiltHit;
    float32                  cookedMass = 0.0f;
    float32                  builtMass  = 0.0f;
    SW_REQUIRE_TRUE( Util::castGrid( cooked, listCookedHit, cookedMass ) );
    SW_REQUIRE_TRUE( Util::castGrid( built, listBuiltHit, builtMass ) );
    SW_EXPECT_EQUAL( builtMass, cookedMass );
    SW_REQUIRE_EQUAL( listBuiltHit.size(), listCookedHit.size() );
    uint32 hitCount = 0;
    for ( size_t index = 0; index < listBuiltHit.size(); ++index )
    {
        hitCount += listBuiltHit[index]._fraction >= 0.0f ? 1u : 0u;
        SW_EXPECT_EQUAL( listBuiltHit[index]._fraction, listCookedHit[index]._fraction );
        SW_EXPECT_TRUE( listBuiltHit[index]._normal == listCookedHit[index]._normal );
    }
    SW_EXPECT_TRUE( hitCount > 0 );

    SW_EXPECT_TRUE( MeshCollisionAsset::makeConvexHull( {} )._cookedHull.empty() );
}

/**
 * @brief [MeshCollisionAssetTest] 강체 셰이프의 충돌 에셋은 씬 미리 읽기 목록에 들고, 미리 읽은 동안 캐시가 쥐어 셰이프가 파일을 읽지 않는다. 구간이 없으면 오류를 남기고 빈 창이다
 * @details 음성 대조: 칸이 미리 읽기 목록에 없으면 첫 바디가 게임 스레드에서 파일을 읽는다.
 */
SW_TEST_CASE( MeshCollisionAssetTest, PreloadHoldsTheCollisionOfABody )
{
    const test::ScopedScratchDomain domain;
    const string                    collisionID = test::ScopedScratchDomain::makeID( "floor.meshcollision" ).str();
    SW_REQUIRE_TRUE( MeshCollisionAsset::makeFromMesh( Util::makeMesh() ).saveToFile( domain.makeDiskPath( "floor.meshcollision" ) ) );

    PhysicsShapeDesc3D shape;
    shape._type          = PhysicsShapeType3D::TriangleMesh;
    shape._meshCollision = AssetRef<MeshCollisionAsset>( collisionID );
    shape._meshSection   = hashed_string( "step" );
    GameObjectManager         manager;
    RigidBodyComponent* const pBody = manager.createGameObject( hashed_string( "Floor" ) )->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    pBody->setShapes( { shape } );
    vector<string> listPath;
    ComponentAssetPathUtil::forEachAssetPath( *pBody, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&listPath]( const ComponentAssetPathUtil::Value& value )
    { listPath.push_back( string( value.getPath() ) ); } ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listPath, collisionID ) );

    const AssetCacheBase* const pCache = SharedAssetCacheLookup::findCache( SharedAssetCache<MeshCollisionAsset>::kAssetTypeName );
    SW_REQUIRE_TRUE( pCache != nullptr );
    SW_REQUIRE_FALSE( pCache->isCached( collisionID ) );
    SceneContentPreload preload;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    { return preload.update( {}, { collisionID } ); } ) );
    SW_EXPECT_TRUE( pCache->isCached( collisionID ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, shape.loadGeometry()._listIndex.size() );

    shape._meshSection = hashed_string( "roof" );
    SW_EXPECT_LOG( "PhysicsShapeDesc3D.MeshCollisionUnusable" );
    SW_EXPECT_TRUE( shape.loadGeometry()._listPoint.empty() );
}

SW_TEST_FILE_END()
