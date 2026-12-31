// AnimationCrowdVertexAnimationTest — 군중 VAT 는 게임 스레드를 멈추지 않는다: 처음 청한 프레임에는 없고(유닛은 묶음으로 그린다) 워커가 굽고, 결정적 실행은 그 자리에서 끝낸다.
// 같은 스킨 메시로 군중 판정의 입력(스킨 원본)이 메시 지정 순서에 기대지 않는지도 본다. nogpu.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestAnimationCrowdVertexAnimation )

using namespace sw;

namespace
{
    /** @brief 사슬 스켈레톤(본 둘)에 묶인 삼각형 하나와 그 클립입니다. */
    struct AnimationCrowdVertexAnimationFixture
    {
        shared_ptr<const Skeleton>      _skeleton;
        shared_ptr<const AnimationClip> _clip;
        shared_ptr<Mesh>                _mesh;

        AnimationCrowdVertexAnimationFixture()
            : _skeleton{ make_shared<Skeleton>( test::PlayableTestUtil::makeChainSkeleton( 2u ) ) }
            , _clip{}
            , _mesh{ Mesh::create( MeshCPUAccess::Keep ) }
        {
            const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( "raw" );
            SW_REQUIRE_TRUE( pCodec != nullptr );
            shared_ptr<AnimationClip> clip = make_shared<AnimationClip>();
            SW_EXPECT_TRUE( clip->compressFrom( test::PlayableTestUtil::makeChainRawClip( *_skeleton, 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) );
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
            return crowd.getOrCreateVertexAnimationMesh( _mesh, _skeleton, _clip, false, skinningMethod, string_view{} );
        }
    };

    /** @brief 클립 하나를 제 시각으로 도는 유닛의 작업입니다. 준비 훅은 불린 차례를 적는다. */
    class SharedClipTask final
    {
    public:
        shared_ptr<const AnimationClip> _clip;
        vector<uint32>*                 _pListPrepared{ nullptr };
        uint32                          _unitIndex{ 0 };
        float32                         _time{ 0.0f };

        /** @brief 준비 훅이 없는 표입니다. */
        static const AnimationPhaseTaskTable& getPlainTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask = AnimationPhaseTaskTable::make<&SharedClipTask::isAnimationActive, &SharedClipTask::getPoseAccess, &SharedClipTask::runAnimationPhase>()
                                                                      .withSharedPose<&SharedClipTask::describeSharedPose, &SharedClipTask::findSharedPoseClip>();
            return kPhaseTask;
        }
        /** @brief 준비 훅까지 이은 표입니다. */
        static const AnimationPhaseTaskTable& getPreparedTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask = AnimationPhaseTaskTable::make<&SharedClipTask::isAnimationActive, &SharedClipTask::getPoseAccess, &SharedClipTask::runAnimationPhase>()
                                                                      .with<&AnimationPhaseTaskTable::_prepare, &SharedClipTask::prepareAnimationFrame>()
                                                                      .withSharedPose<&SharedClipTask::describeSharedPose, &SharedClipTask::findSharedPoseClip>();
            return kPhaseTask;
        }

        bool                            isAnimationActive() const { return true; }
        AnimationPoseAccess             getPoseAccess() const { return AnimationPoseAccess::Writes; }
        void                            runAnimationPhase( AnimationPhase, SkeletalMeshComponent&, const AnimationFrameContext& ) {}
        void                            prepareAnimationFrame( SkeletalMeshComponent&, const AnimationFrameContext& ) { _pListPrepared->push_back( _unitIndex ); }
        shared_ptr<const AnimationClip> findSharedPoseClip( const AnimationClip* pClip ) const { return pClip == _clip.get() ? _clip : nullptr; }
        bool                            describeSharedPose( AnimationSharedPoseRequest& outRequest ) const
        {
            outRequest._pClip = _clip.get();
            outRequest._time  = _time;
            return true;
        }
    };

    /** @brief 군중 장면을 한 프레임 평가한 결과입니다. */
    struct CrowdFrameResult
    {
        vector<uint32>             _listPrepared; ///< 준비 훅이 불린 차례(유닛 번호)
        vector<AnimationCrowdMode> _listMode;
        vector<uint32>             _listSlotRank; ///< 유닛이 그리는 스킨 칸을 처음 나온 차례로 센 번호(칸 번호 자체는 실행마다 다르다)
        uint32                     _sharedCount{ 0 };

        /** @brief 몸 · 몸을 따르는 부품 · 공유를 끈 유닛을 섞어 한 프레임 평가해 담습니다. 병렬 for 는 @p pWrapper 가 돌립니다. */
        void run( const AnimationCrowdVertexAnimationFixture& fixture, ParallelForWrapFunction pWrapper )
        {
            constexpr uint32               kUnitCount = 60;
            vector<SharedClipTask>         listTask( kUnitCount ); // 매니저보다 오래 산다
            GameObjectManager              manager;
            vector<SkeletalMeshComponent*> listMesh;
            vector<Subscription>           listSubscription;
            for ( uint32 index = 0; index < kUnitCount; ++index )
            {
                SkeletalMeshComponent* pMesh = manager.createGameObject( hashed_string( "CrowdUnit" ) )->addComponent<SkeletalMeshComponent>();
                SW_REQUIRE_NOT_NULL( pMesh );
                pMesh->setSkeleton( fixture._skeleton );
                pMesh->setSkinSourceMesh( fixture._mesh );
                pMesh->setShareCrowdPose( index % 10u != 9u );
                listMesh.push_back( pMesh );
                if ( index % 3u == 2u )
                {
                    pMesh->setLeaderPose( listMesh[index - 1u] ); // 부품은 작업이 없다 — 제 포즈를 쓰면 리더의 묶음에 들지 못한다
                    continue;
                }
                SharedClipTask& task = listTask[index];
                task._clip           = fixture._clip;
                task._pListPrepared  = &_listPrepared;
                task._unitIndex      = index;
                task._time           = 0.25f * static_cast<float32>( index % 4u );
                listSubscription.push_back( pMesh->registerAnimationPhaseTask( index % 2u == 0u ? SharedClipTask::getPreparedTable() : SharedClipTask::getPlainTable(), task ) );
            }
            manager.mergePendingAdds();

            AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
            {
                const ScopedParallelForWrapper wrapper{ pWrapper };
                animation.update( GameSeconds{ 1.0f / 60.0f } );
            }
            vector<uint32> listSlot;
            for ( const SkeletalMeshComponent* pMesh : listMesh )
            {
                _listMode.push_back( pMesh->getCrowdMode() );
                (void)VectorUtil::addUnique( listSlot, pMesh->getSkinSlot() );
                _listSlotRank.push_back( VectorUtil::findIndex<uint32>( listSlot, pMesh->getSkinSlot() ).value_or( kUnitCount ) );
            }
            _sharedCount = animation.getCrowdModeCount( AnimationCrowdMode::Shared );
        }
    };
} // namespace

/** @brief [AnimationCrowdVertexAnimationTest] 결정적 실행은 청한 자리에서 굽고, 같은 조합은 메시 하나를 나누며, 굽지 못한 조합(스킨 없는 메시)은 비어 있다 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, DeterministicRunBakesInPlaceAndShares )
{
    const test::ScopedDeterministicRunPolicy finishNow{ true };
    const AnimationCrowdVertexAnimationFixture fixture;
    AnimationCrowd                         crowd;
    const shared_ptr<Mesh>                 first = fixture.find( crowd );
    SW_REQUIRE_TRUE( first != nullptr );
    SW_EXPECT_TRUE( first->findVertexAnimation() != nullptr );
    SW_EXPECT_FALSE( first->hasSkin() );
    SW_EXPECT_EQUAL( fixture._mesh->getVertexCount(), first->getVertexCount() );
    SW_EXPECT_TRUE( fixture.find( crowd ) == first );

    AnimationCrowdVertexAnimationFixture staticRig;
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
    const test::ScopedDeterministicRunPolicy finishNow{ true };
    const AnimationCrowdVertexAnimationFixture fixture;
    AnimationCrowd                         crowd;
    SW_EXPECT_TRUE( fixture.find( crowd, SkinningMethod::DualQuaternion ) == nullptr );

    AnimationCrowdVertexAnimationFixture badJointRig;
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
    const test::ScopedDeterministicRunPolicy freeRun{ false };
    AnimationCrowd              crowd;
    {
        const AnimationCrowdVertexAnimationFixture fixture;
        SW_EXPECT_TRUE( fixture.find( crowd ) == nullptr );
    }
    crowd.clear(); // 굽는 중인 일을 기다린 뒤 비운다
    {
        const AnimationCrowdVertexAnimationFixture fixture;
        SW_EXPECT_TRUE( fixture.find( crowd ) == nullptr );
    }
    // 소멸자도 기다린다
}

/**
 * @brief [AnimationCrowdVertexAnimationTest] 해석 뒤에 따로 건 스킨 메시도 스킨 원본이 되어 군중 판정에 든다. 메시를 떼면 원본도 놓고, 판정은 공유 깃발을 끄지 않는다
 * @details 외형이 머티리얼을 먼저 걸고 메시 id 를 나중에 걸면, 캐시에 있던 메시는 다시 해석(`resolveRenderAssets`) 없이 바로 붙는다. 그 길에서 원본이 비어 적이 모두 Own 에 머물렀다.
 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, LateAssignedMeshBecomesCrowdSkinSource )
{
    const AnimationCrowdVertexAnimationFixture fixture;
    GameObjectManager                      manager;
    GameObject*                            pObject = manager.createGameObject( hashed_string( "CrowdEnemy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( fixture._skeleton );
    pMesh->setShareCrowdPose( true );
    AnimationCrowd crowd;
    pMesh->updateCrowdMembership( crowd, pMesh->readCrowdShareInput() );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Own ); // 아직 메시가 없다

    pMesh->setMesh( fixture._mesh );
    SW_EXPECT_TRUE( pMesh->findSkinSourceMesh() == fixture._mesh );
    pMesh->updateCrowdMembership( crowd, pMesh->readCrowdShareInput() );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Solo ); // 나눌 포즈 작업이 없어 혼자지만 공유 판정에 들었다

    pMesh->setMesh( nullptr );
    SW_EXPECT_TRUE( pMesh->findSkinSourceMesh() == nullptr );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Own );
    pMesh->updateCrowdMembership( crowd, pMesh->readCrowdShareInput() );
    SW_EXPECT_TRUE( pMesh->shouldShareCrowdPose() );
    pMesh->setMesh( fixture._mesh );
    pMesh->updateCrowdMembership( crowd, pMesh->readCrowdShareInput() );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::Solo ); // 메시가 다시 오면 다시 판정에 든다
}

/**
 * @brief [AnimationCrowdVertexAnimationTest] 시작 · 군중 읽기를 워커에 나눠도 준비 훅의 차례, 유닛마다의 군중 방식과 묶음이 직렬과 같다
 * @details 준비 훅은 훅을 이은 유닛에만 평가 차례대로 불린다. 변이: 가입까지 워커로 옮기면 리더보다 먼저 온 부품이 혼자가 되고, 준비 비트를 빼면 훅이 불리지 않는다.
 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, ParallelCollectAndCrowdReadMatchSerial )
{
    const AnimationCrowdVertexAnimationFixture fixture;
    CrowdFrameResult                           serial;
    CrowdFrameResult                           parallel;
    serial.run( fixture, &ParallelForTestUtil::runSerially );
    parallel.run( fixture, &ParallelForTestUtil::runOnWorkers );
    SW_REQUIRE_EQUAL( size_t{ 60 }, serial._listMode.size() );
    SW_EXPECT_EQUAL( size_t{ 20 }, serial._listPrepared.size() ); // 60 유닛 가운데 짝수 번호이고 부품이 아닌 것
    SW_EXPECT_TRUE( serial._listMode[0] == AnimationCrowdMode::Shared );
    SW_EXPECT_TRUE( serial._listMode[2] == AnimationCrowdMode::Shared ); // 묶음에 든 몸(칸 1)을 따르는 부품
    SW_EXPECT_TRUE( serial._listMode[9] == AnimationCrowdMode::Own );
    SW_EXPECT_TRUE( serial._sharedCount > 0u );
    SW_EXPECT_TRUE( parallel._listPrepared == serial._listPrepared );
    SW_EXPECT_TRUE( parallel._listMode == serial._listMode );
    SW_EXPECT_TRUE( parallel._listSlotRank == serial._listSlotRank );
    SW_EXPECT_EQUAL( serial._sharedCount, parallel._sharedCount );
}

/**
 * @brief [AnimationCrowdVertexAnimationTest] 묶음에 그대로 남는 유닛은 클립 소유권을 받지 않고 같은 묶음 · 같은 칸에 세어진다. 상태가 바뀌면 다시 판정한다
 * @details 변이: 그대로인지를 클립으로만 보면 군중을 끈 유닛이 묶음에 남고, 멤버로 세지 않으면 묶음이 평가되지 않아 군중이 멈춘다.
 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, KeptUnitStaysInItsBucketUntilItsStateChanges )
{
    const AnimationCrowdVertexAnimationFixture fixture;
    const AnimationCrowdVertexAnimationFixture other; // 다른 클립을 낸다
    constexpr GameSeconds                      kFrame{ 1.0f / 60.0f };
    SharedClipTask                             arrTask[2]; // 매니저보다 오래 산다
    GameObjectManager                          manager;
    SkeletalMeshComponent*                     arrMesh[2]{};
    Subscription                               arrRegistration[2];
    for ( uint32 index = 0; index < 2; ++index )
    {
        arrMesh[index] = manager.createGameObject( hashed_string( "CrowdUnit" ) )->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( arrMesh[index] );
        arrMesh[index]->setSkeleton( fixture._skeleton );
        arrMesh[index]->setSkinSourceMesh( fixture._mesh );
        arrMesh[index]->setShareCrowdPose( true );
        arrTask[index]._clip   = fixture._clip;
        arrRegistration[index] = arrMesh[index]->registerAnimationPhaseTask( SharedClipTask::getPlainTable(), arrTask[index] );
    }
    manager.mergePendingAdds();
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    SW_EXPECT_TRUE( arrMesh[0]->readCrowdShareInput()._bKept == SW_FALSE ); // 아직 묶음이 없다
    animation.update( kFrame );
    const uint32 sharedSlot = arrMesh[0]->getSkinSlot();
    SW_REQUIRE_TRUE( arrMesh[0]->getCrowdMode() == AnimationCrowdMode::Shared );
    SW_EXPECT_EQUAL( sharedSlot, arrMesh[1]->getSkinSlot() );

    const AnimationCrowdShareInput kept = arrMesh[0]->readCrowdShareInput();
    SW_EXPECT_TRUE( kept._bKept == SW_TRUE );
    SW_EXPECT_TRUE( kept._clip == nullptr );
    const uint64 revision = arrMesh[0]->getModelSpaceRevision();
    animation.update( kFrame );
    SW_EXPECT_EQUAL( 2u, animation.getCrowdModeCount( AnimationCrowdMode::Shared ) );
    SW_EXPECT_EQUAL( sharedSlot, arrMesh[0]->getSkinSlot() );
    SW_EXPECT_FALSE( arrMesh[0]->isPoseNeededThisFrame() );
    SW_EXPECT_TRUE( arrMesh[0]->getModelSpaceRevision() != revision ); // 멤버로 세었으니 묶음이 포즈를 다시 만들었다

    arrTask[1]._clip = other._clip;
    SW_EXPECT_TRUE( arrMesh[1]->readCrowdShareInput()._clip == other._clip );
    animation.update( kFrame );
    SW_EXPECT_TRUE( arrMesh[1]->getCrowdMode() == AnimationCrowdMode::Shared );
    SW_EXPECT_TRUE( arrMesh[1]->getSkinSlot() != sharedSlot );

    // 워커가 읽은 뒤 군중을 껐다 — 읽은 답을 믿지 않는다.
    const AnimationCrowdShareInput stale = arrMesh[0]->readCrowdShareInput();
    SW_EXPECT_TRUE( stale._bKept == SW_TRUE );
    arrMesh[0]->setShareCrowdPose( false );
    AnimationCrowd unusedCrowd;
    arrMesh[0]->updateCrowdMembership( unusedCrowd, stale );
    SW_EXPECT_TRUE( arrMesh[0]->getCrowdMode() == AnimationCrowdMode::Own );
}

/** @brief [AnimationCrowdVertexAnimationTest] VAT 로 그리는 유닛도 그대로면 다시 묻지 않고, 스켈레톤을 바꾸거나 가까워지면 다시 판정한다 */
SW_TEST_CASE( AnimationCrowdVertexAnimationTest, KeptVertexAnimationEndsWithSkeletonOrDistance )
{
    const test::ScopedDeterministicRunPolicy   finishNow{ true };
    const AnimationCrowdVertexAnimationFixture fixture;
    constexpr GameSeconds                      kFrame{ 1.0f / 60.0f };
    SharedClipTask                             task; // 매니저보다 오래 산다
    GameObjectManager                          manager;
    SkeletalMeshComponent* const               pMesh = manager.createGameObject( hashed_string( "CrowdUnit" ) )->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( fixture._skeleton );
    pMesh->setSkinSourceMesh( fixture._mesh );
    pMesh->setShareCrowdPose( true );
    task._clip                    = fixture._clip;
    const Subscription registration = pMesh->registerAnimationPhaseTask( SharedClipTask::getPlainTable(), task );
    AnimationLODState  farState{};
    farState._bVertexAnimation = SW_TRUE;
    pMesh->applyAnimationLOD( farState );
    manager.mergePendingAdds();
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    animation.update( kFrame );
    SW_REQUIRE_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::VertexAnimation );
    SW_EXPECT_TRUE( pMesh->readCrowdShareInput()._bKept == SW_TRUE );
    animation.update( kFrame );
    SW_EXPECT_TRUE( pMesh->getCrowdMode() == AnimationCrowdMode::VertexAnimation );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() );

    pMesh->applyAnimationLOD( AnimationLODState{} );
    SW_EXPECT_TRUE( pMesh->readCrowdShareInput()._bKept == SW_FALSE );
    pMesh->applyAnimationLOD( farState );
    SW_EXPECT_TRUE( pMesh->readCrowdShareInput()._bKept == SW_TRUE );
    pMesh->setSkeleton( make_shared<Skeleton>( test::PlayableTestUtil::makeChainSkeleton( 2u ) ) );
    SW_EXPECT_TRUE( pMesh->readCrowdShareInput()._bKept == SW_FALSE );
}

SW_TEST_FILE_END()
