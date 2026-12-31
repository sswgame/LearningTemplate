// LocomotionWarpingTest — 방향 보정이 돌리는 뼈는 이름으로 정한다. 푼 본 번호를 기억해도 스켈레톤이나 뼈 목록이 바뀌면 같은 이름의 뼈를 돌린다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/LocomotionWarpingComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLocomotionWarping )

using namespace sw;

namespace
{
    /** @brief 뿌리 @p pRootName 아래 자식 @p pChildName 하나인 스켈레톤입니다. */
    shared_ptr<Skeleton> makeTwoBoneSkeleton( const utf8* pRootName, const utf8* pChildName )
    {
        shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        (void)skeleton->addBone( hashed_string( pRootName ), -1, BoneTransform{} );
        (void)skeleton->addBone( hashed_string( pChildName ), 0, BoneTransform{} );
        return skeleton;
    }

    /** @brief 방향 각을 1 라디안으로 두고 한 프레임을 돌립니다(마무리가 각을 이동에서 다시 재므로 프레임마다 둔다). */
    void runOrientedFrame( LocomotionWarpingComponent& warping, SkeletalMeshComponent& mesh, uint64 frameIndex )
    {
        const PropertyInfo& angle = LocomotionWarpingComponent::StaticType()->requireCodeProperty( hashed_string( "_orientationAngle" ) );
        *angle.getValuePointer<float32>( static_cast<void*>( &warping ) ) = 1.0f;
        mesh.markPoseDirty();
        if ( mesh.beginAnimationFrame( 1.0f / 60.0f, frameIndex, frameIndex ) == false )
            return;
        mesh.prepareAnimationTasks();
        for ( const AnimationPhase phase : EnumRange<AnimationPhase>{} )
        {
            mesh.runAnimationPhase( phase );
        }
        mesh.finishAnimationFrame();
    }

    /** @brief 로컬 회전의 w 입니다. 돌지 않은 본은 1, 방향 각 1 라디안을 다 받은 본은 cos(0.5) 입니다. */
    float32 rotationW( const SkeletalMeshComponent& mesh, uint32 boneIndex )
    {
        return MathUtil::abs( mesh.getLocalPose().getBoneTransform( boneIndex )._rotation._w );
    }
} // namespace

/** @brief [LocomotionWarpingTest] 방향 보정은 스켈레톤을 바꾸거나 뼈 목록을 고친 뒤에도 적힌 이름의 뼈를 돌린다 */
SW_TEST_CASE( LocomotionWarpingTest, OrientationBoneFollowsTheNameAfterSkeletonOrListChange )
{
    constexpr float32 kTurnedW = 0.877583f; // cos(0.5)

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent*      pMesh    = pObject->addComponent<SkeletalMeshComponent>();
    LocomotionWarpingComponent* pWarping = pObject->addComponent<LocomotionWarpingComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_REQUIRE_NOT_NULL( pWarping );
    pMesh->setSkeleton( makeTwoBoneSkeleton( "pelvis", "spine" ) );

    const TypeInfo* pType = LocomotionWarpingComponent::StaticType();
    *pType->requireCodeProperty( hashed_string( "_speedCurve" ) ).getValuePointer<hashed_string>( static_cast<void*>( pWarping ) ) = hashed_string( "Speed" );
    vector<LocomotionOrientationBone>& listBone = *pType->requireCodeProperty( hashed_string( "_listOrientationBone" ) ).getValuePointer<vector<LocomotionOrientationBone>>( static_cast<void*>( pWarping ) );
    listBone.push_back( LocomotionOrientationBone{} );
    listBone.back()._bone = hashed_string( "spine" );
    manager.beginPlay();

    runOrientedFrame( *pWarping, *pMesh, 1 );
    SW_EXPECT_NEAR( kTurnedW, rotationW( *pMesh, 1 ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, rotationW( *pMesh, 0 ), 1e-4f );

    pMesh->setSkeleton( makeTwoBoneSkeleton( "spine", "pelvis" ) ); // 같은 이름이 다른 번호에 있다
    runOrientedFrame( *pWarping, *pMesh, 2 );
    SW_EXPECT_NEAR( kTurnedW, rotationW( *pMesh, 0 ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, rotationW( *pMesh, 1 ), 1e-4f );

    listBone.back()._bone = hashed_string( "pelvis" ); // 인스펙터가 줄을 고친 것과 같다
    runOrientedFrame( *pWarping, *pMesh, 3 );
    SW_EXPECT_NEAR( 1.0f, rotationW( *pMesh, 0 ), 1e-4f );
    SW_EXPECT_NEAR( kTurnedW, rotationW( *pMesh, 1 ), 1e-4f );
}

SW_TEST_FILE_END()
