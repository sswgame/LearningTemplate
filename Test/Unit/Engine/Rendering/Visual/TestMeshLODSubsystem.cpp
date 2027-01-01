#include "pch.h"

#include "Core/Container/unordered_set.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Graphics/View/LODTestView.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMeshLODSubsystem )

using namespace sw;

namespace
{
    /** @struct MeshLODSubsystemTestAccess @brief `MeshLODSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshLODSubsystemTestAccess
    {
        static constexpr const utf8* kComputeAllowedError = "computeAllowedError";

        static constexpr const utf8* kSelectNextLOD = "selectNextLOD";
        static constexpr const utf8* kFitSkinDeformBudget = "fitSkinDeformBudget";

        static optional<float32> computeAllowedError( const MeshLODSubsystem& self, const MeshComponent& component ) { return test::ReflectedMethod<optional<float32>( const MeshComponent& )>::call( self, kComputeAllowedError, component ); }
        static uint32            selectNextLOD( const MeshLODSubsystem::Table& levels, float32 allowedError, uint32 currentLOD, float32 refineHysteresis ) { return test::ReflectedMethod<uint32( const MeshLODSubsystem::Table&, float32, uint32, float32 )>::callStatic<MeshLODSubsystem>( kSelectNextLOD, levels, allowedError, currentLOD, refineHysteresis ); }
        static uint64            fitSkinDeformBudget( vector<MeshLODSubsystem::SkinBudgetCandidate>& inoutListCandidate, uint64 budgetVertices, float32 refineHysteresis ) { return test::ReflectedMethod<uint64( vector<MeshLODSubsystem::SkinBudgetCandidate>&, uint64, float32 )>::callStatic<MeshLODSubsystem>( kFitSkinDeformBudget, inoutListCandidate, budgetVertices, refineHysteresis ); }
    };
} // namespace

// MeshLODSystemTest — 메시 LOD 고르기: 워커로 나눠 고르고 게임 스레드가 차례로 넣은 결과가 컴포넌트 하나씩 직렬로 고른 결과와 같다(nogpu).

namespace
{
    struct MeshLODSubsystemTestInternal
    {
        /** @brief 단계 셋(원본 + 오차 @p firstError · @p secondError 의 거친 단계 둘)을 가진 메시입니다. */
        static shared_ptr<Mesh> makeLODMesh( float32 firstError, float32 secondError )
        {
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            if ( mesh->setGeometry( test::MeshTestShapes::makeQuadVertices(), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) == false )
                return nullptr;
            vector<MeshLODLevel> listLevel;
            for ( const float32 error : { firstError, secondError } )
            {
                MeshLODLevel level{};
                level._listVertex = test::MeshTestShapes::makeQuadVertices();
                level._listVertex.resize( 3 );
                MeshTangentBuilder::computeTangents( level._listVertex );
                level._listIndex = vector<uint32>{ 0, 1, 2 };
                level._error     = error;
                listLevel.push_back( std::move( level ) );
            }
            return mesh->setLODs( std::move( listLevel ) ) ? mesh : nullptr;
        }

        /** @brief 사각형 꼭짓점을 돌려 이은 삼각형 목록 정점 @p vertexCount 개(3 의 배수)입니다. 어느 세 연속 정점도 다른 꼭짓점이다. */
        static vector<MeshVertex> makeTriangleListVertices( uint32 vertexCount )
        {
            const vector<MeshVertex> listQuad = test::MeshTestShapes::makeQuadVertices();
            vector<MeshVertex>       listVertex;
            for ( uint32 index = 0; index < vertexCount; ++index )
            {
                listVertex.push_back( listQuad[index % listQuad.size()] );
            }
            return listVertex;
        }

        /** @brief 정점 12 · 6 · 3 개의 세 단계(거친 단계 오차 0.1 · 0.2)를 가진 메시입니다. 예산 맞추기가 단계마다 줄어드는 정점을 센다. */
        static shared_ptr<Mesh> makeCountedLODMesh()
        {
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            if ( mesh->setGeometry( makeTriangleListVertices( 12 ), MeshTangentBuilder::makeTriangleListIndices( 12 ) ) == false )
                return nullptr;
            vector<MeshLODLevel> listLevel;
            const uint32         arrVertexCount[] = { 6, 3 };
            const float32        arrError[]       = { 0.1f, 0.2f };
            for ( size_t levelIndex = 0; levelIndex < SW_COUNT_OF( arrError ); ++levelIndex )
            {
                MeshLODLevel level{};
                level._listVertex = makeTriangleListVertices( arrVertexCount[levelIndex] );
                MeshTangentBuilder::computeTangents( level._listVertex );
                level._listIndex = MeshTangentBuilder::makeTriangleListIndices( arrVertexCount[levelIndex] );
                level._error     = arrError[levelIndex];
                listLevel.push_back( std::move( level ) );
            }
            if ( mesh->setLODs( std::move( listLevel ) ) == false )
                mesh = nullptr;
            return mesh;
        }

        static float32 getRefineHysteresis() { return MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._refineHysteresis; }

        /** @brief 정점 12 · 6 · 3 메시를 쓰는 캐릭터 셋입니다. 가까이(허용 0.02), 단계 1 문턱 바로 안쪽(허용 0.1 / (1 + 여유 / 2)), 멀리(허용 0.15 — 단계 1). 지금 단계는 @p arrCurrent 입니다. */
        static vector<MeshLODSubsystem::SkinBudgetCandidate> makeCandidates( const MeshLODSubsystem::Table& levels, const uint32 ( &arrCurrent )[3] )
        {
            const float32                                 hysteresis   = getRefineHysteresis();
            const float32                                 arrAllowed[] = { 0.02f, 0.1f / ( 1.0f + 0.5f * hysteresis ), 0.15f };
            vector<MeshLODSubsystem::SkinBudgetCandidate> listCandidate;
            for ( size_t index = 0; index < SW_COUNT_OF( arrAllowed ); ++index )
            {
                // 들어오는 단계는 `update` 가 화면 오차로 고른 것과 같다.
                listCandidate.push_back( MeshLODSubsystem::SkinBudgetCandidate{ &levels, arrAllowed[index], arrCurrent[index], MeshLODSubsystemTestAccess::selectNextLOD( levels, arrAllowed[index], arrCurrent[index], hysteresis ) } );
            }
            return listCandidate;
        }

        static void expectLevels( const vector<MeshLODSubsystem::SkinBudgetCandidate>& listCandidate, uint32 nearLOD, uint32 middleLOD, uint32 farLOD )
        {
            SW_EXPECT_EQUAL( nearLOD, listCandidate[0]._lodIndex );
            SW_EXPECT_EQUAL( middleLOD, listCandidate[1]._lodIndex );
            SW_EXPECT_EQUAL( farLOD, listCandidate[2]._lodIndex );
        }
    };
} // namespace

/**
 * @brief [MeshLODSystemTest] 허용 오차를 다시 투영하면 기준 높이 화면에서 정확히 허용 픽셀이고, 오차가 그 경계 바로 안인 단계는 고르고 바로 밖인 단계는 고르지 않는다
 * @details 단계 오차 × 투영 / 깊이 <= 허용 픽셀 판정(`LODView::computeAllowedError` · `MeshLODSubsystem::Table::selectLOD`)의 경계다. 고운 쪽으로 돌아가는 여유도 이 경계에서 본다.
 *          눈이 구 안이면 허용 0(가장 고운 단계), 절두체 밖이면 허용 무한(가장 거친 단계)이다. GPU 컬링(`gpu_cull.hlsl`)도 같은 식이다.
 */
SW_TEST_CASE( MeshLODSystemTest, ProjectedErrorBoundaryPicksLevel )
{
    using Internal                  = MeshLODSubsystemTestInternal;
    const MeshLODSettings& settings = MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() );
    const LODView          view     = test::LODTestView::make();
    constexpr float32      kDepth   = 30.0f;
    const float3           center{ 0.0f, 0.0f, kDepth - 10.0f };
    const float32          allowed = LODView::computeAllowedError( view, center, 0.5f, settings.computeErrorNDC() );
    // 길이 L 은 깊이 w 에서 L × 배율 / w × (높이 / 2) 픽셀이다(배율 1).
    const float32 pixels = allowed / kDepth * settings._referenceViewHeight * 0.5f;
    SW_EXPECT_NEAR( settings._maxErrorPixels, pixels, settings._maxErrorPixels * 1.0e-4f );

    const shared_ptr<Mesh> mesh = Internal::makeLODMesh( allowed * 0.999f, allowed * 1.001f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    const MeshLODSubsystem::Table levels{ *mesh };
    SW_EXPECT_EQUAL( 1u, MeshLODSubsystemTestAccess::selectNextLOD( levels, allowed, 0u, settings._refineHysteresis ) );
    // 단계 2 에서는 허용이 여유만큼 더 줄어야 고운 쪽으로 간다 — 경계 바로 안이라 그대로다.
    SW_EXPECT_EQUAL( 2u, MeshLODSubsystemTestAccess::selectNextLOD( levels, allowed, 2u, settings._refineHysteresis ) );
    // 허용이 여유를 넘게 줄면(두 단계 오차 모두 여유를 둔 허용 밖) 원본까지 돌아간다.
    const float32 shrunk = allowed * 0.99f / ( 1.0f + settings._refineHysteresis );
    SW_EXPECT_EQUAL( 0u, MeshLODSubsystemTestAccess::selectNextLOD( levels, shrunk, 2u, settings._refineHysteresis ) );
    // 허용이 오차와 꼭 같은 경계는 그 단계를 그린다.
    SW_EXPECT_EQUAL( 1u, levels.selectLOD( levels._listError[0] ) );
    SW_EXPECT_EQUAL( 2u, levels.selectLOD( levels._listError[1] ) );

    SW_EXPECT_EQUAL( 0.0f, LODView::computeAllowedError( view, float3{ 0.0f, 0.0f, -10.0f }, 0.5f, settings.computeErrorNDC() ) );
    SW_EXPECT_EQUAL( MathUtil::kMaxFloat, LODView::computeAllowedError( view, float3{ 0.0f, 0.0f, -50.0f }, 0.5f, settings.computeErrorNDC() ) );
}

/**
 * @brief [MeshLODSystemTest] 거리가 다른 메시 수백 개를 한 번에 고른 단계가 컴포넌트마다 `selectNextLOD`( 허용 오차, 지금 단계 ) 로 직렬로 고른 단계와 같다
 * @details 병렬 본문은 고르기만 하고 적용(`setLODIndex`)은 게임 스레드가 목록 순서로 하므로, 나누는 방법과 상관없이 결과가 같아야 한다. 단계가 둘 이상 나와야 판정이 뜻을 가진다.
 *          오차 0.05 · 0.3 은 1080 기준 1 px 에서 거리 약 27 m · 162 m 의 경계다.
 */
SW_TEST_CASE( MeshLODSystemTest, ParallelPickMatchesSerialPickPerComponent )
{
    constexpr uint32       kMeshCount = 512;
    const shared_ptr<Mesh> mesh       = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_TRUE( mesh->getLODCount() > 1 );

    GameObjectManager      manager;
    vector<MeshComponent*> listComponent;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 0.5f * static_cast<float32>( meshIndex ) } ); // 눈에서 10 ~ 265 m
        pMesh->setMesh( mesh );
        listComponent.push_back( pMesh );
    }
    manager.mergePendingAdds();
    manager.flushSceneTransforms();
    SW_REQUIRE_EQUAL( kMeshCount, static_cast<uint32>( manager.getPrimitiveRegistry().getLODPrimitives().size() ) );

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    // 기대값은 고르기 전에 같은 입력(허용 오차 · 지금 단계)으로 하나씩 구한다.
    const MeshLODSubsystem::Table levels{ *mesh };
    const float32      refineHysteresis = MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._refineHysteresis;
    vector<uint32>     listExpected;
    for ( const MeshComponent* pMesh : listComponent )
    {
        const optional<float32> allowedError = MeshLODSubsystemTestAccess::computeAllowedError( lodSystem, *pMesh );
        SW_REQUIRE_TRUE( allowedError.has_value() );
        listExpected.push_back( MeshLODSubsystemTestAccess::selectNextLOD( levels, *allowedError, pMesh->getLODIndex(), refineHysteresis ) );
    }

    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();

    unordered_set<uint32> uniqueSetLOD;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        SW_EXPECT_EQUAL( listExpected[meshIndex], listComponent[meshIndex]->getLODIndex() );
        uniqueSetLOD.insert( listComponent[meshIndex]->getLODIndex() );
    }
    SW_EXPECT_TRUE( uniqueSetLOD.size() >= 2u );
}

/**
 * @brief [MeshLODSystemTest] LOD 목록에서 가운데 것을 빼면 끝 원소가 그 자리로 오고, 옮겨진 것도 다시 뺄 수 있다
 * @details 목록은 벡터 + 자리 맵이다. 옮긴 원소의 자리를 고치지 않으면 두 번째 빼기가 남의 원소를 지운다. 같은 메시를 다시 걸어도 한 번만 든다.
 */
SW_TEST_CASE( MeshLODSystemTest, LODListSurvivesRemovalFromTheMiddle )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );

    GameObjectManager      manager;
    vector<MeshComponent*> listComponent;
    for ( uint32 meshIndex = 0; meshIndex < 4; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setMesh( mesh );
        pMesh->setMesh( mesh );
        listComponent.push_back( pMesh );
    }
    manager.mergePendingAdds();

    const vector<MeshComponent*>& listLOD = manager.getPrimitiveRegistry().getLODPrimitives();
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listLOD.size() ) );

    listComponent[1]->setMesh( nullptr );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listLOD.size() ) );
    SW_EXPECT_TRUE( listLOD[1] == listComponent[3] );

    listComponent[3]->setMesh( nullptr );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listLOD.size() ) );
    SW_EXPECT_TRUE( listLOD[0] == listComponent[0] );
    SW_EXPECT_TRUE( listLOD[1] == listComponent[2] );
}

/**
 * @brief [MeshLODSystemTest] 기본 정책을 읽을 때 파일을 열지 않는다
 * @details GPU 컬링(`FrameGPUCulling::fillCullParams`)이 렌더 스레드에서 처음 읽을 수 있다. 변이: `getDefault` 를 처음 부를 때 파일을 읽는 꼴로 되돌리면
 *          이 테스트가 먼저 불렀을 때 연 파일 수가 0 이 아니다.
 */
SW_TEST_CASE( MeshLODSystemTest, DefaultSettingsReadWithoutDiskIO )
{
    const test::ScopedFileOpenCounter counter;
    SW_EXPECT_TRUE( MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._referenceViewHeight >= 1.0f );
    SW_EXPECT_EQUAL( 0u, counter.getOpenCount() );
}

/**
 * @brief [MeshLODSystemTest] 빈 뷰 목록(카메라를 지운 프레임)은 "뷰 없음" 이라 지난 단계를 둔다
 * @details 빈 목록을 "뷰를 받았다" 로 치면 화면 크기가 모두 0 이라 가장 거친 단계로 가고, 카메라가 돌아온 첫 프레임을 그 단계로 그렸다.
 */
SW_TEST_CASE( MeshLODSystemTest, EmptyViewListKeepsLastLOD )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMesh( mesh ); // 눈에서 10 m
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    const uint32 picked = pMesh->getLODIndex();
    SW_REQUIRE_TRUE( picked + 1 < mesh->getLODCount() ); // 가장 거친 단계가 아니어야 판정이 뜻을 가진다

    lodSystem.setViews( vector<LODView>{} );
    SW_EXPECT_FALSE( lodSystem.hasViews() );
    SW_EXPECT_FALSE( MeshLODSubsystemTestAccess::computeAllowedError( lodSystem, *pMesh ).has_value() ); // 무한이 아니라 값 없음 — 무한이면 고르는 쪽이 가장 거친 단계로 간다
    SW_EXPECT_TRUE( lodSystem.needsCPUSelection() );
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_EXPECT_EQUAL( picked, pMesh->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] 어느 뷰의 절두체에도 없는 컴포넌트는 스킨 결과가 없어도 되는 칸으로 표시되고, 뷰에 든 프레임에 꼭 그리는 칸으로 돌아온다
 * @details 변형 풀이 모자랄 때 이 표시가 화면 밖 유닛의 결과 자리를 화면 안 유닛에 내준다(`GPUDeformPool::update`). 메시를 바꾸면 판정을 다시 받을 때까지 꼭 그리는 칸이다.
 *          변이: 표시를 적지 않으면 첫 단언이, 뷰에 든 프레임에 되돌리지 않으면 둘째 단언이, 메시 교체가 되돌리지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, OutOfViewPickMarksTheSkinResultOptional )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, -200.0f } ); // 눈(0, 0, -10) 뒤
    pMesh->setMesh( mesh );

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->isSkinResultOptional() );

    pMesh->teleportTo( float3{ 0.0f, 0.0f, 100.0f } );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( pMesh->isSkinResultOptional() );

    pMesh->setSkinResultOptional( true );
    pMesh->setMesh( MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f ) );
    SW_EXPECT_FALSE( pMesh->isSkinResultOptional() );
}

/**
 * @brief [MeshLODSystemTest] 새 컴포넌트와 순간이동한 컴포넌트는 그 프레임에 고르고, 나머지의 고르기는 다음 합류(다음 프레임의 `FlushEnd` 앞)에서 적용한다
 * @details 변이: 새 칸을 바로 고르지 않으면 첫 단언이, 같은 `update` 안에서 합류하면 `0u` 단언이, 순간이동을 새 칸으로 치지 않으면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, PickIsAppliedAtTheNextJoinExceptFreshSlots )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    pMesh->setMesh( mesh );

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );

    lodSystem.completeFrameJob();
    pMesh->setLODIndex( 0 );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, pMesh->getLODIndex() ); // 넘기기만 했다
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );

    pMesh->teleportTo( float3{} );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, pMesh->getLODIndex() );
    pMesh->teleportTo( float3{ 0.0f, 0.0f, 100.0f } );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );
}

/**
 * @brief [MeshLODSystemTest] 뷰 컷은 고운 쪽 여유 없이 그 자리에서 고른다 — 지난 시점의 단계가 새 시점에 남지 않는다
 * @details 변이: 컷에서 지난 단계를 기준으로 두면 여유 안이라 단계 2 가 남고, 고르기를 다음 합류로 미루면 마지막 단언이 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, ViewCutPicksStrictLevelInTheSameCall )
{
    using Internal                 = MeshLODSubsystemTestInternal;
    const shared_ptr<Mesh> boundsMesh = Internal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( boundsMesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMesh( boundsMesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    const optional<float32> allowed = MeshLODSubsystemTestAccess::computeAllowedError( lodSystem, *pMesh );
    SW_REQUIRE_TRUE( allowed.has_value() );
    // 단계 1 은 허용 바로 안, 단계 2 는 바로 밖 — 엄한 판정은 1 이고, 지금 단계가 2 면 여유 안이라 2 가 남는다.
    const shared_ptr<Mesh> mesh = Internal::makeLODMesh( *allowed * 0.999f, *allowed * 1.001f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    pMesh->setMesh( mesh );
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    pMesh->setLODIndex( 2 );
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_REQUIRE_EQUAL( 2u, pMesh->getLODIndex() );

    lodSystem.selectForViewCut();
    SW_EXPECT_EQUAL( 1u, pMesh->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] GPU 가 고르던 것을 대기 뷰 때문에 CPU 가 넘겨받거나 고정 단계가 바뀌면 그 `update` 가 모든 칸을 고른다
 * @details 변이: 넘겨받는 프레임의 고르기를 워커에 넘기면 묵은 단계가 남아 두 단언이 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, TakeoverFromGPUAndForcedChangePickInTheSameUpdate )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    pMesh->setMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.setGPUSelectionActive( true );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 0u, pMesh->getLODIndex() ); // GPU 가 고른다
    lodSystem.setPendingView( test::LODTestView::make() );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );

    lodSystem.setForcedLOD( 0 );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, pMesh->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] 고르기가 남은 채 컴포넌트를 지우고 그 칸을 새 컴포넌트가 쓰거나, 메시를 바꾸거나, 씬을 비우면 남은 결과를 넣지 않는다
 * @details 변이: 적용이 칸의 차례 · 메시를 견주지 않으면 새 컴포넌트 · 바꾼 메시가 옛 단계를 받고, 씬 비우기가 일을 합류하지 않으면 `isPending` 단언이 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, PendingPickIsDroppedForReusedSlotMeshSwapAndSceneClear )
{
    const shared_ptr<Mesh> mesh  = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    const shared_ptr<Mesh> other = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_NOT_NULL( other.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    pMesh->setMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } ); // 먼 자리의 거친 단계를 고르는 일이 남는다
    const uint32 slot = pMesh->getPrimitiveIndex();
    SW_REQUIRE_TRUE( pObject->removeComponent( pMesh ) );
    MeshComponent* const pReused = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pReused );
    pReused->setMesh( mesh );
    manager.mergePendingAdds();
    SW_REQUIRE_EQUAL( slot, pReused->getPrimitiveIndex() ); // 같은 칸이어야 판정이 뜻을 가진다
    lodSystem.completeFrameJob();
    SW_EXPECT_EQUAL( 0u, pReused->getLODIndex() );

    pReused->teleportTo( float3{ 0.0f, 0.0f, 100.0f } );
    manager.flushSceneTransforms();
    lodSystem.update( GameSeconds{ 0.0f } );
    pReused->setMesh( other );
    pReused->setLODIndex( 0 );
    lodSystem.completeFrameJob();
    SW_EXPECT_EQUAL( 0u, pReused->getLODIndex() );

    manager.flushSceneTransforms();
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( lodSystem.findFrameJob()->isPending() );
    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( lodSystem.findFrameJob()->isPending() );
    SW_EXPECT_TRUE( lodSystem.getSlotCopies().empty() );
}

/**
 * @brief [MeshLODSystemTest] 두 `update` 사이에 빌더가 더티를 가져가도(`consumeDirty`) 움직인 칸을 새 자리에서 고르고, 가져가기 전의 더티 칸도 그렇다
 * @details 변이: 경계 갱신이 변경 세대를 보지 않으면 가까이 온 첫 단언이, 아직 가져가지 않은 더티 칸을 보지 않으면 멀어진 둘째가 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, IncrementalBoundsFollowMovesAcrossConsumeDirty )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    pMesh->setMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } );
    const uint32 slot = pMesh->getPrimitiveIndex();

    vector<uint32> listStateSlot;
    vector<uint32> listTransformSlot;
    SW_REQUIRE_TRUE( pMesh->getLODIndex() > 0u );
    pMesh->setWorldPosition( float3{} ); // 눈에서 10 m
    manager.flushSceneTransforms();
    manager.getPrimitiveRegistry().consumeDirty( listStateSlot, listTransformSlot ); // GPUScene 빌더 자리
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_REQUIRE_TRUE( slot < static_cast<uint32>( lodSystem.getSlotCopies().size() ) );
    SW_EXPECT_EQUAL( 0u, pMesh->getLODIndex() );

    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    manager.flushSceneTransforms();
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );

    // 결과 적용은 사본의 지금 단계를 쓰지 않는다 — 단계가 바뀐 칸은 빌더가 더티를 먼저 가져가도 다시 베낀다.
    lodSystem.completeFrameJob();
    const uint32 changedLOD = pMesh->getLODIndex() == 0 ? 1u : 0u;
    pMesh->setLODIndex( changedLOD );
    manager.getPrimitiveRegistry().consumeDirty( listStateSlot, listTransformSlot );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( changedLOD, static_cast<uint32>( lodSystem.getSlotCopies()[slot]._lodIndex ) );
}

/**
 * @brief [MeshLODSystemTest] GPU 가 고르는 동안 움직인 칸을 CPU 가 넘겨받으면 지금 자리에서 고른다
 * @details GPU 가 고르는 칸은 월드 경계를 맞추지 않는다. 변이: 넘겨받는 프레임에 경계를 전부 다시 구하지 않으면 처음 자리(10 m)의 단계 0 이 남아 진다.
 */
SW_TEST_CASE( MeshLODSystemTest, TakeoverFromGPUPicksAtThePlaceMovedToMeanwhile )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } ); // CPU 가 10 m 자리의 경계를 구해 둔다
    lodSystem.setGPUSelectionActive( true );
    vector<uint32> listStateSlot;
    vector<uint32> listTransformSlot;
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    manager.flushSceneTransforms();
    manager.getPrimitiveRegistry().consumeDirty( listStateSlot, listTransformSlot );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 0u, pMesh->getLODIndex() );

    lodSystem.setPendingView( test::LODTestView::make() );
    lodSystem.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pMesh->getLODIndex() > 0u );
}

/**
 * @brief [MeshLODSystemTest] 고르기가 남은 채 같은 `Mesh` 객체의 내용을 바꾸면 남은 결과를 넣지 않는다
 * @details 변이: 적용이 메시를 주소로 견주면(`getContentID` 가 아니라) 옛 단계 표로 고른 단계를 받는다.
 */
SW_TEST_CASE( MeshLODSystemTest, PendingPickIsDroppedForMeshContentChangeInPlace )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODMesh" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, 100.0f } );
    pMesh->setMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } ); // 먼 자리의 거친 단계를 고르는 일이 남는다
    SW_REQUIRE_TRUE( pMesh->getLODIndex() > 0u );
    pMesh->setLODIndex( 0 );

    MeshLODLevel level{};
    level._listVertex = test::MeshTestShapes::makeQuadVertices();
    level._listVertex.resize( 3 );
    MeshTangentBuilder::computeTangents( level._listVertex );
    level._listIndex = vector<uint32>{ 0, 1, 2 };
    level._error     = 0.05f;
    SW_REQUIRE_TRUE( mesh->setLODs( vector<MeshLODLevel>{ level } ) );

    lodSystem.completeFrameJob();
    SW_EXPECT_EQUAL( 0u, pMesh->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] 한 오너에 메시 컴포넌트가 둘이어도 구간은 따르는 주 메시(첫 메시 컴포넌트)의 단계만 받는다. 단계를 넣는 차례와 상관없다
 * @details LOD 목록에 든 차례는 비동기 로드가 도착한 차례라 실행마다 다를 수 있다. 다른 메시 컴포넌트가 구간 단계를 쓰면 그 차례로 이긴 쪽이 갈렸다.
 *          메시를 새로 빌린 구간(`followSourceMesh`)도 주 메시가 이미 고른 단계로 시작한다.
 */
SW_TEST_CASE( MeshLODSystemTest, SectionFollowsSourceMeshRegardlessOfApplyOrder )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeLODMesh( 0.05f, 0.3f );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODOwner" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent*        pSource  = pObject->addComponent<MeshComponent>();
    MeshSectionComponent* pSection = pObject->addComponent<MeshSectionComponent>();
    MeshComponent*        pOther   = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    SW_REQUIRE_NOT_NULL( pSection );
    SW_REQUIRE_NOT_NULL( pOther );
    pSource->setMesh( mesh );
    pOther->setMesh( mesh );
    manager.mergePendingAdds();
    SW_REQUIRE_TRUE( pSection->findSourceMeshComponent() == pSource );
    SW_REQUIRE_TRUE( pSection->getRawMesh() == mesh.get() );

    // 주 메시 먼저, 다른 메시 나중.
    pSource->setLODIndex( 1 );
    pOther->setLODIndex( 2 );
    SW_EXPECT_EQUAL( 1u, pSection->getLODIndex() );
    // 거꾸로.
    pOther->setLODIndex( 0 );
    pSource->setLODIndex( 2 );
    pOther->setLODIndex( 1 );
    SW_EXPECT_EQUAL( 2u, pSection->getLODIndex() );

    pSection->setLODIndex( 0 ); // 구간 자신의 단계만 흩뜨린다(구간은 남에게 건네지 않는다)
    pSection->followSourceMesh();
    SW_EXPECT_EQUAL( 2u, pSection->getLODIndex() );
}

/**
 * @brief [MeshLODSystemTest] 스킨 정점 합이 변형 풀 예산을 넘으면 다음 단계 오차 / 허용이 작은 캐릭터부터 한 단계씩 내려 예산 안에 넣고, 가장 가까운 캐릭터는 마지막까지 그대로 둔다
 * @details 예산이 남으면 바꾸지 않는다. 가장 거친 단계로도 넘으면 모두 가장 거친 단계이고 합은 예산보다 크다(풀이 넘친 캐릭터를 빼고 오류를 남긴다).
 *          변이: 내리는 차례를 후보 순서로 바꾸면 가까운 캐릭터가 먼저 내려가고, 예산을 보지 않으면 합이 예산을 넘는다.
 */
SW_TEST_CASE( MeshLODSystemTest, SkinBudgetCoarsensSmallestScreenErrorFirst )
{
    using Internal                          = MeshLODSubsystemTestInternal;
    const shared_ptr<Mesh> mesh             = MeshLODSubsystemTestInternal::makeCountedLODMesh();
    const uint32           arrStart[3]      = { 0, 0, 0 };
    const float32          refineHysteresis = Internal::getRefineHysteresis();
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_TRUE( 0.0f < refineHysteresis && refineHysteresis < 0.3f ); // 아래 수는 여유가 이 범위일 때의 차례다
    const MeshLODSubsystem::Table levels{ *mesh };

    vector<MeshLODSubsystem::SkinBudgetCandidate> listFit = Internal::makeCandidates( levels, arrStart );
    SW_EXPECT_EQUAL( 30u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listFit, 30, refineHysteresis ) ); // 12 + 12 + 6
    Internal::expectLevels( listFit, 0, 0, 1 );

    // 문턱 바로 안쪽의 캐릭터가 가장 적은 배율로 내려간다.
    vector<MeshLODSubsystem::SkinBudgetCandidate> listOneStep = Internal::makeCandidates( levels, arrStart );
    SW_EXPECT_EQUAL( 24u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listOneStep, 24, refineHysteresis ) );
    Internal::expectLevels( listOneStep, 0, 1, 1 );

    // 그다음은 먼 캐릭터다(배율 0.2 / 0.15). 가까운 캐릭터(배율 5)는 그대로다.
    vector<MeshLODSubsystem::SkinBudgetCandidate> listTwoStep = Internal::makeCandidates( levels, arrStart );
    SW_EXPECT_EQUAL( 21u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listTwoStep, 21, refineHysteresis ) );
    Internal::expectLevels( listTwoStep, 0, 1, 2 );

    vector<MeshLODSubsystem::SkinBudgetCandidate> listOver = Internal::makeCandidates( levels, arrStart );
    SW_EXPECT_EQUAL( 9u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listOver, 5, refineHysteresis ) );
    Internal::expectLevels( listOver, 2, 2, 2 );
}

/**
 * @brief [MeshLODSystemTest] 예산 때문에 내려간 캐릭터는 예산이 풀려도 허용이 고운 쪽 여유만큼 줄기 전에는 돌아오지 않고, 같은 입력이면 프레임마다 같은 단계다
 * @details 문턱 바로 안쪽 캐릭터(배율 1 + 여유 / 2)는 예산이 남아도 단계 1 에 남는다. 먼 캐릭터(배율 0.2 / 0.15, 여유 밖)는 단계 1 로 돌아온다.
 *          변이: 예산이 남을 때 여유 없이(`MeshLODSubsystem::Table::selectLOD`) 다시 고르면 문턱 캐릭터가 단계 0 으로 돌아가 예산 경계에서 프레임마다 오간다.
 */
SW_TEST_CASE( MeshLODSystemTest, SkinBudgetKeepsCoarsenedLevelWithinHysteresis )
{
    using Internal                          = MeshLODSubsystemTestInternal;
    const shared_ptr<Mesh> mesh             = MeshLODSubsystemTestInternal::makeCountedLODMesh();
    const uint32           arrStart[3]      = { 0, 0, 0 };
    const float32          refineHysteresis = Internal::getRefineHysteresis();
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_TRUE( refineHysteresis < 0.3f );
    const MeshLODSubsystem::Table levels{ *mesh };

    vector<MeshLODSubsystem::SkinBudgetCandidate> listFirst = Internal::makeCandidates( levels, arrStart );
    (void)MeshLODSubsystemTestAccess::fitSkinDeformBudget( listFirst, 21, refineHysteresis );
    Internal::expectLevels( listFirst, 0, 1, 2 );
    const uint32 arrAfterBudget[3] = { listFirst[0]._lodIndex, listFirst[1]._lodIndex, listFirst[2]._lodIndex };

    // 같은 예산 · 같은 허용이면 같은 단계다.
    vector<MeshLODSubsystem::SkinBudgetCandidate> listSame = Internal::makeCandidates( levels, arrAfterBudget );
    SW_EXPECT_EQUAL( 21u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listSame, 21, refineHysteresis ) );
    Internal::expectLevels( listSame, 0, 1, 2 );

    // 예산이 풀렸다(여유 없이 고른 합 30 이 든다).
    vector<MeshLODSubsystem::SkinBudgetCandidate> listRelaxed = Internal::makeCandidates( levels, arrAfterBudget );
    SW_EXPECT_EQUAL( 24u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listRelaxed, 30, refineHysteresis ) );
    Internal::expectLevels( listRelaxed, 0, 1, 1 );
}

/**
 * @brief [MeshLODSystemTest] 배율이 같은 두 캐릭터 가운데 하나만 내려야 하면 프리미티브 번호가 작은 쪽이 내려가고, 후보 목록 순서를 바꿔도 같다
 * @details 허용 0.16 의 쌍둥이(단계 1, 6 + 6)를 예산 9 에 넣는다. 0.16 × (0.2 / 0.16) 은 float32 로 0.2 보다 조금 작아 다시 고르기는 단계 1 이고, 단계 2 는 내린 쪽만 받는다.
 *          변이: 배율이 같을 때 후보 순서로 가르면 목록을 뒤집은 쪽에서 번호 7 이 내려가 진다(후보 순서는 메시가 도착한 차례라 실행마다 다르다).
 */
SW_TEST_CASE( MeshLODSystemTest, SkinBudgetTieFollowsPrimitiveIndexNotListOrder )
{
    const shared_ptr<Mesh> mesh = MeshLODSubsystemTestInternal::makeCountedLODMesh();
    SW_REQUIRE_NOT_NULL( mesh.get() );
    constexpr float32 kAllowed = 0.16f;
    const MeshLODSubsystem::Table levels{ *mesh };
    const float32      refineHysteresis = MeshLODSubsystemTestInternal::getRefineHysteresis();
    const uint32       startLOD         = MeshLODSubsystemTestAccess::selectNextLOD( levels, kAllowed, 0, refineHysteresis );
    SW_REQUIRE_EQUAL( 1u, startLOD );
    const MeshLODSubsystem::SkinBudgetCandidate lateSlot{ &levels, kAllowed, 0, startLOD, 7 };
    const MeshLODSubsystem::SkinBudgetCandidate earlySlot{ &levels, kAllowed, 0, startLOD, 3 };

    for ( const bool bEarlyFirst : { true, false } )
    {
        vector<MeshLODSubsystem::SkinBudgetCandidate> listCandidate;
        listCandidate.push_back( bEarlyFirst ? earlySlot : lateSlot );
        listCandidate.push_back( bEarlyFirst ? lateSlot : earlySlot );
        SW_EXPECT_EQUAL( 9u, MeshLODSubsystemTestAccess::fitSkinDeformBudget( listCandidate, 9, refineHysteresis ) );
        for ( const MeshLODSubsystem::SkinBudgetCandidate& candidate : listCandidate )
        {
            SW_EXPECT_EQUAL( candidate._primitiveIndex == 3u ? 2u : 1u, candidate._lodIndex );
        }
    }
}

SW_TEST_FILE_END()
