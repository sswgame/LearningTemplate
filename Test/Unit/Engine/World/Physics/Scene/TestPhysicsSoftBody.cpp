// PhysicsSoftBodyTest: 3D 씬의 소프트 바디(`IPhysicsScene`: 천 · 헤어 카드): 서술 거절, 고정 정점은 움직이지 않고 자세를 따르고 나머지는 떨어진다, 늘어나지 않는 변,
// 바닥 충돌, 뼈 스킨 구속, 지운 핸들, 시뮬레이션 상태 왕복. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPhysicsSoftBody )

using namespace sw;

namespace
{
    struct PhysicsSoftBodyTestInternal
    {
        static constexpr float32 kFrame       = 1.0f / 60.0f;
        static constexpr uint32  kColumnCount = 3;
        static constexpr uint32  kRowCount    = 5;
        static constexpr float32 kSpacing     = 0.25f;
        static constexpr uint32  kLastVertex  = kColumnCount * kRowCount - 1;

        static unique_ptr<IPhysicsScene3D> createScene()
        {
            return engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
        }

        /** @brief XY 평면의 격자(윗줄이 로컬 y 0, 아래로)입니다. @p bPinTop 이면 윗줄을 고정합니다. */
        static PhysicsSoftBodyDesc makeSheet( const float3& position, bool bPinTop )
        {
            PhysicsSoftBodyDesc desc;
            desc._position = position;
            for ( uint32 row = 0; row < kRowCount; ++row )
            {
                for ( uint32 column = 0; column < kColumnCount; ++column )
                {
                    desc._listVertex.push_back( float3{ static_cast<float32>( column ) * kSpacing, -static_cast<float32>( row ) * kSpacing, 0.0f } );
                }
            }
            for ( uint32 row = 0; row + 1 < kRowCount; ++row )
            {
                for ( uint32 column = 0; column + 1 < kColumnCount; ++column )
                {
                    const uint32 topLeft    = row * kColumnCount + column;
                    const uint32 bottomLeft = topLeft + kColumnCount;
                    desc._listTriangleIndex.insert( desc._listTriangleIndex.end(), { topLeft, bottomLeft, topLeft + 1, topLeft + 1, bottomLeft, bottomLeft + 1 } );
                }
            }
            if ( bPinTop )
                desc._listPinnedVertex.insert( desc._listPinnedVertex.end(), { 0u, 1u, 2u } );
            return desc;
        }

        static void step( IPhysicsScene3D& scene, uint32 stepCount )
        {
            for ( uint32 index = 0; index < stepCount; ++index )
            {
                scene.step( kFrame );
            }
        }

        /**
         * @brief 천이 쉴 때까지 걸음을 돌리고(상한 @p maxStepCount) 마지막 정점을 @p outListVertex 에 담습니다.
         * @details 모든 정점이 한 걸음에 1 mm(0.06 m/s) 덜 움직이는 걸음이 30 번(0.5 s) 이어지면 쉰다. 1 m 천 진자의 주기(약 2 s)의 4 분의 1 이라,
         *          크게 흔들리는 동안에는 되돌이 점에서도 그만큼 이어 쉬지 못한다. 판정은 쉰 뒤의 자세라 걸음을 더 돌려도 같다.
         *          걸음 수를 고정하면 병렬 ctest 가 코어를 나눠 쓰는 묶음 검증에서 걸음 하나가 늦어질 때 시한을 넘긴다.
         */
        static void stepUntilRest( IPhysicsScene3D& scene, PhysicsSoftBodyHandle softBody, uint32 maxStepCount, vector<float3>& outListVertex )
        {
            constexpr uint32  kRestStreak     = 30;
            constexpr float32 kRestStepMeters = 1.0e-3f;
            vector<float3>    listPrevious;
            SW_REQUIRE_TRUE( scene.tryGetSoftBodyVertices( softBody, listPrevious ) );
            outListVertex     = listPrevious;
            uint32 restStreak = 0;
            for ( uint32 stepIndex = 0; stepIndex < maxStepCount && restStreak < kRestStreak; ++stepIndex )
            {
                scene.step( kFrame );
                SW_REQUIRE_TRUE( scene.tryGetSoftBodyVertices( softBody, outListVertex ) );
                SW_REQUIRE_EQUAL( listPrevious.size(), outListVertex.size() );
                bool bResting = true;
                for ( size_t index = 0; index < outListVertex.size(); ++index )
                {
                    bResting = bResting && ( outListVertex[index] - listPrevious[index] ).getLength() < kRestStepMeters;
                }
                restStreak   = bResting ? restStreak + 1 : 0;
                listPrevious = outListVertex;
            }
        }
    };
    using Internal = PhysicsSoftBodyTestInternal;
} // namespace

/** @brief [PhysicsSoftBodyTest] 정점이 없거나, 삼각형이 온전하지 않거나, 없는 정점을 가리키거나, 질량 · 반복 수가 0 이면 오류와 함께 무효 핸들이다 — 반쯤 만든 바디를 남기지 않는다 */
SW_TEST_CASE( PhysicsSoftBodyTest, InvalidDescriptionsAreRefused )
{
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyNeedsVertices" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyNamesVertex" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyTriangleRepeats" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyNeedsIterations" );
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );

    SW_EXPECT_FALSE( pScene->createSoftBody( PhysicsSoftBodyDesc{} ).isValid() );
    PhysicsSoftBodyDesc brokenTriangle = Internal::makeSheet( float3{}, false );
    brokenTriangle._listTriangleIndex.pop_back();
    SW_EXPECT_FALSE( pScene->createSoftBody( brokenTriangle ).isValid() );
    PhysicsSoftBodyDesc noMass = Internal::makeSheet( float3{}, false );
    noMass._vertexMass         = 0.0f;
    SW_EXPECT_FALSE( pScene->createSoftBody( noMass ).isValid() );
    PhysicsSoftBodyDesc unknownPin = Internal::makeSheet( float3{}, true );
    unknownPin._listPinnedVertex.push_back( Internal::kLastVertex + 1 );
    SW_EXPECT_FALSE( pScene->createSoftBody( unknownPin ).isValid() );
    PhysicsSoftBodyDesc repeatedVertex   = Internal::makeSheet( float3{}, false );
    repeatedVertex._listTriangleIndex[1] = repeatedVertex._listTriangleIndex[0];
    SW_EXPECT_FALSE( pScene->createSoftBody( repeatedVertex ).isValid() );
    PhysicsSoftBodyDesc noIteration = Internal::makeSheet( float3{}, false );
    noIteration._iterationCount     = 0;
    SW_EXPECT_FALSE( pScene->createSoftBody( noIteration ).isValid() );
}

/**
 * @brief [PhysicsSoftBodyTest] NaN 질량 · NaN 정점 · 음수 컴플라이언스 · 범위 밖 레이어 · 두 번 고정한 정점 · 상한을 넘는 정점 수는 오류와 함께 무효 핸들이다
 * @details NaN 은 `<= 0` 비교를 모두 통과해 Release 에서 Jolt 까지 갔다.
 */
SW_TEST_CASE( PhysicsSoftBodyTest, NonFiniteAndOutOfRangeValuesAreRefused )
{
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyNeedsVertices" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyVertexNotFinite" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyValuesInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyPinnedRepeats" );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyTooLarge" );
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();

    PhysicsSoftBodyDesc nanMass = Internal::makeSheet( float3{}, false );
    nanMass._vertexMass         = nan;
    SW_EXPECT_FALSE( pScene->createSoftBody( nanMass ).isValid() );
    PhysicsSoftBodyDesc nanVertex = Internal::makeSheet( float3{}, false );
    nanVertex._listVertex[1]._y   = nan;
    SW_EXPECT_FALSE( pScene->createSoftBody( nanVertex ).isValid() );
    PhysicsSoftBodyDesc negativeCompliance = Internal::makeSheet( float3{}, false );
    negativeCompliance._stretchCompliance  = -1.0f;
    SW_EXPECT_FALSE( pScene->createSoftBody( negativeCompliance ).isValid() );
    PhysicsSoftBodyDesc badLayer = Internal::makeSheet( float3{}, false );
    badLayer._layer              = 200;
    SW_EXPECT_FALSE( pScene->createSoftBody( badLayer ).isValid() );
    PhysicsSoftBodyDesc pinnedTwice = Internal::makeSheet( float3{}, true );
    pinnedTwice._listPinnedVertex.push_back( 0u );
    SW_EXPECT_FALSE( pScene->createSoftBody( pinnedTwice ).isValid() );
    PhysicsSoftBodyDesc tooLarge = Internal::makeSheet( float3{}, false );
    tooLarge._listVertex.resize( 65537, float3{} );
    SW_EXPECT_FALSE( pScene->createSoftBody( tooLarge ).isValid() );
    SW_EXPECT_LOG( "PhysicsScene.SoftBodySkinnedVertex2" ); // NaN 가중치는 합 검사를 통과했다
    PhysicsSoftBodyDesc nanWeight = Internal::makeSheet( float3{}, false );
    nanWeight._listInverseBind.push_back( float4x4::makeScale( 1.0f ) );
    PhysicsSoftBodySkinnedVertex skinned;
    skinned._arrWeight[0] = PhysicsSoftBodySkinnedVertex::SkinWeight{ 0, nan };
    skinned._weightCount  = 1;
    nanWeight._listSkinnedVertex.push_back( skinned );
    SW_EXPECT_FALSE( pScene->createSoftBody( nanWeight ).isValid() );
}

/** @brief [PhysicsSoftBodyTest] 고정한 윗줄은 제자리에, 나머지는 중력에 매달린다 — 변은 늘어나지 않아 아랫줄까지의 길이가 격자 길이 그대로다 */
SW_TEST_CASE( PhysicsSoftBodyTest, PinnedRowHoldsAndEdgesDoNotStretch )
{
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsSoftBodyDesc desc                = Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, true );
    desc._rotation                          = quaternion::makeFromAxisAngle( float3{ 1.0f, 0.0f, 0.0f }, MathUtil::kPi * 0.25f ); // 45° 로 들어 올린 채 놓는다 — 매달리려면 흔들려 내려와야 한다
    desc._linearDamping                     = 1.0f;
    desc._iterationCount                    = 16;
    const PhysicsSoftBodyHandle softBody    = pScene->createSoftBody( desc );
    const float32               sheetLength = static_cast<float32>( Internal::kRowCount - 1 ) * Internal::kSpacing;
    SW_REQUIRE_TRUE( softBody.isValid() );
    vector<float3> listVertex;
    Internal::stepUntilRest( *pScene, softBody, 600, listVertex );
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kLastVertex + 1 ), listVertex.size() );
    for ( uint32 column = 0; column < Internal::kColumnCount; ++column )
    {
        SW_EXPECT_NEAR( static_cast<float32>( column ) * Internal::kSpacing, listVertex[column]._x, 1.0e-3f );
        SW_EXPECT_NEAR( 5.0f, listVertex[column]._y, 1.0e-3f );
        SW_EXPECT_NEAR( 0.0f, listVertex[column]._z, 1.0e-3f );
    }
    SW_EXPECT_NEAR( 5.0f - sheetLength, listVertex[Internal::kLastVertex]._y, 0.05f ); // 아래로 똑바로 매달렸다
    SW_EXPECT_NEAR( 0.0f, listVertex[Internal::kLastVertex]._z, 0.1f );
}

/** @brief [PhysicsSoftBodyTest] 고정 정점은 `setSoftBodyPinnedTransform` 이 준 자세로 옮겨지고, 매달린 나머지가 따라온다(자던 바디도 깨운다) */
SW_TEST_CASE( PhysicsSoftBodyTest, PinnedVerticesFollowTheTransform )
{
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsSoftBodyDesc desc             = Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, true );
    desc._linearDamping                  = 1.0f;
    const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( desc );
    SW_REQUIRE_TRUE( softBody.isValid() );
    vector<float3> listVertex;
    Internal::stepUntilRest( *pScene, softBody, 300, listVertex ); // 매달려 쉰다(잠들 수 있다)

    // 걸음마다 조금씩 옮긴다(`ClothComponent` 와 같다) — 한 걸음에 몇 미터를 순간 이동시키면 천이 그 속도로 튕겨 올라 거꾸로 접힌다.
    constexpr uint32 kMoveStepCount = 120;
    for ( uint32 index = 1; index <= kMoveStepCount; ++index )
    {
        const float32 alpha = static_cast<float32>( index ) / static_cast<float32>( kMoveStepCount );
        pScene->setSoftBodyPinnedTransform( softBody, float3{ 2.0f * alpha, 5.0f + 3.0f * alpha, 0.0f }, quaternion{} );
        Internal::step( *pScene, 1 );
    }
    Internal::stepUntilRest( *pScene, softBody, 300, listVertex );
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kLastVertex + 1 ), listVertex.size() );
    SW_EXPECT_NEAR( 2.0f, listVertex[0]._x, 1.0e-3f );
    SW_EXPECT_NEAR( 8.0f, listVertex[0]._y, 1.0e-3f );
    SW_EXPECT_NEAR( 7.0f, listVertex[Internal::kLastVertex]._y, 0.2f );
    SW_EXPECT_NEAR( 2.5f, listVertex[Internal::kLastVertex]._x, 0.2f );
}

/** @brief [PhysicsSoftBodyTest] 고정하지 않은 천은 떨어져 바닥 위에서 멈춘다(정점 반지름만큼 떨어져 뚫지 않는다) */
SW_TEST_CASE( PhysicsSoftBodyTest, FreeSheetRestsOnTheFloor )
{
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type        = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( floor ).isValid() );
    const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( Internal::makeSheet( float3{ 0.0f, 2.0f, 0.0f }, false ) );
    SW_REQUIRE_TRUE( softBody.isValid() );
    vector<float3> listVertex;
    Internal::stepUntilRest( *pScene, softBody, 300, listVertex ); // 떨어지는 동안은 쉬지 않으니 쉰 자리는 바닥 위다
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kLastVertex + 1 ), listVertex.size() );
    for ( const float3& vertex : listVertex )
    {
        SW_EXPECT_TRUE( vertex._y > -0.02f );
        SW_EXPECT_TRUE( vertex._y < 1.5f ); // 처음(1 ~ 2 m)에서 내려와 쓰러졌다
    }
}

/**
 * @brief [PhysicsSoftBodyTest] 천을 지우면 그 경계에 닿아 잠든 강체가 깬다 — 천에 얹혀 잠든 바디가 받침을 잃고 공중에 남지 않는다
 * @details 상자는 매달린 천 바로 옆(정점 반지름 0.01 m 보다 멀고 투기적 접촉 거리 0.02 m 보다 가깝게)의 바닥에서 잠든다. 천과 닿지 않아 잠드는 것은 천과 무관하고, 지울 때의 깨우기만 본다.
 */
SW_TEST_CASE( PhysicsSoftBodyTest, DestroyingASheetWakesTheBodyBesideIt )
{
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type        = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( floor ).isValid() );
    constexpr float32 kBoxHalf  = 0.25f;
    constexpr float32 kSheetGap = 0.015f;
    PhysicsBodyDesc3D box;
    box._listShape.push_back( PhysicsShapeDesc3D{} );
    box._listShape[0]._type        = PhysicsShapeType3D::Box;
    box._listShape[0]._halfExtents = float3{ kBoxHalf, kBoxHalf, kBoxHalf };
    box._position                  = float3{ kBoxHalf, kBoxHalf, -( kBoxHalf + kSheetGap ) };
    const PhysicsBodyHandle boxBody = pScene->createBody( box );
    SW_REQUIRE_TRUE( boxBody.isValid() );
    // 윗줄을 고정한 천은 z 0 평면에 곧게 매달려 상자 옆면(z -kSheetGap)과 나란하다.
    const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( Internal::makeSheet( float3{ 0.0f, 1.2f, 0.0f }, true ) );
    SW_REQUIRE_TRUE( softBody.isValid() );
    constexpr uint32 kMaxSleepStepCount = 600;
    for ( uint32 stepIndex = 0; stepIndex < kMaxSleepStepCount && pScene->isBodySleeping( boxBody ) == false; ++stepIndex )
    {
        pScene->step( Internal::kFrame );
    }
    SW_REQUIRE_TRUE( pScene->isBodySleeping( boxBody ) );

    pScene->destroySoftBody( softBody );
    SW_EXPECT_FALSE( pScene->isBodySleeping( boxBody ) );
}

/** @brief [PhysicsSoftBodyTest] 중력 배율을 0 으로 바꾼 천은 떠 있고, 되돌리면 다시 떨어진다(반중력 지역 필드의 길) */
SW_TEST_CASE( PhysicsSoftBodyTest, GravityFactorFollowsTheSetter )
{
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, false ) );
    SW_REQUIRE_TRUE( softBody.isValid() );
    vector<float3> listVertex;
    pScene->setSoftBodyGravityFactor( softBody, 0.0f );
    for ( int32 step = 0; step < 60; ++step )
    {
        pScene->step( 1.0f / 60.0f );
    }
    SW_REQUIRE_TRUE( pScene->tryGetSoftBodyVertices( softBody, listVertex ) );
    SW_EXPECT_NEAR( 5.0f, listVertex.front()._y, 0.05f );

    pScene->setSoftBodyGravityFactor( softBody, 1.0f );
    for ( int32 step = 0; step < 60; ++step )
    {
        pScene->step( 1.0f / 60.0f );
    }
    SW_REQUIRE_TRUE( pScene->tryGetSoftBodyVertices( softBody, listVertex ) );
    SW_EXPECT_TRUE( listVertex.front()._y < 3.0f );
}

/** @brief [PhysicsSoftBodyTest] 뼈 스킨 구속 정점(최대 거리 0)은 준 뼈 자세를 따르고, 뼈 수가 다른 자세는 오류와 함께 무시한다 */
SW_TEST_CASE( PhysicsSoftBodyTest, SkinnedVerticesFollowTheJoint )
{
    SW_EXPECT_LOG( "PhysicsScene.SoftBodySkinningPose" );
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsSoftBodyDesc desc = Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, false );
    desc._listInverseBind.push_back( float4x4::makeScale( 1.0f ) );
    for ( uint32 column = 0; column < Internal::kColumnCount; ++column )
    {
        PhysicsSoftBodySkinnedVertex skinned;
        skinned._vertex       = column;
        skinned._arrWeight[0] = PhysicsSoftBodySkinnedVertex::SkinWeight{ 0, 1.0f };
        skinned._weightCount  = 1;
        skinned._maxDistance  = 0.0f;
        desc._listSkinnedVertex.push_back( skinned );
    }
    const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( desc );
    SW_REQUIRE_TRUE( softBody.isValid() );
    const vector<float4x4> listJoint{ float4x4::makeTrs( float3{ 1.0f, 6.0f, 0.0f }, quaternion{}, float3{ 1.0f, 1.0f, 1.0f } ) };
    pScene->setSoftBodySkinningPose( softBody, listJoint, true );
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        pScene->setSoftBodySkinningPose( softBody, listJoint, false );
        pScene->step( Internal::kFrame );
    }
    vector<float3> listVertex;
    SW_REQUIRE_TRUE( pScene->tryGetSoftBodyVertices( softBody, listVertex ) );
    SW_EXPECT_NEAR( 1.0f, listVertex[0]._x, 0.02f );
    SW_EXPECT_NEAR( 6.0f, listVertex[0]._y, 0.02f );
    SW_EXPECT_TRUE( listVertex[Internal::kLastVertex]._y < 5.8f ); // 나머지는 매달린다

    pScene->setSoftBodySkinningPose( softBody, vector<float4x4>{}, false ); // 뼈 수가 다르다
}

/**
 * @brief [PhysicsSoftBodyTest] 떨어지는 천을 뜬 시뮬레이션 상태를 다른 실행처럼 지은 새 씬(다른 사용자 값 · 다른 바닥 번호)에 되돌리면 다음 120 스텝의 정점이 기록과 비트까지 같다
 * @details 리플레이 키(`ScenePhysicsSubsystem::writeSimulationState`)가 천을 싣는 길이다. 정점 위치 · 속도가 빠지면 되돌린 천이 지은 자리에서 다시 떨어져 첫 스텝부터 갈린다.
 *          뜬 뒤 천이 바닥에 닿아 바닥과의 충돌도 지난다.
 */
SW_TEST_CASE( PhysicsSoftBodyTest, SimulationStateReplaysClothExactly )
{
    constexpr uint64 kRecordedFloor = 100;
    constexpr uint64 kRecordedCloth = 7;
    constexpr uint64 kReplayFloor   = 200;
    constexpr uint64 kReplayCloth   = 9;
    const auto       build          = []( IPhysicsScene3D& scene, uint64 floorUserData, uint64 clothUserData, bool bOtherRun )
    {
        PhysicsBodyDesc3D floor;
        floor._listShape.push_back( PhysicsShapeDesc3D{} );
        floor._listShape[0]._type        = PhysicsShapeType3D::Box;
        floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
        floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
        floor._type                      = PhysicsBodyType::Static;
        floor._userData                  = floorUserData;
        if ( bOtherRun )
            scene.destroyBody( scene.createBody( floor ) );                                   // 바닥의 Jolt 번호를 바꾼다 — 되돌리기가 바닥을 저장된 번호로 다시 짓는다
        PhysicsSoftBodyDesc cloth = Internal::makeSheet( float3{ 0.0f, 3.0f, 0.0f }, false ); // 아랫줄이 2 m 위다
        cloth._userData           = clothUserData;
        return scene.createBody( floor ).isValid() ? scene.createSoftBody( cloth ) : PhysicsSoftBodyHandle{};
    };
    const auto record = []( IPhysicsScene3D& scene, PhysicsSoftBodyHandle softBody, uint32 stepCount, vector<float3>& outListVertex )
    {
        vector<float3> listVertex;
        for ( uint32 step = 0; step < stepCount; ++step )
        {
            scene.step( Internal::kFrame );
            SW_REQUIRE_TRUE( scene.tryGetSoftBodyVertices( softBody, listVertex ) );
            outListVertex.insert( outListVertex.end(), listVertex.begin(), listVertex.end() );
        }
    };

    const unique_ptr<IPhysicsScene3D> pRecorded = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pRecorded.get() );
    const PhysicsSoftBodyHandle recordedCloth = build( *pRecorded, kRecordedFloor, kRecordedCloth, false );
    SW_REQUIRE_TRUE( recordedCloth.isValid() );
    Internal::step( *pRecorded, 20 ); // 떨어지는 중(아직 바닥 위)에 뜬다
    vector<uint8> state;
    SW_REQUIRE_TRUE( pRecorded->saveSimulationState( state ) );
    vector<float3> listExpected;
    record( *pRecorded, recordedCloth, 120, listExpected );

    const unique_ptr<IPhysicsScene3D> pReplay = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pReplay.get() );
    const PhysicsSoftBodyHandle replayCloth = build( *pReplay, kReplayFloor, kReplayCloth, true );
    SW_REQUIRE_TRUE( replayCloth.isValid() );
    const unordered_map<uint64, uint64> mapUserData{
        {kRecordedFloor, kReplayFloor},
        {kRecordedCloth, kReplayCloth}
    };
    SW_REQUIRE_TRUE( pReplay->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, mapUserData ) );
    vector<float3> listActual;
    record( *pReplay, replayCloth, 120, listActual );
    SW_REQUIRE_EQUAL( listExpected.size(), listActual.size() );
    uint32 differingCount = 0;
    for ( size_t index = 0; index < listExpected.size(); ++index )
    {
        const bool bSame = listActual[index]._x == listExpected[index]._x && listActual[index]._y == listExpected[index]._y && listActual[index]._z == listExpected[index]._z;
        differingCount += bSame ? 0u : 1u;
    }
    SW_EXPECT_EQUAL( 0u, differingCount );
    // 기록한 구간에 바닥까지 내려왔다. 닿은 뒤 천이 쓰러지며 아래 정점이 다시 올라가므로 마지막 값이 아니라 구간의 가장 낮은 높이를 본다.
    float32 lowestY = listExpected.front()._y;
    for ( const float3& vertex : listExpected )
    {
        lowestY = MathUtil::min( lowestY, vertex._y );
    }
    SW_EXPECT_TRUE( lowestY < 0.1f );
}

/** @brief [PhysicsSoftBodyTest] 지운 핸들은 무효이고 정점을 주지 않는다. 다시 만든 바디가 같은 칸을 써도 옛 핸들은 살아나지 않는다. 반복 수는 1 이상이다 */
SW_TEST_CASE( PhysicsSoftBodyTest, DestroyedHandleStaysDead )
{
    SW_EXPECT_LOG( "PhysicsScene.SoftBodyIterationCount" );
    const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const PhysicsSoftBodyHandle first = pScene->createSoftBody( Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, true ) );
    SW_REQUIRE_TRUE( pScene->isSoftBodyValid( first ) );
    pScene->setSoftBodyIterationCount( first, 0 ); // 거절한다
    pScene->setSoftBodyIterationCount( first, 2 );
    pScene->destroySoftBody( first );
    SW_EXPECT_FALSE( pScene->isSoftBodyValid( first ) );
    const PhysicsSoftBodyHandle second = pScene->createSoftBody( Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, true ) );
    SW_EXPECT_TRUE( pScene->isSoftBodyValid( second ) );
    SW_EXPECT_FALSE( pScene->isSoftBodyValid( first ) );
    vector<float3> listVertex{ float3{} };
    SW_EXPECT_FALSE( pScene->tryGetSoftBodyVertices( first, listVertex ) );
    SW_EXPECT_TRUE( listVertex.empty() );
    pScene->destroySoftBody( first ); // 다시 지워도 새 바디는 그대로다
    SW_EXPECT_TRUE( pScene->isSoftBodyValid( second ) );
}

/**
 * @brief [PhysicsSoftBodyTest] 같은 씬에 먼저 만든 천이 있어도 뒤에 만든 천은 혼자 만든 것과 비트까지 같게 돈다 — 값이 같으면 구속을 나눠 쓰고, 조금이라도 다르면 따로 짓는다
 * @details 다른 값 둘: 늘어남 컴플라이언스, 그리고 `float3 ==` 가 같다고 보는 5e-7 m 어긋난 정점(정점 위치는 공유 설정에서 온다).
 */
SW_TEST_CASE( PhysicsSoftBodyTest, SheetsSharingConstraintsMatchSheetsMadeAlone )
{
    PhysicsSoftBodyDesc       base     = Internal::makeSheet( float3{ 0.0f, 5.0f, 0.0f }, true );
    PhysicsSoftBodyDesc       elastic  = base;
    elastic._stretchCompliance         = 1.0e-2f;
    PhysicsSoftBodyDesc shifted        = base;
    shifted._listVertex[Internal::kLastVertex]._x += 5.0e-7f;
    PhysicsSoftBodyDesc first = base;
    first._position           = float3{ 10.0f, 5.0f, 0.0f }; // 값은 같고 자리만 다르다

    // 만든 직후의 정점과 60 걸음 뒤의 정점을 잇는다.
    const auto run = []( const PhysicsSoftBodyDesc* pEarlier, const PhysicsSoftBodyDesc& desc, vector<float3>& outListVertex )
    {
        const unique_ptr<IPhysicsScene3D> pScene = Internal::createScene();
        SW_REQUIRE_NOT_NULL( pScene.get() );
        if ( pEarlier != nullptr )
            SW_REQUIRE_TRUE( pScene->createSoftBody( *pEarlier ).isValid() );
        const PhysicsSoftBodyHandle softBody = pScene->createSoftBody( desc );
        SW_REQUIRE_TRUE( softBody.isValid() );
        SW_REQUIRE_TRUE( pScene->tryGetSoftBodyVertices( softBody, outListVertex ) );
        Internal::step( *pScene, 60 );
        vector<float3> listStepped;
        SW_REQUIRE_TRUE( pScene->tryGetSoftBodyVertices( softBody, listStepped ) );
        outListVertex.insert( outListVertex.end(), listStepped.begin(), listStepped.end() );
    };
    const auto countDifferent = []( const vector<float3>& lhs, const vector<float3>& rhs )
    {
        uint32 differingCount = lhs.size() == rhs.size() ? 0u : 1u;
        for ( size_t index = 0; index < lhs.size() && index < rhs.size(); ++index )
        {
            const bool bSame = lhs[index]._x == rhs[index]._x && lhs[index]._y == rhs[index]._y && lhs[index]._z == rhs[index]._z;
            differingCount += bSame ? 0u : 1u;
        }
        return differingCount;
    };

    for ( const PhysicsSoftBodyDesc* pDesc : { &base, &elastic, &shifted } )
    {
        vector<float3> listAlone;
        vector<float3> listBeside;
        run( nullptr, *pDesc, listAlone );
        run( &first, *pDesc, listBeside );
        SW_EXPECT_EQUAL( 0u, countDifferent( listAlone, listBeside ) );
    }
}

SW_TEST_FILE_END()
