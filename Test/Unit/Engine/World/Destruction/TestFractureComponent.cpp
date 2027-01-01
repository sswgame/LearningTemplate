#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/PhysicsHandle.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Destruction/FractureComponent.h"
#include "Engine/World/Destruction/FractureSettings.h"
#include "Engine/World/Destruction/PolygonFractureUtil.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief 2 m 벽을 자산 파일 없이 쪼개고, 붙은 조각의 형태가 바뀌었다는 알림을 세는 테스트 파괴물입니다. */
    REFLECT( HideInMenu )
    class AnchoredShapeCountTestComponent : public FractureBaseComponent
    {
    public:
        REFLECT_BODY();
        shared_ptr<const FractureAsset> _sharedAsset{};    ///< 있으면 새로 쪼개지 않고 이 에셋을 쓴다(파일 에셋을 나눠 받은 파괴물)
        uint32                          _changeCount{ 0 }; ///< `onAnchoredShapeChanged` 를 받은 수

        explicit AnchoredShapeCountTestComponent( GameObject& owner )
            : FractureBaseComponent( owner )
        {
        }

        static shared_ptr<FractureAsset> makeWallAsset()
        {
            const vector<float2> listBorder{
                float2{-1.0f, 0.0f},
                float2{ 1.0f, 0.0f},
                float2{ 1.0f, 2.0f},
                float2{-1.0f, 2.0f}
            };
            FractureSettings settings;
            settings._pieceCount            = 12;
            shared_ptr<FractureAsset> asset = sw::make_shared<FractureAsset>();
            return PolygonFractureUtil::fracture( listBorder, settings, *asset ).has_value() ? asset : nullptr;
        }

    protected:
        bool uses2DPhysics() const override { return true; }
        void onAnchoredShapeChanged() override { ++_changeCount; }

        shared_ptr<const FractureAsset> loadFracture() override { return _sharedAsset != nullptr ? _sharedAsset : makeWallAsset(); }
    };

    /** @brief `.fracture` 파일을 읽는 길은 3D 그대로이고 물리만 2D 인 테스트 파괴물입니다(파일은 `AnchoredShapeCountTestComponent::makeWallAsset` 의 평평한 벽이다). */
    REFLECT( HideInMenu )
    class FileFractureTestComponent : public FractureComponent
    {
    public:
        REFLECT_BODY();
        explicit FileFractureTestComponent( GameObject& owner )
            : FractureComponent( owner )
        {
        }

    protected:
        bool uses2DPhysics() const override { return true; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestFractureComponent )
using namespace sw;

namespace
{
    /** @struct FractureBaseComponentTestAccess @brief `FractureBaseComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FractureBaseComponentTestAccess
    {
        static constexpr const utf8* kMakeEventGroupPose = "makeEventGroupPose";
        static constexpr const utf8* kFindGroupOfBody = "findGroupOfBody";

        using GroupBodies = FractureBaseComponent::GroupBodies;
        using GroupState  = GroupBodies::GroupState;

        static const GroupBodies&          getGroupBodies( const FractureBaseComponent& self ) { return test::ReflectedFieldRead::readReference<GroupBodies>( self, "_groupBodies" ); }
        static uint32                      countDynamicBodies( const FractureBaseComponent& self )
        {
            return static_cast<uint32>( ContainerUtil::countIf( test::ReflectedFieldRead::readReference<vector<GroupState>>( getGroupBodies( self ), "_listGroup" ), []( const GroupState& group ) { return group._body.isValid(); } ) );
        }
        static uint32 countStaticBodies( const FractureBaseComponent& self )
        {
            return static_cast<uint32>( ContainerUtil::countIf( test::ReflectedFieldRead::readReference<vector<PhysicsBodyHandle>>( getGroupBodies( self ), "_listLeafStaticBody" ), []( const PhysicsBodyHandle& body ) { return body.isValid(); } ) );
        }
        static optional<FractureGroupPose> makeEventGroupPose( const GroupState* pHit, const WorldOrigin& origin ) { return test::ReflectedMethod<optional<FractureGroupPose>( const GroupState*, const WorldOrigin& )>::callStatic<GroupBodies>( kMakeEventGroupPose, pHit, origin ); }
        static optional<uint32>            findGroupOfBody( const FractureBaseComponent& self, PhysicsBodyHandle body ) { return test::ReflectedMethod<optional<uint32>( const DestructionState&, PhysicsBodyHandle )>::call( getGroupBodies( self ), kFindGroupOfBody, self.getState(), body ); }
    };

    /** @brief 겉면과 안쪽 면이 모두 있는 벽 에셋입니다(2D 쪼개기는 겉면만 내므로 삼각형을 번갈아 안쪽 면으로 적는다). */
    shared_ptr<const FractureAsset> makeTwoSlotWallAsset()
    {
        shared_ptr<FractureAsset> asset = AnchoredShapeCountTestComponent::makeWallAsset();
        if ( asset == nullptr )
            return nullptr;
        for ( size_t triangle = 0; triangle < asset->_listTriangleSlot.size(); triangle += 2 )
        {
            asset->_listTriangleSlot[triangle] = static_cast<uint8>( FractureSurfaceSlot::Interior );
        }
        return asset;
    }

    /** @brief 정점(탄젠트 포함)과 인덱스가 비트까지 같으면 true 입니다. */
    bool isSameGeometry( const Mesh& lhs, const Mesh& rhs )
    {
        const vector<MeshVertex>& listLeft  = lhs.getCPUView().getVertices();
        const vector<MeshVertex>& listRight = rhs.getCPUView().getVertices();
        return listLeft.empty() == false && listLeft.size() == listRight.size() && Memory::compare( listLeft.data(), listRight.data(), listLeft.size() * sizeof( MeshVertex ) ) == 0 &&
               lhs.getIndices() == rhs.getIndices();
    }

    /** @brief 플레이를 시작하고 두 프레임을 돌려 파괴물의 상태를 세웁니다. 그동안만 읽기를 요청한 자리에서 끝낸다 — 상태가 서는 프레임이 워커에 달리지 않는다. */
    void beginPlayWithReadyState( GameObjectManager& manager )
    {
        const test::ScopedDeterministicRunPolicy policy{ true };
        manager.beginPlay();
        test::PhysicsTestBodies::runFrames( manager, 2 );
    }

    /** @brief 워커가 아직 집지 않은 읽기입니다. 누가 `wait` 로 집어 실행했는지 횟수로 봅니다. */
    class QueuedLoadOperation final : public AssetLoadOperation
    {
    public:
        uint32 _loadCount;

        QueuedLoadOperation()
            : AssetLoadOperation{ "Queued", "test/queued", MemoryTag::EngineMisc }
            , _loadCount{ 0 }
        {
        }

    protected:
        expected<void> runLoad() override
        {
            ++_loadCount;
            return {};
        }
    };
} // namespace

// FractureComponentTest — 파괴 컴포넌트의 질의는 엔진(씬 · 물리) 없이 정해진다.

/**
 * @brief [FractureComponentTest] 무효 바디 · 모르는 바디의 그룹은 그룹 번호 0 이 아니라 비어 있다
 */
SW_TEST_CASE( FractureComponentTest, UnknownBodyHasNoGroup )
{
    sw::GameObject componentOwner;
    const sw::FractureComponent component{ componentOwner };
    SW_EXPECT_FALSE( FractureBaseComponentTestAccess::findGroupOfBody( component, sw::PhysicsBodyHandle{} ).has_value() );
    SW_EXPECT_FALSE( FractureBaseComponentTestAccess::findGroupOfBody( component, sw::PhysicsBodyHandle::fromPacked( ( uint64( 1 ) << 32 ) | 7u ) ).has_value() );
}

/**
 * @brief [FractureComponentTest] 맞은 그룹이 없거나 앵커 그룹이면 사건 자세는 그룹 번호 0 이 아니라 비어 있고, 떨어진 그룹이면 그 번호와 자세가 담긴다
 */
SW_TEST_CASE( FractureComponentTest, EventGroupPoseIsEmptyWithoutFallenGroup )
{
    SW_EXPECT_FALSE( FractureBaseComponentTestAccess::makeEventGroupPose( nullptr, sw::WorldOrigin{} ).has_value() );
    FractureBaseComponentTestAccess::GroupState runtime;
    runtime._groupID   = 4;
    runtime._position  = sw::float3{ 1.0f, 2.0f, 3.0f };
    runtime._bAnchored = SW_TRUE;
    SW_EXPECT_FALSE( FractureBaseComponentTestAccess::makeEventGroupPose( &runtime, sw::WorldOrigin{} ).has_value() );
    runtime._bAnchored                             = SW_FALSE;
    const sw::optional<sw::FractureGroupPose> pose = FractureBaseComponentTestAccess::makeEventGroupPose( &runtime, sw::WorldOrigin{
                                                                                                                            sw::double3{ 100.0, 0.0, 0.0 }
    } );
    SW_REQUIRE_TRUE( pose.has_value() );
    SW_EXPECT_EQUAL( pose->_groupID, 4u );
    SW_EXPECT_EQUAL( pose->_position._x, 101.0f ); // 보내는 자리는 절대다
    SW_EXPECT_EQUAL( pose->_position._y, 2.0f );
}

/**
 * @brief [FractureComponentTest] 되돌린 부서진 상태는 시작하는 물리 프레임까지 보관되고 그 동안은 그 바이트가 곧 상태다. 맞은 적 없는 것은 보관할 것이 없다
 */
SW_TEST_CASE( FractureComponentTest, RestoredStateWaitsForTheFirstPhysicsFrame )
{
    sw::GameObject intactOwner;
    const sw::FractureComponent intact{ intactOwner };
    sw::vector<uint8>           bytes       = sw::StateBytesTestUtil::computeStateBytes( intact );
    const sw::vector<uint8>     intactBytes = bytes;
    sw::GameObject restoredOwner;
    sw::FractureComponent   restored{ restoredOwner };
    sw::ComponentStateCodec::restoreComponent( restored, std::move( bytes ) );
    SW_EXPECT_FALSE( restored.hasPendingDamage() );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::computeStateBytes( restored ) == intactBytes );

    sw::Archive broken;
    broken.writeFormatHeader( sw::StateFormatDesc{ "FRST" } );
    broken << sw::vector<uint8>{ 1, 2, 3 };
    sw::vector<uint8> snapshot;
    broken.writeData( snapshot );
    const sw::vector<uint8> expected = snapshot;
    sw::ComponentStateCodec::restoreComponent( restored, std::move( snapshot ) );
    SW_EXPECT_TRUE( restored.hasPendingDamage() );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::computeStateBytes( restored ) == expected );
}

/**
 * @brief [FractureComponentTest] 잠들어 바디를 뺀 덩어리는 컴파운드 셰이프도 놓고, 조각 자세는 그 그룹의 자세와 맞는다
 * @details 2 m 벽을 0.1 배로 두어 남은 덩어리의 부피가 `keepCollisionVolume` 보다 작다. 모서리만 깨면 나머지 잎이 한 덩어리(컴파운드)로 남는다.
 */
SW_TEST_CASE( FractureComponentTest, RestingDebrisReleasesItsShapeWithItsBody )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true }; // 피해를 나누지 않고 다음 프레임에 모두 적용한다
    GameObjectManager                        manager;
    SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox2D( *manager.createGameObject( hashed_string( "Floor" ) ), float3{ 0.0f, -0.5f, 0.0f }, float2{ 10.0f, 0.5f },
                                                            PhysicsBodyType::Static, false ) );
    const TypeInfo* pType = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( hashed_string( "sw::Fracture2DComponent" ) );
    SW_REQUIRE_NOT_NULL( pType );
    GameObject* pWall = manager.createGameObject( hashed_string( "Wall" ) );
    SW_REQUIRE_NOT_NULL( pType->_addComponent( pWall ) );
    FractureBaseComponent* pFracture = pWall->getComponent<FractureBaseComponent>();
    SW_REQUIRE_NOT_NULL( pFracture );
    pFracture->setProfilePath( "engine/destruction/default.destruction.xml" );
    pFracture->setLocalScale( float3{ 0.1f, 0.1f, 0.1f } );

    beginPlayWithReadyState( manager );
    const vector<BoneTransform> listRest = pFracture->getPiecePoses(); // 온전한 동안은 이동이 곧 조각 중심이다
    SW_REQUIRE_TRUE( listRest.empty() == false );
    pFracture->applyRadialDamageAtWorld( float3{ 0.1f, 0.2f, 0.0f }, 0.06f, 100000.0f, 0.0f );
    bool    bSawCompound = false;
    float32 worstError   = 0.0f; // 조각 자세와 그룹 자세로 다시 구한 값의 가장 큰 차이(메시 공간)
    float32 farthestMove = 0.0f;
    using GroupState                                      = FractureBaseComponentTestAccess::GroupState;
    const FractureBaseComponent::GroupBodies& groupBodies = FractureBaseComponentTestAccess::getGroupBodies( *pFracture );
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        test::PhysicsTestBodies::runFrames( manager, 1 );
        for ( const GroupState& group : test::ReflectedFieldRead::readReference<vector<GroupState>>( groupBodies, "_listGroup" ) )
        {
            bSawCompound = bSawCompound || group._shape.isValid();
            SW_EXPECT_TRUE( group._body.isValid() || group._shape.isValid() == false );
        }
        if ( pFracture->isFractured() == false )
            continue;
        const vector<GroupState>&                listGroup     = test::ReflectedFieldRead::readReference<vector<GroupState>>( groupBodies, "_listGroup" );
        const vector<uint32>&                    listGroupIndex = test::ReflectedFieldRead::readReference<vector<uint32>>( groupBodies, "_listGroupOfLeaf" );
        const FractureBaseComponent::ObjectPose& objectPose    = groupBodies.getObjectPose();
        const quaternion                         inverseObject = objectPose._rotation.inverse();
        const vector<BoneTransform>&             listPose      = pFracture->getPiecePoses();
        SW_REQUIRE_TRUE( listPose.size() == listRest.size() );
        for ( size_t leaf = 0; leaf < listPose.size() && leaf < listGroupIndex.size(); ++leaf )
        {
            if ( listGroupIndex[leaf] >= listGroup.size() )
                continue;
            const GroupState&         group    = listGroup[listGroupIndex[leaf]];
            const float3              offset   = float3::transform( group._position - objectPose._position, inverseObject ) / objectPose._scale;
            const float3              expected = float3::transform( listRest[leaf]._translation, inverseObject * group._rotation ) + offset;
            const float32             scale    = group._bGone == SW_TRUE ? 0.0f : group._fade;
            worstError                         = MathUtil::max( worstError, float3::getDistance( expected, listPose[leaf]._translation ) );
            worstError                         = MathUtil::max( worstError, MathUtil::abs( scale - listPose[leaf]._scale._x ) );
            farthestMove                       = MathUtil::max( farthestMove, float3::getDistance( listRest[leaf]._translation, listPose[leaf]._translation ) );
        }
    }
    SW_EXPECT_NEAR( 0.0f, worstError, 1.0e-3f );
    SW_EXPECT_TRUE( farthestMove > 0.1f ); // 떨어진 그룹이 실제로 움직였다
    SW_EXPECT_TRUE( pFracture->isFractured() );
    SW_EXPECT_TRUE( bSawCompound );
    SW_EXPECT_EQUAL( FractureBaseComponentTestAccess::countDynamicBodies( *pFracture ), 0u );
}

/**
 * @brief [FractureComponentTest] 결함: 스냅샷(세이브 · 네트워크)으로 부서진 벽은 붙은 조각의 형태가 바뀌었다고 알리지 않아 내비메시가 온전한 벽으로 남았다
 * @details 음성 대조: `applySnapshotNow` 가 `onAnchoredShapeChanged` 를 부르지 않으면 받은 쪽의 수가 0 에 머문다.
 */
SW_TEST_CASE( FractureComponentTest, AppliedSnapshotReportsTheAnchoredShape )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true }; // 피해를 나누지 않고 다음 프레임에 모두 적용한다
    GameObjectManager                        manager;
    AnchoredShapeCountTestComponent*         pSource   = manager.createGameObject( hashed_string( "Source" ) )->addComponent<AnchoredShapeCountTestComponent>();
    AnchoredShapeCountTestComponent*         pReceiver =manager.createGameObject( hashed_string( "Receiver" ) )->addComponent<AnchoredShapeCountTestComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    SW_REQUIRE_NOT_NULL( pReceiver );
    for ( AnchoredShapeCountTestComponent* pWall : { pSource, pReceiver } )
    {
        pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
        pWall->setAnchorMode( FractureAnchorMode::Bottom );
    }
    pReceiver->setAuthority( false );
    beginPlayWithReadyState( manager );
    SW_REQUIRE_TRUE( pSource->isStateReady() && pReceiver->isStateReady() );

    pSource->applyRadialDamageAtWorld( float3{ 1.0f, 2.0f, 0.0f }, 0.6f, 100000.0f, 0.0f );
    test::PhysicsTestBodies::runFrames( manager, 1 );
    SW_REQUIRE_TRUE( pSource->isFractured() );
    SW_EXPECT_EQUAL( pSource->_changeCount, 1u );
    SW_EXPECT_EQUAL( pReceiver->_changeCount, 0u );

    vector<uint8> snapshot;
    pSource->makeNetworkSnapshot( snapshot );
    pReceiver->applyNetworkSnapshot( snapshot.data(), snapshot.size() );
    test::PhysicsTestBodies::runFrames( manager, 1 );
    SW_REQUIRE_TRUE( pReceiver->isFractured() );
    SW_EXPECT_EQUAL( pReceiver->_changeCount, 1u );
    SW_EXPECT_EQUAL( FractureBaseComponentTestAccess::countStaticBodies( *pReceiver ), FractureBaseComponentTestAccess::countStaticBodies( *pSource ) );
}

/**
 * @brief [FractureComponentTest] 같은 에셋의 파괴물은 미리 지은 조각 메시 한 벌을 나눠 쓰고, 그 내용은 그 자리에서 지은 메시와 비트까지 같다
 * @details 음성 대조: 깨질 때 파괴물마다 새로 지으면 두 벽의 메시가 다른 객체다.
 */
SW_TEST_CASE( FractureComponentTest, SameAssetSharesOneSetOfPieceMeshes )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true }; // 피해를 나누지 않고 다음 프레임에 모두 적용한다
    const shared_ptr<const FractureAsset>    asset = makeTwoSlotWallAsset();
    SW_REQUIRE_TRUE( asset != nullptr );
    GameObjectManager                            manager;
    vector<AnchoredShapeCountTestComponent*>     listWall;
    vector<vector<const SkeletalMeshComponent*>> listWallUnit;
    for ( const utf8* pName : { "First", "Second" } )
    {
        AnchoredShapeCountTestComponent* pWall = manager.createGameObject( hashed_string( pName ) )->addComponent<AnchoredShapeCountTestComponent>();
        SW_REQUIRE_NOT_NULL( pWall );
        pWall->_sharedAsset = asset;
        pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
        pWall->setAnchorMode( FractureAnchorMode::Bottom );
        listWall.push_back( pWall );
    }
    beginPlayWithReadyState( manager );
    for ( AnchoredShapeCountTestComponent* pWall : listWall )
    {
        pWall->applyRadialDamageAtWorld( float3{ 1.0f, 2.0f, 0.0f }, 0.6f, 100000.0f, 0.0f );
    }
    test::PhysicsTestBodies::runFrames( manager, 1 );
    for ( const AnchoredShapeCountTestComponent* pWall : listWall )
    {
        SW_REQUIRE_TRUE( pWall->isFractured() );
        vector<const SkeletalMeshComponent*>& listUnit = listWallUnit.emplace_back();
        pWall->getOwner().forEachComponentOfType<SkeletalMeshComponent>( [&listUnit]( const SkeletalMeshComponent* pUnit ) { listUnit.push_back( pUnit ); } );
        SW_REQUIRE_TRUE( listUnit.size() == 2 ); // 겉면, 안쪽 면 순서로 붙는다
    }

    const FractureSurfaceSlot arrSlot[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
    for ( uint32 slot = 0; slot < 2; ++slot )
    {
        vector<MeshVertex> listVertex;
        vector<uint32>     listPiece;
        for ( uint32 piece = 0; piece < asset->getPieceCount(); ++piece )
        {
            const FractureAsset::Piece& range = asset->_listPiece[piece];
            for ( uint32 vertex = range._firstVertex; vertex < range._firstVertex + range._vertexCount; ++vertex )
            {
                if ( asset->_listTriangleSlot[vertex / 3] != static_cast<uint8>( arrSlot[slot] ) )
                    continue;
                listVertex.push_back( asset->_listVertex[vertex] );
                listPiece.push_back( piece );
            }
        }
        const shared_ptr<Mesh> expected = Mesh::create( MeshCPUAccess::Keep );
        expected->setVertices( std::move( listVertex ) );

        const shared_ptr<Mesh>& mesh = listWallUnit[0][slot]->getMesh();
        SW_REQUIRE_TRUE( mesh != nullptr );
        SW_EXPECT_TRUE( mesh == listWallUnit[1][slot]->getMesh() );
        SW_EXPECT_TRUE( isSameGeometry( *mesh, *expected ) );
        SW_EXPECT_EQUAL( mesh->getSkinBoneCount(), asset->getPieceCount() );
        SW_REQUIRE_TRUE( mesh->getSkinVertices().size() == listPiece.size() );
        uint32 wrongJointCount = 0;
        for ( size_t vertex = 0; vertex < listPiece.size(); ++vertex )
        {
            if ( mesh->getSkinVertices()[vertex]._arrJoint[0] != listPiece[vertex] )
                ++wrongJointCount;
        }
        SW_EXPECT_EQUAL( wrongJointCount, 0u );
    }
}

/**
 * @brief [FractureComponentTest] 조각이 멈추면 워커가 구운 정적 메시로 바뀌고, 그 내용은 바뀐 프레임의 자세를 그 자리에서 구운 것과 비트까지 같다
 * @details 작은 파편의 수명(기본 10 초)이 지나 사라지면 남은 것은 늘 멈추므로 그 뒤까지 돌린다. 바뀐 프레임에 바로 견준다.
 */
SW_TEST_CASE( FractureComponentTest, RestingPiecesSwitchToTheMeshBakedAhead )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true }; // 구운 메시로 바꾸는 프레임이 워커에 달리지 않는다
    const shared_ptr<const FractureAsset>    asset = makeTwoSlotWallAsset();
    SW_REQUIRE_TRUE( asset != nullptr );
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox2D( *manager.createGameObject( hashed_string( "Floor" ) ), float3{ 0.0f, -0.5f, 0.0f }, float2{ 10.0f, 0.5f },
                                                            PhysicsBodyType::Static, false ) );
    AnchoredShapeCountTestComponent* pWall = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<AnchoredShapeCountTestComponent>();
    SW_REQUIRE_NOT_NULL( pWall );
    pWall->_sharedAsset = asset;
    pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
    pWall->setLocalScale( float3{ 0.1f, 0.1f, 0.1f } );
    beginPlayWithReadyState( manager );
    pWall->applyRadialDamageAtWorld( float3{ 0.1f, 0.2f, 0.0f }, 0.06f, 100000.0f, 0.0f );

    vector<const MeshComponent*> listBaked; // 온전한 메시가 없는 파괴물이라 스킨드가 아닌 메시는 구운 것뿐이다
    for ( uint32 frame = 0; frame < 900 && listBaked.empty(); ++frame )
    {
        test::PhysicsTestBodies::runFrames( manager, 1 );
        pWall->getOwner().forEachComponentOfType<MeshComponent>( [&listBaked]( const MeshComponent* pMesh )
        {
            if ( TypeCastUtil::castTo<SkeletalMeshComponent>( pMesh ) == nullptr )
                listBaked.push_back( pMesh );
        } );
    }
    SW_REQUIRE_TRUE( pWall->isFractured() );
    SW_REQUIRE_TRUE( listBaked.size() == 2 ); // 겉면, 안쪽 면 순서로 붙는다
    const FractureSurfaceSlot arrSlot[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
    for ( uint32 slot = 0; slot < 2; ++slot )
    {
        const shared_ptr<Mesh> expected = FractureBaseComponent::RenderUnits::createBakedMesh( *asset, arrSlot[slot], pWall->getPiecePoses() );
        SW_REQUIRE_TRUE( expected != nullptr && listBaked[slot]->getMesh() != nullptr );
        SW_EXPECT_TRUE( listBaked[slot]->isVisible() );
        SW_EXPECT_TRUE( isSameGeometry( *listBaked[slot]->getMesh(), *expected ) );
    }
    pWall->getOwner().forEachComponentOfType<SkeletalMeshComponent>( []( const SkeletalMeshComponent* pUnit ) { SW_EXPECT_FALSE( pUnit->isVisible() ); } );
}

/**
 * @brief [FractureComponentTest] 결함: 미리 요청한 읽기를 워커가 아직 집지 않았으면 물리 프레임이 그것을 집어 게임 스레드에서 읽었다. 읽는 동안은 기다리지 않고 지나가며, 그동안의 피해는 상태가 서면 적용된다
 * @details 음성 대조: `onPhysicsFrameBegin` 이 `isLoading` 을 묻지 않으면 첫 프레임에 상태가 선다.
 */
SW_TEST_CASE( FractureComponentTest, PhysicsFrameDoesNotWaitForQueuedLoads )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true }; // 프로필은 바로 끝낸다 — 끝나지 않은 읽기는 아래에서 넣는 하나뿐이다
    GameObjectManager                        manager;
    AnchoredShapeCountTestComponent*         pWall = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<AnchoredShapeCountTestComponent>();
    SW_REQUIRE_NOT_NULL( pWall );
    pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
    pWall->setAnchorMode( FractureAnchorMode::Bottom );
    manager.beginPlay();
    const shared_ptr<QueuedLoadOperation> pQueued = sw::make_shared<QueuedLoadOperation>();
    AssetReadySet&                        loads   = test::ReflectedFieldRead::edit<AssetReadySet>( static_cast<FractureBaseComponent&>( *pWall ), "_dataLoads" );
    test::ReflectedFieldRead::edit<vector<shared_ptr<AssetLoadOperation>>>( loads, "_listOperation" ).push_back( pQueued );

    test::PhysicsTestBodies::runFrames( manager, 3 );
    SW_EXPECT_FALSE( pWall->isStateReady() );
    SW_EXPECT_EQUAL( pQueued->_loadCount, 0u );
    SW_EXPECT_TRUE( pWall->findAsset() == nullptr );
    SW_EXPECT_TRUE( pWall->hasFractureData() ); // 부수는 쪽은 읽는 중인 몸을 끄지 않고 피해를 준다
    pWall->applyRadialDamageAtWorld( float3{ 1.0f, 2.0f, 0.0f }, 0.6f, 100000.0f, 0.0f );
    test::PhysicsTestBodies::runFrames( manager, 1 );
    SW_EXPECT_TRUE( pWall->hasPendingDamage() );
    SW_EXPECT_FALSE( pWall->isFractured() );

    pQueued->wait();
    test::PhysicsTestBodies::runFrames( manager, 1 );
    SW_EXPECT_TRUE( pWall->isStateReady() );
    SW_EXPECT_FALSE( pWall->hasPendingDamage() );
    SW_EXPECT_TRUE( pWall->isFractured() );
}

/**
 * @brief [FractureComponentTest] 파쇄 에셋과 프로필은 물리 프레임 전에 미리 요청되고, 결정적 실행에서 상태가 서는 프레임과 그 상태는 파일을 읽지 않는 벽과 같다
 * @details 음성 대조: 미리 요청하지 않으면 놓침(miss)이 `onPostLoad` 가 아니라 첫 물리 프레임에서 오른다.
 */
SW_TEST_CASE( FractureComponentTest, DataIsRequestedBeforeTheFirstPhysicsFrame )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true };
    const test::ScopedScratchDomain          domain;
    const shared_ptr<const FractureAsset>    asset = makeTwoSlotWallAsset();
    SW_REQUIRE_TRUE( asset != nullptr && asset->saveToFile( domain.makeDiskPath( "wall.fracture" ) ) );
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<FractureAsset>::kAssetTypeName ) );
    SW_REQUIRE_NOT_NULL( pStats );

    GameObjectManager                manager;
    FileFractureTestComponent*       pFileWall   = manager.createGameObject( hashed_string( "File" ) )->addComponent<FileFractureTestComponent>();
    AnchoredShapeCountTestComponent* pMemoryWall = manager.createGameObject( hashed_string( "Memory" ) )->addComponent<AnchoredShapeCountTestComponent>();
    SW_REQUIRE_NOT_NULL( pFileWall );
    SW_REQUIRE_NOT_NULL( pMemoryWall );
    pMemoryWall->_sharedAsset = asset;
    test::ReflectedFieldRead::edit<AssetRef<FractureAsset>>( *pFileWall, "_fracturePath" ) = test::ScopedScratchDomain::makeID( "wall.fracture" ).str();
    for ( FractureBaseComponent* pWall : { static_cast<FractureBaseComponent*>( pFileWall ), static_cast<FractureBaseComponent*>( pMemoryWall ) } )
    {
        pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
        pWall->setAnchorMode( FractureAnchorMode::Bottom );
    }

    const auto countHeldLoads = []( const FractureBaseComponent& wall )
    {
        const AssetReadySet& loads = test::ReflectedFieldRead::readReference<AssetReadySet>( wall, "_dataLoads" );
        return test::ReflectedFieldRead::readReference<vector<shared_ptr<AssetLoadOperation>>>( loads, "_listOperation" ).size();
    };
    const uint64 missCount = pStats->getMissCount();
    pFileWall->onPostLoad();
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    SW_EXPECT_EQUAL( size_t{ 2 }, countHeldLoads( *pFileWall ) ); // 프로필, 파쇄 에셋
    manager.beginPlay();
    SW_EXPECT_FALSE( pFileWall->isStateReady() );

    for ( uint32 frame = 0; frame < 2; ++frame )
    {
        test::PhysicsTestBodies::runFrames( manager, 1 );
        SW_EXPECT_EQUAL( pMemoryWall->isStateReady(), pFileWall->isStateReady() );
    }
    SW_REQUIRE_TRUE( pFileWall->isStateReady() );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() ); // 물리 프레임은 미리 읽은 것을 받았다
    SW_EXPECT_EQUAL( size_t{ 0 }, countHeldLoads( *pFileWall ) );
    vector<uint8> fileSnapshot;
    vector<uint8> memorySnapshot;
    pFileWall->makeNetworkSnapshot( fileSnapshot );
    pMemoryWall->makeNetworkSnapshot( memorySnapshot );
    SW_EXPECT_TRUE( fileSnapshot.empty() == false && fileSnapshot == memorySnapshot );
}

/**
 * @brief [FractureComponentTest] 한 프레임에 몰린 피해는 예산만큼씩 여러 프레임에 나눠 적용되고, 끝 상태의 해시는 한 프레임에 모두 적용한 벽과 같다. 리플레이가 스텝을 붙잡은 동안은 나누지 않는다
 * @details 음성 대조: `processPendingEvents` 가 예산을 묻지 않으면 첫 프레임에 넷이 모두 적용되고, `isSyncStepRequired` 를 묻지 않으면 셋째 벽이 한 프레임에 끝나지 않는다.
 */
SW_TEST_CASE( FractureComponentTest, QueuedDamageIsSpreadOverFrames )
{
    using namespace sw;
    GlobalVariableInfo* const pBudget = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_fractureShapeWarmMicroseconds" );
    SW_REQUIRE_NOT_NULL( pBudget );
    const test::ScopedGlobalVariableValue budget{ *pBudget, "1" }; // 사건 하나가 늘 예산을 넘긴다
    SW_REQUIRE_TRUE( budget.isApplied() );
    const shared_ptr<const FractureAsset> asset = AnchoredShapeCountTestComponent::makeWallAsset();
    SW_REQUIRE_TRUE( asset != nullptr );

    constexpr uint32 kEventCount            = 4;
    const float3     arrCorner[kEventCount] = {
        float3{  1.0f, 2.0f, 0.0f },
        float3{ -1.0f, 2.0f, 0.0f },
        float3{  1.0f, 1.0f, 0.0f },
        float3{ -1.0f, 1.0f, 0.0f }
    };
    // 권한을 끈다 — 조각이 부딪혀 생기는 사건이 섞이면 사건 수와 해시가 물리 프레임에 달린다.
    const auto addDamagedWall = [&]( GameObjectManager& manager )
    {
        AnchoredShapeCountTestComponent* const pWall = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<AnchoredShapeCountTestComponent>();
        pWall->_sharedAsset                          = asset;
        pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
        pWall->setAnchorMode( FractureAnchorMode::Bottom );
        pWall->setAuthority( false );
        beginPlayWithReadyState( manager );
        for ( const float3& corner : arrCorner )
        {
            DestructionDamageEvent event;
            event._position = corner;
            event._strain   = 100000.0f;
            event._radius   = 0.6f;
            event._type     = DestructionDamageType::Radial;
            pWall->applyDamage( event );
        }
        return pWall;
    };

    GameObjectManager deterministicManager;
    const FractureBaseComponent* const pDeterministic = addDamagedWall( deterministicManager );
    {
        const test::ScopedDeterministicRunPolicy policy{ true };
        test::PhysicsTestBodies::runFrames( deterministicManager, 1 );
    }
    SW_REQUIRE_FALSE( pDeterministic->hasPendingDamage() );
    SW_REQUIRE_TRUE( pDeterministic->isFractured() );
    SW_EXPECT_EQUAL( kEventCount, pDeterministic->getState().getEventCount() );

    const test::ScopedDeterministicRunPolicy policy{ false };
    SW_REQUIRE_TRUE( FrameJob::isBackgroundAvailable() );
    GameObjectManager                  spreadManager;
    const FractureBaseComponent* const pSpread        = addDamagedWall( spreadManager );
    uint32                             mostInOneFrame = 0;
    uint32                             lastEventCount = 0;
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&]()
    {
        test::PhysicsTestBodies::runFrames( spreadManager, 1 );
        const uint32 eventCount = pSpread->getState().getEventCount();
        mostInOneFrame          = MathUtil::max( mostInOneFrame, eventCount - lastEventCount );
        lastEventCount          = eventCount;
        return pSpread->hasPendingDamage() == false;
    } ) );
    SW_EXPECT_EQUAL( 1u, mostInOneFrame );
    SW_EXPECT_EQUAL( kEventCount, pSpread->getState().getEventCount() );
    SW_EXPECT_EQUAL( pDeterministic->getState().computeStateHash(), pSpread->getState().computeStateHash() );

    GameObjectManager                  replayManager;
    const FractureBaseComponent* const pReplay  = addDamagedWall( replayManager );
    const Subscription                 syncStep = replayManager.getSubsystem<ScenePhysicsSubsystem>().requireSyncStep();
    test::PhysicsTestBodies::runFrames( replayManager, 1 );
    SW_EXPECT_FALSE( pReplay->hasPendingDamage() );
    SW_EXPECT_EQUAL( pDeterministic->getState().computeStateHash(), pReplay->getState().computeStateHash() );
}

/**
 * @brief [FractureComponentTest] 결함: 여러 프레임 기다리던 월드 피해가 그동안 옮겨진 월드 원점만큼 어긋난 곳을 맞혔다. 쌓인 피해는 원점이 옮겨져도 벽의 같은 곳을 깬다
 * @details 음성 대조: 쌓을 때 로컬 자리를 담으면 옮긴 벽에서 100 m 떨어진 곳을 맞혀 깨지지 않는다.
 */
SW_TEST_CASE( FractureComponentTest, QueuedWorldDamageSurvivesAnOriginShift )
{
    using namespace sw;
    const test::ScopedDeterministicRunPolicy policy{ true };
    const shared_ptr<const FractureAsset>    asset = AnchoredShapeCountTestComponent::makeWallAsset();
    SW_REQUIRE_TRUE( asset != nullptr );
    uint64 arrHash[2]{};
    for ( const bool bShift : { false, true } )
    {
        GameObjectManager                manager;
        AnchoredShapeCountTestComponent* pWall = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<AnchoredShapeCountTestComponent>();
        SW_REQUIRE_NOT_NULL( pWall );
        pWall->_sharedAsset = asset;
        pWall->setProfilePath( "engine/destruction/default.destruction.xml" );
        pWall->setAnchorMode( FractureAnchorMode::Bottom );
        beginPlayWithReadyState( manager );
        pWall->applyRadialDamageAtWorld( float3{ 1.0f, 2.0f, 0.0f }, 0.6f, 100000.0f, 0.0f );
        if ( bShift )
        {
            manager.setWorldOrigin( double3{ 100.0, 0.0, 0.0 } );
            pWall->setLocalPosition( float3{ -100.0f, 0.0f, 0.0f } );
        }
        test::PhysicsTestBodies::runFrames( manager, 1 );
        SW_EXPECT_TRUE( pWall->isFractured() );
        arrHash[bShift ? 1 : 0] = pWall->getState().computeStateHash();
    }
    SW_EXPECT_EQUAL( arrHash[0], arrHash[1] );
}

SW_TEST_FILE_END()

#include "TestFractureComponent.cpp.gen.inl"
