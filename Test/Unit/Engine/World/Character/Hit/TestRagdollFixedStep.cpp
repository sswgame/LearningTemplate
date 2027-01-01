// RagdollFixedStepTest: 여러 래그돌의 고정 스텝 묶음(`RagdollComponent` 의 스텝 앞 · 프레임 끝 훅)이 래그돌마다 제 포즈를 따르고 제 바디 자세를 읽는다(nogpu, 물리 백엔드 있음).
#include "pch.h"

#include "Core/Path/AbsolutePath.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Physics/Scene/ScenePhysicsSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRagdollFixedStep )

using namespace sw;

namespace
{
    /** @brief 바디 둘짜리 래그돌을 한 줄로 세운 씬입니다. */
    struct RagdollFixedStepTestFixture
    {
        static constexpr uint32      kRagdollCount      = 8;
        static constexpr float32     kSpacing           = 5.0f;
        static constexpr const utf8* kAssetName         = "ragdoll_fixed_step.physics.xml";
        static constexpr const utf8* kPhysicsModelField = "_listPhysicsModel";

        test::ScopedScratchDomain      _domain{}; ///< 물리 에셋 파일이 사는 도메인(매니저보다 오래 산다)
        GameObjectManager              _manager{};
        vector<SkeletalMeshComponent*> _listUnit{};
        vector<RagdollComponent*>      _listRagdoll{};
        float32                        _stepSeconds{ 0.0f };

        RagdollFixedStepTestFixture()
        {
            PhysicsAsset asset;
            asset._listBody.push_back( makeBody( "pelvis" ) );
            asset._listBody.push_back( makeBody( "spine" ) );
            const optional<AbsolutePath> path = AbsolutePath::tryMake( _domain.makeDiskPath( kAssetName ).str() );
            SW_REQUIRE_TRUE( path.has_value() );
            SW_REQUIRE_TRUE( asset.saveToFile( *path ) );
            const shared_ptr<Skeleton> skeleton = makeSkeleton( { "pelvis", "spine" } );
            for ( uint32 index = 0; index < kRagdollCount; ++index )
            {
                fixed_string<constant::buffer::kMax32> name;
                formatstring( name, "Body%#", index );
                GameObject* const            pObject = _manager.createGameObject( hashed_string( name.view() ) );
                SkeletalMeshComponent* const pUnit   = pObject->addComponent<SkeletalMeshComponent>();
                RagdollComponent* const      pBody   = pObject->addComponent<RagdollComponent>();
                SW_REQUIRE_TRUE( pUnit != nullptr && pBody != nullptr );
                pUnit->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones ); // 히트 존은 화면 밖에서도 본이 필요하다
                pUnit->setSkeleton( skeleton );
                pUnit->setLocalPosition( makePosition( index, 0.0f ) );
                pBody->setPhysicsAssetPath( test::ScopedScratchDomain::makeID( kAssetName ).view() );
                _listUnit.push_back( pUnit );
                _listRagdoll.push_back( pBody );
            }
            _manager.beginPlay();
            ScenePhysicsSubsystemTestAccess::step( getPhysics(), GameSeconds{ 0.0f } );
            _stepSeconds = getPhysics().getStepClock().getTimestep().getStep().count();
        }

        /** @brief @p listBone 을 차례로 이은 사슬 스켈레톤입니다. */
        static shared_ptr<Skeleton> makeSkeleton( const vector<const utf8*>& listBone )
        {
            shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
            for ( size_t index = 0; index < listBone.size(); ++index )
            {
                (void)skeleton->addBone( hashed_string( listBone[index] ), static_cast<int32>( index ) - 1, BoneTransform{} );
            }
            return skeleton;
        }

        static PhysicsAssetBodyDef makeBody( const utf8* pBone )
        {
            PhysicsAssetBodyDef body;
            body._bone = hashed_string( pBone );
            body._mass = 5.0f;
            body._listShape.emplace_back();
            body._listShape.back()._halfExtents = float3{ 0.1f, 0.1f, 0.1f };
            return body;
        }

        static float3 makePosition( uint32 index, float32 height ) { return float3{ kSpacing * static_cast<float32>( index ), height, 0.0f }; }

        /** @brief 번호마다 다른 높이입니다 — 남의 목표를 따라간 바디가 걸린다. */
        static float32 makeHeight( uint32 index ) { return 0.1f * static_cast<float32>( index + 1 ); }

        ScenePhysicsSubsystem& getPhysics() { return _manager.getSubsystem<ScenePhysicsSubsystem>(); }

        /** @brief 래그돌 @p index 의 뿌리 바디가 있는 월드 자리입니다. */
        float3 readRootBodyPosition( uint32 index )
        {
            float3                 position{};
            quaternion             rotation{};
            const PhysicsRagdoll&  ragdoll = _listRagdoll[index]->getRagdoll();
            const IPhysicsScene3D* pScene  = getPhysics().findScene3D();
            const bool             bRead   = pScene != nullptr && ragdoll.isEmpty() == false && pScene->tryGetBodyTransform( ragdoll._listBody[0], position, rotation );
            SW_EXPECT_TRUE( bRead );
            return position;
        }

        /** @brief 래그돌 @p index 가 프레임 끝에 읽어 둔 뿌리 뼈의 모델 공간 자리입니다. */
        float3 readRootModelPosition( uint32 index ) const
        {
            const vector<float4x4>& listModel = test::ReflectedFieldRead::readReference<vector<float4x4>>( *_listRagdoll[index], kPhysicsModelField );
            SW_EXPECT_FALSE( listModel.empty() );
            return listModel.empty() ? float3{} : listModel[0].getTranslation();
        }
    };
} // namespace

/**
 * @brief [RagdollFixedStepTest] 키네마틱 바디는 제 오브젝트를 따라간다 — 월드 행렬이 깨끗한 래그돌(워커)과 더티인 래그돌(게임 스레드)이 한 묶음에 섞여도 같다
 * @details 물리를 바로 부르면 방금 옮긴 오브젝트의 행렬은 아직 펼치지 않았다. 짝수 번호만 행렬을 미리 읽어 깨끗하게 둔다.
 */
SW_TEST_CASE( RagdollFixedStepTest, KinematicBodiesFollowTheirOwnObject )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._stepSeconds > 0.0f );
    for ( uint32 index = 0; index < Fixture::kRagdollCount; ++index )
    {
        fixture._listUnit[index]->setLocalPosition( Fixture::makePosition( index, Fixture::makeHeight( index ) ) );
        if ( index % 2 == 0 )
            (void)fixture._listUnit[index]->getWorldMatrix();
        SW_REQUIRE_EQUAL( index % 2 != 0, fixture._listUnit[index]->isTransformDirty() );
    }
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds * 1.5f } );
    for ( uint32 index = 0; index < Fixture::kRagdollCount; ++index )
    {
        const float3 expected = Fixture::makePosition( index, Fixture::makeHeight( index ) );
        SW_EXPECT_NEAR( 0.0f, ( fixture.readRootBodyPosition( index ) - expected ).getLength(), 1.0e-2f );
    }
    fixture._manager.endPlay();
}

/** @brief [RagdollFixedStepTest] 쓰러진 래그돌은 떨어지고, 프레임 끝에 읽어 둔 모델 자세가 제 바디의 월드 자리와 맞는다 */
SW_TEST_CASE( RagdollFixedStepTest, FallenRagdollsReadTheirOwnBodies )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._stepSeconds > 0.0f );
    for ( RagdollComponent* const pRagdoll : fixture._listRagdoll )
    {
        pRagdoll->startRagdoll( float3{}, nullopt );
    }
    for ( uint32 frame = 0; frame < 20u; ++frame )
    {
        fixture._manager.update( GameSeconds{ fixture._stepSeconds * 1.5f } );
    }
    for ( uint32 index = 0; index < Fixture::kRagdollCount; ++index )
    {
        const float3 body = fixture.readRootBodyPosition( index );
        SW_EXPECT_TRUE( body._y < -0.1f );
        const float3 read = fixture.readRootModelPosition( index ) + fixture._listUnit[index]->getWorldPosition();
        SW_EXPECT_NEAR( 0.0f, ( body - read ).getLength(), 1.0e-3f );
    }
    fixture._manager.endPlay();
}

/**
 * @brief [RagdollFixedStepTest] 결함: 애니메이션 평가 뒤에 쓰러진 몸(다른 유닛의 알림이 준 맞음)은 충격이 아직 키네마틱인 바디에 가서 사라졌다 — 그 프레임의 스텝이 바로 민다
 * @details 변이: `onPhysicsFrameBegin` 이 바뀐 상태의 가중치를 다시 정하지 않으면 첫 스텝 뒤 속도가 0 이다.
 */
SW_TEST_CASE( RagdollFixedStepTest, ImpulseAfterTheAnimationEvaluationMovesTheBody )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._stepSeconds > 0.0f );
    RagdollComponent* const pRagdoll = fixture._listRagdoll[0];
    SW_REQUIRE_FALSE( pRagdoll->getRagdoll().isEmpty() );
    pRagdoll->startRagdoll( float3{ 0.0f, 0.0f, 40.0f }, 0u );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds * 1.5f } ); // 애니메이션 평가 없이 물리만 돈다
    SW_EXPECT_TRUE( pRagdoll->isBodyDynamic( 0 ) );
    SW_EXPECT_NEAR( 1.0f, pRagdoll->getBodyWeight( 0 ), 1.0e-6f );
    const IPhysicsScene3D* const pScene = fixture.getPhysics().findScene3D();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_EXPECT_TRUE( pScene->getLinearVelocity( pRagdoll->getRagdoll()._listBody[0] )._z > 0.5f );
    SW_EXPECT_FALSE( fixture._listRagdoll[1]->isBodyDynamic( 0 ) );
    fixture._manager.endPlay();
}

/** @brief [RagdollFixedStepTest] 쓰러진 몸을 되돌리면 가중치가 0 이고 키네마틱이다 — 쉬는 몸의 캡처를 건너뛰어도 남은 가중치가 없다 */
SW_TEST_CASE( RagdollFixedStepTest, ResetBodyKeepsNoWeight )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._stepSeconds > 0.0f );
    RagdollComponent* const pRagdoll = fixture._listRagdoll[0];
    pRagdoll->startRagdoll( float3{}, nullopt );
    fixture._manager.update( GameSeconds{ fixture._stepSeconds } );
    SW_EXPECT_NEAR( 1.0f, pRagdoll->getBodyWeight( 0 ), 1.0e-6f );
    SW_EXPECT_TRUE( pRagdoll->resetToSpawnState() == SpawnStateReset::Reset );
    fixture._manager.update( GameSeconds{ fixture._stepSeconds } );
    SW_EXPECT_NEAR( 0.0f, pRagdoll->getBodyWeight( 0 ), 1.0e-6f );
    SW_EXPECT_FALSE( pRagdoll->isBodyDynamic( 0 ) );
    fixture._manager.endPlay();
}

/**
 * @brief [RagdollFixedStepTest] 외형을 입기 전(암묵 스켈레톤)에는 바디를 세우지도 오류를 내지도 않고, 스켈레톤을 받으면 세우며, 스켈레톤이 바뀌면 새 뼈 번호로 다시 세운다
 * @details 변이: `onPhysicsFrameBegin` 의 `hasDataSkeleton` 검사를 빼면 `PhysicsAsset.BoneNotSkeleton` 오류로 진다(첫 외형 조립이 프레임을 나눠 서면서 부하 시나리오 셋이 이렇게 졌다).
 *          `refreshBoneNames` 결과로 다시 세우지 않으면 뼈 번호 단언이 진다.
 */
SW_TEST_CASE( RagdollFixedStepTest, BodiesWaitForTheDataSkeleton )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture                      fixture;
    SkeletalMeshComponent* const pUnit    = fixture._listUnit[0];
    const RagdollComponent*      pRagdoll = fixture._listRagdoll[0];
    pUnit->setSkeleton( nullptr );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds } );
    SW_REQUIRE_FALSE( pUnit->hasDataSkeleton() );
    SW_EXPECT_TRUE( pRagdoll->getRagdoll().isEmpty() );

    pUnit->setSkeleton( Fixture::makeSkeleton( { "pelvis", "spine" } ) );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pRagdoll->getRagdoll()._listBody.size() );
    SW_EXPECT_EQUAL( 0, pRagdoll->getRagdoll()._listBoneIndex[0] );
    SW_EXPECT_EQUAL( 1, pRagdoll->getRagdoll()._listBoneIndex[1] );

    pUnit->setSkeleton( Fixture::makeSkeleton( { "root", "pelvis", "spine" } ) );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pRagdoll->getRagdoll()._listBody.size() );
    SW_EXPECT_EQUAL( 1, pRagdoll->getRagdoll()._listBoneIndex[0] );
    SW_EXPECT_EQUAL( 2, pRagdoll->getRagdoll()._listBoneIndex[1] );
    fixture._manager.endPlay();
}

/** @brief [RagdollFixedStepTest] 데이터 스켈레톤에 물리 에셋의 뼈가 없으면 그대로 오류다 — 기다림이 틀린 짝을 숨기지 않는다 */
SW_TEST_CASE( RagdollFixedStepTest, DataSkeletonWithoutTheBonesIsReported )
{
    using Fixture = RagdollFixedStepTestFixture;
    Fixture fixture;
    SW_EXPECT_LOG( "PhysicsAsset.BoneNotSkeleton" );
    fixture._listUnit[0]->setSkeleton( Fixture::makeSkeleton( { "root" } ) );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ fixture._stepSeconds } );
    SW_EXPECT_TRUE( fixture._listRagdoll[0]->getRagdoll().isEmpty() );
    fixture._manager.endPlay();
}

SW_TEST_FILE_END()
