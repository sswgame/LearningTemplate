// PoseAfterimageTest — 잔상의 투명도 곡선과 사본 풀(nogpu, 메시 에셋 없음).
#include "pch.h"

#include "Engine/Animation/Component/PoseAfterimageComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include "Core/Container/EnumArray.h"

SW_TEST_FILE_BEGIN( TestPoseAfterimage )

using namespace sw;

namespace
{
    /** @struct PoseAfterimageComponentTestAccess @brief `PoseAfterimageComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PoseAfterimageComponentTestAccess
    {
        static constexpr const utf8* kComputeOpacity = "computeOpacity";

        static float32 computeOpacity( const FloatCurve& opacityOverLife, float32 ageRatio, float32 baseAlpha ) { return test::ReflectedMethod<float32( const FloatCurve&, float32, float32 )>::callStatic<PoseAfterimageComponent>( kComputeOpacity, opacityOverLife, ageRatio, baseAlpha ); }
    };

    // 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
    constexpr const utf8* kCapturingField    = "_bCapturing";
    constexpr const utf8* kCaptureCountField = "_captureCount";

    /** @brief 본 0 에 모두 매인 삼각형 스킨 메시입니다. */
    shared_ptr<Mesh> makeSkinnedMesh()
    {
        vector<MeshVertex>     listVertex( 3 );
        vector<MeshSkinVertex> listSkin( 3 );
        for ( uint32 index = 0; index < 3; ++index )
        {
            listVertex[index]._arrPosition[0] = static_cast<float32>( index );
            listVertex[index]._arrNormal[2]   = 1.0f;
            listSkin[index]._arrWeight[0]     = 1.0f;
        }
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( listVertex ) );
        SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 2u ) ) );
        return mesh;
    }
} // namespace

/** @brief [PoseAfterimageTest] 투명도는 수명 비율 곡선 × 색 알파이고 0..1 로 자르며, 키가 없으면 0 이다 */
SW_TEST_CASE( PoseAfterimageTest, OpacityFollowsTheCurve )
{
    FloatCurve curve;
    (void)curve.addKey( 0.0f, 1.0f );
    (void)curve.addKey( 1.0f, 0.0f );
    SW_EXPECT_NEAR( 0.6f, PoseAfterimageComponentTestAccess::computeOpacity( curve, 0.0f, 0.6f ), 1e-5f );
    SW_EXPECT_NEAR( 0.3f, PoseAfterimageComponentTestAccess::computeOpacity( curve, 0.5f, 0.6f ), 1e-4f );
    SW_EXPECT_NEAR( 0.0f, PoseAfterimageComponentTestAccess::computeOpacity( curve, 2.0f, 0.6f ), 1e-5f ); // 비율은 1 에서 자른다
    SW_EXPECT_NEAR( 1.0f, PoseAfterimageComponentTestAccess::computeOpacity( curve, 0.0f, 3.0f ), 1e-5f ); // 결과는 1 에서 자른다
    SW_EXPECT_NEAR( 0.0f, PoseAfterimageComponentTestAccess::computeOpacity( FloatCurve{}, 0.0f, 1.0f ), 1e-5f );
}

/** @brief [PoseAfterimageTest] 시작할 때 사본 풀을 꺼 둔 채 만들고, 스킨 메시를 아직 입지 않은 원본은 잔상을 남기지 않으며, 끝나면 남기기를 멈춘다 */
SW_TEST_CASE( PoseAfterimageTest, PoolIsPreparedAndReleased )
{
    SW_EXPECT_LOG( "PoseAfterimage.NoOpacityCurve" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Actor" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkeletalMeshComponent>() );
    PoseAfterimageComponent* pAfterimage = pObject->addComponent<PoseAfterimageComponent>();
    SW_REQUIRE_NOT_NULL( pAfterimage );

    pAfterimage->onBeginPlay();
    SW_REQUIRE_NOT_NULL( manager.findGameObjectByName( hashed_string( "Actor_Afterimage0" ) ) );
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( "Actor_Afterimage5" ) ) != nullptr ); // 기본 6
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( "Actor_Afterimage6" ) ) == nullptr );
    SW_EXPECT_FALSE( manager.findGameObjectByName( hashed_string( "Actor_Afterimage0" ) )->isActiveSelf() );

    pAfterimage->startCapturing();
    {
        TickContext context{ pAfterimage->getOwner(), GameSeconds{ 0.5f } };
        pAfterimage->onTick( context );
    }
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<bool>( *pAfterimage, kCapturingField ) );
    SW_EXPECT_EQUAL( 0u, test::ReflectedFieldRead::read<uint32>( *pAfterimage, kCaptureCountField ) ); // 스킨 원본이 없다 — 다음 간격에 다시 본다
    SW_EXPECT_EQUAL( 0u, pAfterimage->countVisibleGhosts() );

    pAfterimage->onEndPlay();
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pAfterimage, kCapturingField ) );
}

/**
 * @brief [PoseAfterimageTest] 포즈를 만드는 쪽(작업 · 리더)이 없는 유닛은 더러워도 고정 포즈를 지킨다 — 잔상 사본이 다음 프레임에 바인드 포즈로 돌아가지 않는다
 * @details 사본은 스킨 원본을 바꾸며 포즈가 더러워지고(setSkinSourceMesh), 다음 평가의 기본 포즈 단계가 레퍼런스로 덮어 바인드 포즈 잔상이 보였다.
 */
SW_TEST_CASE( PoseAfterimageTest, FrozenPoseSurvivesTheNextEvaluation )
{
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "arm" ), 0, BoneTransform{} );
    GameObjectManager manager;
    GameObject*       pGhost = manager.createGameObject( hashed_string( "Ghost" ) );
    SW_REQUIRE_NOT_NULL( pGhost );
    SkeletalMeshComponent* pMesh = pGhost->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( skeleton );

    Pose          frozen = pMesh->getLocalPose();
    BoneTransform raised{};
    raised._translation = float3{ 0.0f, 0.7f, 0.0f };
    frozen.setBoneTransform( 1, raised );
    SW_REQUIRE_TRUE( pMesh->applyRewindPose( frozen ) );
    pMesh->markPoseDirty(); // 스킨 원본 교체 · 스킨 바인딩 갱신이 남기는 상태

    SW_REQUIRE_TRUE( pMesh->beginAnimationFrame( 0.016f, 1, 1 ) );
    for ( const AnimationPhase animationPhase : EnumRange<AnimationPhase>{} )
    {
        pMesh->runAnimationPhase( animationPhase );
    }
    pMesh->finishAnimationFrame();
    SW_EXPECT_NEAR( 0.7f, pMesh->getLocalPose().getBoneTransform( 1 )._translation._y, 1e-6f );
    SW_EXPECT_FALSE( pMesh->beginAnimationFrame( 0.016f, 2, 2 ) ); // 더러움이 풀려 다음 프레임은 쉰다
}

/**
 * @brief [PoseAfterimageTest] 이미 그리는 스킨 원본을 다시 넘기면 포즈를 다시 만들지 않고, 다른 메시를 넘기면 다시 만든다
 * @details 외형 재조립이 같은 차림의 구운 메시를 다시 건넨다. 다시 묶으면 군중 묶음 · 팔로워 · 메시 사건이 함께 다시 돈다.
 */
SW_TEST_CASE( PoseAfterimageTest, SameSkinSourceDoesNotRebind )
{
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "arm" ), 0, BoneTransform{} );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( skeleton );
    const shared_ptr<Mesh> source = makeSkinnedMesh();

    pMesh->setSkinSourceMesh( source );
    SW_REQUIRE_TRUE( pMesh->beginAnimationFrame( 0.016f, 1, 1 ) );
    for ( const AnimationPhase animationPhase : EnumRange<AnimationPhase>{} )
    {
        pMesh->runAnimationPhase( animationPhase );
    }
    pMesh->finishAnimationFrame();

    pMesh->setSkinSourceMesh( source );
    SW_EXPECT_FALSE( pMesh->beginAnimationFrame( 0.016f, 2, 2 ) );
    pMesh->setSkinSourceMesh( makeSkinnedMesh() );
    SW_EXPECT_TRUE( pMesh->beginAnimationFrame( 0.016f, 3, 3 ) );
}

SW_TEST_FILE_END()
