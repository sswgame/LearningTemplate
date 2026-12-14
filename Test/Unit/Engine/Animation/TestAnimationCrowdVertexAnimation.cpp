// AnimationCrowdVertexAnimationTest — 군중 VAT 는 게임 스레드를 멈추지 않는다: 처음 청한 프레임에는 없고(유닛은 묶음으로 그린다) 워커가 굽고, 결정적 실행은 그 자리에서 끝낸다.
// 같은 스킨 메시로 군중 판정의 입력(스킨 원본)이 메시 지정 순서에 기대지 않는지도 본다. nogpu.
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"

SW_TEST_FILE_BEGIN( TestAnimationCrowdVertexAnimation )

using namespace sw;

namespace
{
    /** @brief 범위 동안 "에셋 일을 프레임마다 끝낸다" 를 @p bFinish 로 둡니다. */
    class ScopedFinishAssetJobs
    {
    public:
        explicit ScopedFinishAssetJobs( bool bFinish )
            : _previous{ engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() }
        {
            DeterministicRunPolicy policy = _previous;
            policy.setFinishAssetJobsEachFrame( bFinish );
            engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
        }
        ~ScopedFinishAssetJobs() { engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( _previous ); }
        ScopedFinishAssetJobs( const ScopedFinishAssetJobs& )            = delete;
        ScopedFinishAssetJobs& operator=( const ScopedFinishAssetJobs& ) = delete;

    private:
        DeterministicRunPolicy _previous;
    };

    /** @brief 사슬 스켈레톤(본 둘)에 묶인 삼각형 하나와 그 클립입니다. */
    struct AnimationCrowdVertexAnimationRig
    {
        shared_ptr<const Skeleton>      _skeleton;
        shared_ptr<const AnimationClip> _clip;
        shared_ptr<Mesh>                _mesh;

        AnimationCrowdVertexAnimationRig()
            : _skeleton{ make_shared<Skeleton>( test::makeChainSkeleton( 2u ) ) }
            , _clip{}
            , _mesh{ Mesh::create( MeshCPUAccess::Keep ) }
        {
            const IAnimationCodec* pCodec = AnimationCodecRegistry::findCodecByName( "raw" );
            SW_REQUIRE_TRUE( pCodec != nullptr );
            shared_ptr<AnimationClip> clip = make_shared<AnimationClip>();
            SW_EXPECT_TRUE( clip->compressFrom( test::makeChainRawClip( *_skeleton, 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) );
            _clip = std::move( clip );

            vector<MeshVertex> listVertex( 3u );
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                listVertex[index]._arrPosition[0] = static_cast<float32>( index % 2u );
                listVertex[index]._arrPosition[1] = static_cast<float32>( index );
                listVertex[index]._arrNormal[2]   = 1.0f;
            }
            SW_EXPECT_TRUE( _mesh->setGeometryWithTangents( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ) );
            vector<MeshSkinVertex> listSkin( 3u );
            for ( MeshSkinVertex& skin : listSkin )
            {
                skin._arrJoint[0]  = 1;
                skin._arrWeight[0] = 1.0f;
            }
            SW_EXPECT_TRUE( _mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 2u ) ) );
        }

        shared_ptr<Mesh> find( AnimationCrowd& crowd, SkinningMethod skinningMethod = SkinningMethod::Linear ) const
        {
            return crowd.findVertexAnimationMesh( _mesh, _skeleton, _clip, false, skinningMethod, string_view{} );
        }
    };
} // namespace

/** @brief [AnimationCrowdVertexAnimationTest] 결정적 실행은 청한 자리에서 굽고, 같은 조합은 메시 하나를 나누며, 굽지 못한 조합(스킨 없는 메시)은 비어 있다 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, DeterministicRunBakesInPlaceAndShares )
{
    const ScopedFinishAssetJobs            finishNow{ true };
    const AnimationCrowdVertexAnimationRig rig;
    AnimationCrowd                         crowd;
    const shared_ptr<Mesh>                 first = rig.find( crowd );
    SW_REQUIRE_TRUE( first != nullptr );
    SW_EXPECT_TRUE( first->findVertexAnimation() != nullptr );
    SW_EXPECT_FALSE( first->hasSkin() );
    SW_EXPECT_EQUAL( rig._mesh->getVertexCount(), first->getVertexCount() );
    SW_EXPECT_TRUE( rig.find( crowd ) == first );

    AnimationCrowdVertexAnimationRig staticRig;
    SW_EXPECT_TRUE( staticRig._mesh->setSkin( {}, MeshSkinBinding{} ) );
    SW_EXPECT_LOG( "MeshVertexAnimationBaker.VertexAnimationBakeSkipped" );
    SW_EXPECT_LOG( "AnimationCrowd.VertexAnimationUnavailable" );
    SW_EXPECT_TRUE( staticRig.find( crowd ) == nullptr );
    SW_EXPECT_TRUE( staticRig.find( crowd ) == nullptr ); // 다시 굽지 않는다(경고가 한 번이다)
}

/**
 * @brief [AnimationCrowdVertexAnimationTest] 듀얼 쿼터니언 유닛은 VAT 를 받지 않고(선형으로 구운 표라 관절 모양이 바뀐다), 관절 번호가 바인드 밖인 메시는 다른 본에 붙여 굽지 않는다
 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, DualQuaternionAndBadJointsGetNoVertexAnimation )
{
    const ScopedFinishAssetJobs            finishNow{ true };
    const AnimationCrowdVertexAnimationRig rig;
    AnimationCrowd                         crowd;
    SW_EXPECT_TRUE( rig.find( crowd, SkinningMethod::DualQuaternion ) == nullptr );

    AnimationCrowdVertexAnimationRig badJointRig;
    vector<MeshSkinVertex>           listSkin( 3u );
    for ( MeshSkinVertex& skin : listSkin )
    {
        skin._arrJoint[0]  = 5; // 바인드는 본 둘이다
        skin._arrWeight[0] = 1.0f;
    }
    // 메시가 바인드 밖 관절을 거절해 스킨 없는 메시가 되므로 베이커는 건너뛴다.
    SW_EXPECT_LOG( "Mesh.MeshSkinMismatch" );
    SW_EXPECT_FALSE( badJointRig._mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 2u ) ) );
    SW_EXPECT_LOG( "MeshVertexAnimationBaker.VertexAnimationBakeSkipped" );
    SW_EXPECT_LOG( "AnimationCrowd.VertexAnimationUnavailable" );
    SW_EXPECT_TRUE( badJointRig.find( crowd ) == nullptr );
}

/** @brief [AnimationCrowdVertexAnimationTest] 평소 실행은 처음 청할 때 기다리지 않는다 — 굽는 중에 원본이 사라지거나 군중을 비워도 안전하다 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, FreeRunNeverBakesOnTheCaller )
{
    const ScopedFinishAssetJobs freeRun{ false };
    AnimationCrowd              crowd;
    {
        const AnimationCrowdVertexAnimationRig rig;
        SW_EXPECT_TRUE( rig.find( crowd ) == nullptr );
    }
    crowd.clear(); // 굽는 중인 일을 기다린 뒤 비운다
    {
        const AnimationCrowdVertexAnimationRig rig;
        SW_EXPECT_TRUE( rig.find( crowd ) == nullptr );
    }
    // 소멸자도 기다린다
}

/**
 * @brief [AnimationCrowdVertexAnimationTest] 해석 뒤에 따로 건 스킨 메시도 스킨 원본이 되어 군중 판정에 든다. 메시를 떼면 원본도 놓고, 판정은 공유 깃발을 끄지 않는다
 * @details 외형이 머티리얼을 먼저 걸고 메시 id 를 나중에 걸면, 캐시에 있던 메시는 다시 해석(`resolveRenderAssets`) 없이 바로 붙는다. 그 길에서 원본이 비어 적이 모두 Own 에 머물렀다.
 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, LateAssignedMeshBecomesCrowdSkinSource )
{
    const AnimationCrowdVertexAnimationRig rig;
    GameObjectManager                      manager;
    GameObject*                            pObject = manager.createGameObject( hashed_string( "CrowdEnemy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( rig._skeleton );
    pMesh->setShareCrowdPose( true );
    AnimationCrowd crowd;
    pMesh->updateCrowdMembership( crowd );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Own ); // 아직 메시가 없다

    pMesh->setMesh( rig._mesh );
    SW_EXPECT_TRUE( pMesh->getSkinSourceMesh() == rig._mesh );
    pMesh->updateCrowdMembership( crowd );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Solo ); // 나눌 포즈 작업이 없어 혼자지만 공유 판정에 들었다

    pMesh->setMesh( nullptr );
    SW_EXPECT_TRUE( pMesh->getSkinSourceMesh() == nullptr );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Own );
    pMesh->updateCrowdMembership( crowd );
    SW_EXPECT_TRUE( pMesh->shouldShareCrowdPose() );
    pMesh->setMesh( rig._mesh );
    pMesh->updateCrowdMembership( crowd );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Solo ); // 메시가 다시 오면 다시 판정에 든다
}

SW_TEST_FILE_END()
