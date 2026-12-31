// AnimatorSpawnStateResetTest — 풀 반환(`SkeletalAnimatorComponent::resetToSpawnState`): 게임플레이가 쓴 파라미터(쓰러짐 · 트리거)가 걷혀 갓 스폰한 애니메이터와 같다(nogpu, 시작 전).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Component/PlanarSkinComponentTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAnimatorSpawnStateReset )

using namespace sw;

namespace
{
    /** @struct AnimationParameterSetTestAccess @brief `AnimationParameterSet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationParameterSetTestAccess
    {
        static constexpr const utf8* kLoad = "load";

        static float32 get( const AnimationParameterSet& self, const AnimationFloatParameter& key ) { return test::ReflectedMethod<float32( NameHash, const utf8*, AnimationParameterType )>::call( self, kLoad, key._hash, key._pName, AnimationParameterType::Float ); }
    };
} // namespace

/** @brief [AnimatorSpawnStateResetTest] 쓰러짐(`Dead`) · 맞음 트리거를 쓴 애니메이터를 되돌리면 파라미터 · 상태 · 시각이 갓 스폰한 것과 같다 */
SW_TEST_CASE( AnimatorSpawnStateResetTest, DeadParametersAreCleared )
{
    GameObjectManager          manager;
    SkeletalAnimatorComponent* pFresh    = manager.createGameObject( hashed_string( "Fresh" ) )->addComponent<SkeletalAnimatorComponent>();
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Dead" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pFresh != nullptr && pAnimator != nullptr );
    static constexpr AnimationBoolParameter    kDead{ "Dead" };
    static constexpr AnimationTriggerParameter kHit{ "Hit" };
    static constexpr AnimationFloatParameter   kMove{ "Move" };
    // 그래프 파일이 하는 선언을 바로 준다(시작 전이라 그래프를 읽지 않는다).
    vector<AnimationParameterEntry> listDeclared( 3 );
    listDeclared[0]._name = hashed_string( "Dead" );
    listDeclared[0]._type = AnimationParameterType::Bool;
    listDeclared[1]._name = hashed_string( "Hit" );
    listDeclared[1]._type = AnimationParameterType::Trigger;
    listDeclared[2]._name  = hashed_string( "Move" );
    listDeclared[2]._value = 1.0f;
    SW_REQUIRE_TRUE( pFresh->getParameters().declare( listDeclared ) );
    SW_REQUIRE_TRUE( pAnimator->getParameters().declare( listDeclared ) );
    pAnimator->getParameters().set( kDead, true );
    pAnimator->getParameters().fire( kHit );
    pAnimator->getParameters().set( kMove, 2.0f );

    SW_EXPECT_TRUE( pAnimator->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( pAnimator->getParameters().get( kDead ) );
    SW_EXPECT_FALSE( pAnimator->getParameters().isFired( kHit ) );
    SW_EXPECT_NEAR( AnimationParameterSetTestAccess::get( pFresh->getParameters(), kMove ), AnimationParameterSetTestAccess::get( pAnimator->getParameters(), kMove ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, AnimationParameterSetTestAccess::get( pAnimator->getParameters(), kMove ), 1.0e-6f ); // 선언의 기본값으로 돌아간다
    SW_EXPECT_TRUE( pAnimator->getCurrentStateName() == pFresh->getCurrentStateName() );
    SW_EXPECT_NEAR( pFresh->getStateTime(), pAnimator->getStateTime(), 1.0e-6f );
}

/** @brief [AnimatorSpawnStateResetTest] 코드가 거는 클립(`setClip`)만 쓰는 애니메이터는 클립이 시작 뒤에 걸려도 저장한 시각에서 잇는다(2D 골격의 세이브 복원) */
SW_TEST_CASE( AnimatorSpawnStateResetTest, RuntimeClipPlaybackRestoresWhenTheClipArrives )
{
    const hashed_string        name( "Sway" );
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };
    const shared_ptr<AnimationClip> clip = PlanarSkinComponentTestAccess::makeClip( *skeleton, listKey, Duration::zero() );
    SW_REQUIRE_TRUE( clip != nullptr );

    vector<uint8> bytes;
    {
        GameObjectManager          manager;
        SkeletalAnimatorComponent* pSaved = manager.createGameObject( hashed_string( "Saved" ) )->addComponent<SkeletalAnimatorComponent>();
        SW_REQUIRE_TRUE( pSaved != nullptr );
        pSaved->setClip( name, clip );
        pSaved->setInitialState( "Sway" );
        pSaved->setInitialTime( 0.5f );
        manager.beginPlay();
        SW_REQUIRE_TRUE( StateIO::writeBytes( *pSaved, bytes ) );
        manager.endPlay();
    }

    GameObjectManager          manager;
    SkeletalAnimatorComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pRestored != nullptr );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    manager.beginPlay(); // 클립을 거는 쪽보다 먼저 시작한다
    pRestored->setClip( name, clip );
    SW_EXPECT_TRUE( pRestored->getCurrentStateName() == name );
    SW_EXPECT_NEAR( 0.5f, pRestored->getStateTime(), 1.0e-4f );
    manager.endPlay();
}

/** @brief [AnimatorSpawnStateResetTest] 되살릴 클립을 기다리는 동안 코드가 다른 클립을 재생하면, 뒤늦게 걸린 클립이 저장한 재생을 되살리지 않는다 */
SW_TEST_CASE( AnimatorSpawnStateResetTest, CodePlayWinsOverPendingRestore )
{
    const hashed_string        name( "Sway" );
    const hashed_string        other( "Wave" );
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };
    const shared_ptr<AnimationClip> clip = PlanarSkinComponentTestAccess::makeClip( *skeleton, listKey, Duration::zero() );
    SW_REQUIRE_TRUE( clip != nullptr );

    vector<uint8> bytes;
    {
        GameObjectManager          manager;
        SkeletalAnimatorComponent* pSaved = manager.createGameObject( hashed_string( "Saved" ) )->addComponent<SkeletalAnimatorComponent>();
        SW_REQUIRE_TRUE( pSaved != nullptr );
        pSaved->setClip( name, clip );
        pSaved->setInitialState( "Sway" );
        manager.beginPlay();
        SW_REQUIRE_TRUE( StateIO::writeBytes( *pSaved, bytes ) );
        manager.endPlay();
    }

    GameObjectManager          manager;
    SkeletalAnimatorComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pRestored != nullptr );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    manager.beginPlay();
    pRestored->setClip( other, clip );
    SW_EXPECT_TRUE( pRestored->play( other, LoopMode::Loop ) );
    pRestored->setClip( name, clip );
    SW_EXPECT_TRUE( pRestored->getCurrentStateName() != name );
    manager.endPlay();
}

/** @brief [AnimatorSpawnStateResetTest] 클립을 읽는 중에 풀에 반환하면 지난 삶이 미룬 `play` 는 버리고 시작 상태를 튼다 */
SW_TEST_CASE( AnimatorSpawnStateResetTest, ReturnWhileLoadingDropsDeferredPlayAndStartsInitialState )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };
    const shared_ptr<AnimationClip> clip = PlanarSkinComponentTestAccess::makeClip( *skeleton, listKey, Duration::zero() );
    SW_REQUIRE_TRUE( clip != nullptr );
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( clip->saveToFile( domain.makeDiskFolder( "wait" ).join( "extra.animclip" ) ) );

    GameObjectManager          manager;
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Pooled" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pAnimator != nullptr );
    pAnimator->setClip( hashed_string( "Idle" ), clip );
    pAnimator->setClip( hashed_string( "Wave" ), clip );
    pAnimator->setClip( hashed_string( "Run" ), clip );
    pAnimator->setInitialState( "Idle" );
    manager.beginPlay();
    SW_EXPECT_TRUE( pAnimator->play( hashed_string( "Wave" ), LoopMode::Loop ) );

    // 시작 때의 비동기 요청이 아직 안 끝난 상태를 만든다(스켈레탈 메시 없는 시작은 그 자리에서 읽는다).
    PendingClipLoads& loads = test::ReflectedFieldRead::edit<PendingClipLoads>( *pAnimator, "_clipLoads" );
    const string                           extraPath = test::ScopedScratchDomain::makeID( "wait/extra.animclip" ).str();
    const SharedAssetHandle<AnimationClip> extra     = SharedAssetCache<AnimationClip>::request( extraPath ); // 같은 요청을 함께 쥐어 도착을 기다린다
    loads.request( hashed_string( "Extra" ), extraPath );
    SW_REQUIRE_TRUE( loads.startWaiting() );
    SW_EXPECT_TRUE( pAnimator->play( hashed_string( "Run" ), LoopMode::Loop ) ); // 읽는 중이라 미룬다
    SW_EXPECT_TRUE( pAnimator->resetToSpawnState() == SpawnStateReset::Reset );

    SW_REQUIRE_TRUE( extra.wait() != nullptr );
    SW_REQUIRE_TRUE( test::ReflectedMethod<bool()>::call( *pAnimator, "finishClipLoadsIfComplete" ) );
    SW_EXPECT_TRUE( pAnimator->getCurrentStateName() == hashed_string( "Idle" ) );
    manager.endPlay();
}

/**
 * @brief [AnimatorSpawnStateResetTest] 그래프의 블렌드 스페이스가 표본으로 쓰는 이름에 다른 클립을 걸면(`setClip`) 상태가 새 클립을 튼다
 * @details 결함: 주 상태 기계만 멈추고 블렌드 스페이스 상태는 옛 클립의 포인터를 그대로 쥐었다(옛 클립이 풀리면 끊긴 포인터다). 변이: `rebuildForReplacedClip` 호출을 빼면 뒤 길이가 2 로 남는다.
 */
SW_TEST_CASE( AnimatorSpawnStateResetTest, ReplacedClipRebuildsTheBlendSpaceStates )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listShortKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };
    const vector<PlanarSkinKey> listLongKey = {
        {0.0f,  0.0f},
        {4.0f, 20.0f}
    };
    // 옛 클립은 테스트가 쥐고 있어 결함이 있어도 풀린 메모리를 읽지 않고 길이로 진다.
    const shared_ptr<AnimationClip> shortClip = PlanarSkinComponentTestAccess::makeClip( *skeleton, listShortKey, Duration::zero() );
    const shared_ptr<AnimationClip> longClip  = PlanarSkinComponentTestAccess::makeClip( *skeleton, listLongKey, Duration::zero() );
    SW_REQUIRE_TRUE( shortClip != nullptr && longClip != nullptr );
    const test::ScopedScratchDomain domain;
    static constexpr string_view    kGraph = "<AnimationGraphAsset entry=\"Move\"><parameters><parameter name=\"Speed\" type=\"Float\"/></parameters>"
                                             "<nodes><node id=\"1\" name=\"Move\" loopMode=\"Loop\"><blend_space x=\"Speed\" min_x=\"0\" max_x=\"1\"><samples>"
                                             "<sample clip=\"Walk\" x=\"1\"/></samples></blend_space></node></nodes></AnimationGraphAsset>";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "move.animgraph.xml" ), string{ kGraph } ).has_value() );

    GameObjectManager          manager;
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Swap" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pAnimator != nullptr );
    pAnimator->setClip( hashed_string( "Walk" ), shortClip );
    test::ReflectedFieldRead::edit<AssetRef<AnimationGraphAsset>>( *pAnimator, "_animationGraphPath" ) = test::ScopedScratchDomain::makeID( "move.animgraph.xml" ).str();
    manager.beginPlay();
    const AnimationPlayer& player = pAnimator->getGraphPlayer().getPlayer();
    SW_REQUIRE_NOT_NULL( player.getCurrentPlayable() );
    SW_EXPECT_NEAR( 2.0f, player.getCurrentPlayable()->getPlayLength(), 1.0e-4f );

    pAnimator->setClip( hashed_string( "Walk" ), longClip );
    SW_REQUIRE_TRUE( pAnimator->play( hashed_string( "Move" ) ) );
    SW_REQUIRE_NOT_NULL( player.getCurrentPlayable() );
    SW_EXPECT_NEAR( 4.0f, player.getCurrentPlayable()->getPlayLength(), 1.0e-4f );
    manager.endPlay();
}

SW_TEST_FILE_END()
