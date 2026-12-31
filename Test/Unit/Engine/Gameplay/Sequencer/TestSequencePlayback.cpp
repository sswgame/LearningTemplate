// 시퀀스 재생(오브젝트 있음, nogpu) — 바인딩으로 대상 찾기, 묶이지 않은 바인딩이면 틀지 않음, 끝내기 계약(되돌림 · 유지), 기록, 구간 처리기,
// 정수 틱 재생(속도 · 역방향 · 반복 · 왕복 · 범위 · 건너뛰기)과 발화 규칙(문턱을 지날 때마다 한 번).
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayback.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Gameplay/Sequencer/TweenComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Engine/Gameplay/Sequencer/ScopedSequenceHistory.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSequencePlayback )

using namespace sw;

namespace
{
    /** @struct TweenComponentTestAccess @brief `TweenComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TweenComponentTestAccess
    {
        static constexpr const utf8* kPlay = "play";

        static void play( TweenComponent& self, const TweenDesc& desc ) { test::ReflectedMethod<void( const TweenDesc& )>::call( self, kPlay, desc ); }
    };

    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kRemoteDrivenField = "_bRemoteDriven";
    constexpr const utf8* kPlayerField       = "_player";

    struct SequencePlaybackTestUtil
    {
        /** @brief 컴포넌트의 재생이 지금 거꾸로 진행하는지입니다. */
        static bool isReversed( const SequencePlayerComponent& component ) { return test::ReflectedFieldRead::readReference<SequencePlayer>( component, kPlayerField ).isReversed(); }

        /** @brief 바인딩 Hero(1) 의 위치 X 를 0 프레임 5, 10 프레임 5 로 키 찍고, 같은 Hero 를 0..10 동안 켜는 클립이 있는 10 프레임 시퀀스입니다. */
        static SequenceAsset makeMoveSequence( SequenceFinishPolicy policy )
        {
            SequenceAsset asset;
            asset._frameMin          = 0;
            asset._frameMax          = 10;
            asset._whenFinished      = policy;
            const uint32      heroID = asset.addBinding( "Hero" );
            SequenceTrackItem clip{};
            clip._type    = SequenceItemType::Clip;
            clip._binding = heroID;
            clip._start   = 0;
            clip._end     = 10;
            asset._listItem.push_back( clip );
            SequenceKeyTrack track{};
            track._type    = SequenceTrackType::Transform;
            track._binding = heroID;
            track.fitChannelsToType();
            (void)track.setChannelKey( 0, 0.0f, 5.0f );
            (void)track.setChannelKey( 0, 10.0f, 5.0f );
            asset._listTrack.push_back( track );
            return asset;
        }

        /** @brief 꺼진 Hero(위치 X 1) 와 플레이어를 단 Director 입니다. */
        static SequencePlayerComponent* makeScene( GameObjectManager& manager, GameObject*& pOutHero )
        {
            pOutHero               = manager.createGameObject( hashed_string( "Hero" ) );
            SceneComponent* pScene = pOutHero->addComponent<SceneComponent>();
            pScene->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
            pOutHero->setActive( false );
            GameObject* pDirector = manager.createGameObject( hashed_string( "Director" ) );
            return pDirector->addComponent<SequencePlayerComponent>();
        }

        /** @brief 플레이어를 한 틱 돌리고 그 틱 뒤 큐(묶인 오브젝트에 적용 · 완료 기록)를 비웁니다 — 엔진 프레임이 하는 순서다. */
        static void update( GameObjectManager& manager, SequencePlayerComponent& player, float32 deltaSeconds )
        {
            {
                TickContext context{ player.getOwner(), GameSeconds{ deltaSeconds } };
                player.onTick( context );
            }
            manager.update( GameSeconds{ 0.0f } ); // 틱 뒤 큐를 비운다(시간은 흐르지 않는다)
        }

        static float32 readX( const GameObject& object )
        {
            return object.getPrimarySceneComponent()->getLocalPosition()._x;
        }
    };

    struct SequenceStepTestUtil
    {
        /** @brief 0 · 5 · 10 프레임에 이벤트가 있는 0..10 시퀀스입니다(fps 10 이면 1 초). */
        static SequenceAsset makeEventSequence()
        {
            SequenceAsset asset;
            asset._frameMin = 0;
            asset._frameMax = 10;
            for ( const int32 frame : { 0, 5, 10 } )
            {
                SequenceTrackItem item{};
                item._type  = SequenceItemType::Event;
                item._name  = frame == 0 ? "E0" : ( frame == 5 ? "E5" : "E10" );
                item._start = frame;
                item._end   = frame;
                asset._listItem.push_back( item );
            }
            return asset;
        }

        /** @brief 갱신 하나가 지난 이벤트의 시작 프레임들입니다(관리자 없이 — 문턱 판정만 본다). */
        static vector<int32> collectFired( const SequenceAsset& asset, const SequencePlaybackStep& step )
        {
            const vector<SequenceBindingSlot>    listNoSlot;
            SequencePlayback                     playback;
            const SequencePlayback::AppliedItems applied = playback.apply( SequencePlayback::Context{ nullptr, asset, listNoSlot, 30.0f, 1.0f }, step, nullptr );
            vector<int32>                        listFrame;
            for ( const SequenceTrackItem* pItem : applied._listCrossedEvent )
            {
                listFrame.push_back( pItem->_start );
            }
            return listFrame;
        }

        /** @brief 이벤트도 스폰도 없이 @p frame 의 상태만 적용하고(에디터 미리보기와 같은 길) 이번에 들어간 구간 수를 돌려줍니다. */
        static size_t applyFrame( SequencePlayback& playback, const SequencePlayback::Context& context, int32 frame )
        {
            return playback.apply( context, SequencePlaybackStep::makeEmpty( frame ), nullptr )._listEnteredSpan.size();
        }

        static void append( vector<int32>& inoutList, const vector<int32>& listMore ) { inoutList.insert( inoutList.end(), listMore.begin(), listMore.end() ); }
    };
} // namespace

/** @brief [SequencePlaybackTest] 바인딩으로 묶은 대상을 몰고, 멈추면 `RestoreState` 가 재생 전의 위치 · 활성으로 되돌린다 */
SW_TEST_CASE( SequencePlaybackTest, StopRestoresTheStateBeforePlay )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );

    pPlayer->play();
    SW_REQUIRE_TRUE( pPlayer->isPlaying() );
    Util::update( manager, *pPlayer, 0.1f );
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_TRUE( pHero->isActiveSelf() );

    pPlayer->stop();
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_FALSE( pHero->isActiveSelf() );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Started ) );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Stopped ) );
}

/** @brief [SequencePlaybackTest] `KeepState` 는 끝 프레임의 상태를 남긴다 — 정상 완료도 같은 끝내기를 지나고 기록에 Finished 가 남는다 */
SW_TEST_CASE( SequencePlaybackTest, KeepStateLeavesTheLastFrame )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::KeepState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );

    pPlayer->play();
    for ( int32 tickIndex = 0; tickIndex < 20 && pPlayer->isPlaying(); ++tickIndex )
    {
        Util::update( manager, *pPlayer, 0.05f );
    }
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_TRUE( pHero->isActiveSelf() );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Finished ) );
}

/** @brief [SequencePlaybackTest] 정상 완료에서도 `RestoreState` 가 되돌린다 — 다시 틀면 먼저 끝내고 새 시작 상태를 잰다 */
SW_TEST_CASE( SequencePlaybackTest, FinishAndReplayRestore )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );

    pPlayer->play();
    Util::update( manager, *pPlayer, 0.1f );
    pPlayer->play(); // 다시 틀기 — 앞 재생을 끝내고(되돌림) 다시 시작한다
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Stopped ) );
    for ( int32 tickIndex = 0; tickIndex < 20 && pPlayer->isPlaying(); ++tickIndex )
    {
        Util::update( manager, *pPlayer, 0.05f );
    }
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_FALSE( pHero->isActiveSelf() );
}

/** @brief [SequencePlaybackTest] 시간만 재는 재생(`copyTimelineFrom`)은 같은 시퀀스의 적용하는 재생과 함께 돌아도 묶인 오브젝트를 건드리지 않고, 끝 · 멈춤이 그 재생의 상태를 풀지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, TimelineOnlyPlayTouchesNothing )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );
    SequencePlayerComponent* pTimer = manager.createGameObject( hashed_string( "Timer" ) )->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pTimer );
    pTimer->copyTimelineFrom( *pPlayer );
    SW_EXPECT_TRUE( pTimer->getBindings().empty() );

    pTimer->play(); // 바인딩이 없어도 돈다 — 적용하지 않는다
    Util::update( manager, *pTimer, 0.1f );
    SW_REQUIRE_TRUE( pTimer->isPlaying() );
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_FALSE( pHero->isActiveSelf() );

    pPlayer->play();
    Util::update( manager, *pPlayer, 0.1f );
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_TRUE( pTimer->skipToEnd() );
    SW_EXPECT_FALSE( pTimer->isPlaying() );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pTimer, SequenceHistoryType::Finished ) );
    SW_EXPECT_TRUE( pPlayer->isPlaying() ); // 적용하는 재생은 그대로다
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_TRUE( pHero->isActiveSelf() );
    pPlayer->stop();
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
}

/** @brief [SequencePlaybackTest] 재생에 필요한 바인딩이 묶이지 않았으면 오류를 남기고 틀지 않는다 — 이름이 같은 오브젝트가 있어도 찾지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, UnboundBindingDoesNotPlay )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    SW_EXPECT_LOG( "SequencePlayer.BindingUnbound" );
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );

    pPlayer->play();
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::UnboundBinding ) );
    SW_EXPECT_TRUE( pPlayer->findBoundObject( 1 ) == nullptr );

    pPlayer->setBinding( 1, pHero->getHandle() );
    SW_EXPECT_TRUE( pPlayer->findBoundObject( 1 ) == pHero );
    pPlayer->setBinding( 1, GameObjectHandle{} ); // 무효 핸들은 칸을 지운다
    SW_EXPECT_TRUE( pPlayer->getBindings().empty() );
}

/**
 * @brief [SequencePlaybackTest] 바인딩 id 0(`kSequenceNoBinding`)에는 묶지 않는다 — 오류를 남기고 표가 그대로다
 * @details 에디터의 "선택으로 바인딩 더하기" 는 이름이 비면 0 을 돌려받는데, 그 0 으로 묶으면 어느 바인딩도 찾지 않는 칸이 씬에 남았다.
 */
SW_TEST_CASE( SequencePlaybackTest, NoBindingIDIsNotBound )
{
    using Util = SequencePlaybackTestUtil;
    SW_EXPECT_LOG( "SequencePlayer.BindingIDNone" );
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );

    pPlayer->setBinding( kSequenceNoBinding, pHero->getHandle() );
    SW_EXPECT_TRUE( pPlayer->getBindings().empty() );
    SW_EXPECT_TRUE( pPlayer->findBoundObject( kSequenceNoBinding ) == nullptr );
}

/** @brief [SequencePlaybackTest] 같은 시퀀스를 다른 오브젝트에 묶어 다시 쓴다 — 바인딩은 플레이어(씬)의 것이다 */
SW_TEST_CASE( SequencePlaybackTest, SameSequenceDrivesAnotherBinding )
{
    using Util = SequencePlaybackTestUtil;
    GameObjectManager manager;
    GameObject*       pHero = nullptr;
    (void)Util::makeScene( manager, pHero );
    GameObject* pDouble = manager.createGameObject( hashed_string( "Double" ) );
    (void)pDouble->addComponent<SceneComponent>();
    GameObject*              pOtherDirector = manager.createGameObject( hashed_string( "OtherDirector" ) );
    SequencePlayerComponent* pOther         = pOtherDirector->addComponent<SequencePlayerComponent>();
    pOther->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::KeepState ) );
    pOther->setBinding( 1, pDouble->getHandle() );

    pOther->play();
    Util::update( manager, *pOther, 0.1f );
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pDouble ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
}

/** @brief [SequencePlaybackTest] 렌즈 트랙은 키가 있는 채널만 카메라에 쓰고, 되돌리면 재생 전 렌즈로 돌아간다 */
SW_TEST_CASE( SequencePlaybackTest, LensTrackKeysTheCameraAndRestores )
{
    GameObjectManager manager;
    GameObject*       pCut    = manager.createGameObject( hashed_string( "Cut" ) );
    CameraComponent*  pCamera = pCut->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );
    pCamera->setFieldOfViewY( 1.0f );
    GameObject*              pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SequencePlayerComponent* pPlayer   = pDirector->addComponent<SequencePlayerComponent>();

    SequenceAsset asset;
    asset._frameMax     = 10;
    asset._whenFinished = SequenceFinishPolicy::RestoreState;
    SequenceKeyTrack lens{};
    lens._type    = SequenceTrackType::CameraLens;
    lens._binding = asset.addBinding( "Cut" );
    lens.fitChannelsToType();
    (void)lens.setChannelKey( 0, 0.0f, 0.5f ); // 화각
    (void)lens.setChannelKey( 2, 0.0f, 2.8f ); // 조리개
    asset._listTrack.push_back( lens );
    pPlayer->setSequence( asset );
    pPlayer->setBinding( lens._binding, pCut->getHandle() );

    pPlayer->play();
    SW_EXPECT_NEAR( 0.5f, pCamera->getFieldOfViewY(), 1e-4f );
    SW_EXPECT_NEAR( 2.8f, pCamera->getDepthOfField()._aperture, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, pCamera->getDepthOfField()._focusDistance, 1e-4f ); // 키 없는 초점은 그대로다
    pPlayer->stop();
    SW_EXPECT_NEAR( 1.0f, pCamera->getFieldOfViewY(), 1e-4f );
    SW_EXPECT_NEAR( 0.0f, pCamera->getDepthOfField()._aperture, 1e-4f );
}

/** @brief [SequencePlaybackTest] 구간 처리기: 애니메이터가 없는 대상의 애니메이션 항목은 들어갈 때 오류이고, 나갔다가 다시 들어갈 수 있으며, 거두면 쥔 것이 없다 */
SW_TEST_CASE( SequencePlaybackTest, AnimationSpanNeedsAnAnimator )
{
    SW_EXPECT_LOG( "SequenceSpan.AnimationNoAnimator" );
    GameObjectManager manager;
    GameObject*       pHero = manager.createGameObject( hashed_string( "Hero" ) );
    SequenceAsset     asset;
    asset._frameMax     = 10;
    asset._whenFinished = SequenceFinishPolicy::RestoreState;
    SequenceTrackItem animation{};
    animation._type    = SequenceItemType::Animation;
    animation._binding = asset.addBinding( "Hero" );
    animation._clip    = "none";
    animation._start   = 2;
    animation._end     = 6;
    asset._listItem.push_back( animation );

    vector<SequenceBindingSlot> listSlot( 1 );
    listSlot[0]._binding = animation._binding;
    listSlot[0]._object  = pHero->getHandle();
    const SequencePlayback::Context context{ &manager, asset, listSlot, 30.0f, 1.0f };
    SequencePlayback                playback;
    SW_EXPECT_EQUAL( size_t{ 0 }, SequenceStepTestUtil::applyFrame( playback, context, 1 ) ); // 아직 들어가지 않았다
    SW_EXPECT_FALSE( playback.isHolding() );
    SW_EXPECT_EQUAL( size_t{ 1 }, SequenceStepTestUtil::applyFrame( playback, context, 3 ) );
    SW_EXPECT_TRUE( playback.isHolding() );
    SW_EXPECT_EQUAL( size_t{ 0 }, SequenceStepTestUtil::applyFrame( playback, context, 4 ) ); // 머문다
    SW_EXPECT_EQUAL( size_t{ 0 }, SequenceStepTestUtil::applyFrame( playback, context, 8 ) ); // 나갔다
    SW_EXPECT_EQUAL( size_t{ 1 }, SequenceStepTestUtil::applyFrame( playback, context, 3 ) );
    playback.release( context );
    SW_EXPECT_FALSE( playback.isHolding() );
}

/** @brief [SequencePlaybackTest] 결함: 애니메이터의 시퀀서 자리가 하나라 먼저 끝난 구간 · 시퀀스가 뒤 것의 덮어쓰기를 지웠다 — 자리마다 주인이 있고 놓으면 제 것만 사라진다 */
SW_TEST_CASE( SequencePlaybackTest, AnimatorOverrideIsOwnedBySpan )
{
    const AnimationClip                 source{};
    GameObjectManager                   manager;
    SkeletalAnimatorComponent*          pAnimator = manager.createGameObject( hashed_string( "Hero" ) )->addComponent<SkeletalAnimatorComponent>();
    const SharedAssetRef<AnimationClip> clip      = SharedAssetRefTestAccess::borrow( &source );
    SW_REQUIRE_FALSE( pAnimator->isAnimationActive() );
    uint64       firstID  = 0;
    uint64       secondID = 0;
    Subscription first    = pAnimator->openSequencerOverride( firstID );
    Subscription second   = pAnimator->openSequencerOverride( secondID );
    SW_REQUIRE_TRUE( firstID != secondID );
    pAnimator->setSequencerOverride( firstID, clip, 0.0f, 1.0f );
    pAnimator->setSequencerOverride( secondID, clip, 0.0f, 1.0f );
    first.reset(); // 앞 구간이 끝났다
    SW_EXPECT_TRUE( pAnimator->isAnimationActive() );
    pAnimator->setSequencerOverride( firstID, clip, 0.0f, 1.0f ); // 놓은 자리는 되살아나지 않는다
    second.reset();
    SW_EXPECT_FALSE( pAnimator->isAnimationActive() );
}

/** @brief [SequencePlaybackTest] 결함: 겹친 덮어쓰기를 차례로 덮어 크로스페이드 가운데에서 아래 포즈가 25% 비쳤다 — 가중치 비율로 서로 섞고 합(1 까지)만큼만 아래를 덮는다 */
SW_TEST_CASE( SequencePlaybackTest, OverlappingAnimatorOverridesBlendByWeightRatio )
{
    const shared_ptr<Skeleton>   skeleton = make_shared<Skeleton>( test::PlayableTestUtil::makeChainSkeleton( 2u ) );
    const IAnimationCodec* const pCodec   = IAnimationCodec::getEntries().findByName( "raw" );
    SW_REQUIRE_NOT_NULL( pCodec );
    AnimationClip arrClip[2]{};
    const float32 arrBoneX[2] = { 2.0f, 4.0f }; // 기준 포즈의 본 1 은 X 0 이다
    for ( uint32 clipIndex = 0; clipIndex < 2; ++clipIndex )
    {
        AnimationRawClip raw = test::PlayableTestUtil::makeChainRawClip( *skeleton, 2u, 30.0f, 0.0f );
        for ( uint32 sampleIndex = 0; sampleIndex < 2; ++sampleIndex )
        {
            raw._listSample[sampleIndex * 2 + 1]._translation._x = arrBoneX[clipIndex];
        }
        SW_REQUIRE_TRUE( arrClip[clipIndex].compressFrom( raw, *pCodec, AnimationCodecSettings{}, nullptr ) );
    }

    GameObjectManager manager;
    GameObject*       pHero = manager.createGameObject( hashed_string( "Hero" ) );
    SW_REQUIRE_NOT_NULL( pHero );
    SkeletalMeshComponent*     pMesh     = pHero->addComponent<SkeletalMeshComponent>();
    SkeletalAnimatorComponent* pAnimator = pHero->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pMesh != nullptr && pAnimator != nullptr );
    pMesh->setSkeleton( skeleton );
    pAnimator->onBeginPlay();

    uint64       firstID  = 0;
    uint64       secondID = 0;
    Subscription first    = pAnimator->openSequencerOverride( firstID );
    Subscription second   = pAnimator->openSequencerOverride( secondID );
    uint64       frame    = 0;
    const auto   evaluate = [&]( float32 weight ) -> float32
    {
        pAnimator->setSequencerOverride( firstID, SharedAssetRefTestAccess::borrow( &arrClip[0] ), 0.0f, weight );
        pAnimator->setSequencerOverride( secondID, SharedAssetRefTestAccess::borrow( &arrClip[1] ), 0.0f, weight );
        ++frame;
        SW_EXPECT_TRUE( pMesh->beginAnimationFrame( 0.016f, frame, frame ) );
        for ( const AnimationPhase animationPhase : EnumRange<AnimationPhase>{} )
        {
            pMesh->runAnimationPhase( animationPhase );
        }
        pMesh->finishAnimationFrame();
        return pMesh->getLocalPose().getBoneTransform( 1 )._translation._x;
    };

    SW_EXPECT_NEAR( 3.0f, evaluate( 0.5f ), 1e-4f );  // 둘의 가운데 — 기준 포즈 0%
    SW_EXPECT_NEAR( 1.5f, evaluate( 0.25f ), 1e-4f ); // 합 0.5 — 기준 포즈 50%
    SW_EXPECT_NEAR( 3.0f, evaluate( 1.0f ), 1e-4f );  // 합이 1 을 넘으면 1 에서 자른다
}

// 일시정지한 갱신은 빈 구간이다 — 예전에는 플레이어의 "이전 프레임" 이 그대로 남아 직전에 지난 이벤트 · 카메라 신호가 매 틱 다시 났다(P0-12).
// 구간을 값으로 돌려받으므로 멈춘 틱은 구조상 아무것도 지나지 않는다(이벤트 판정은 `previousFrame < start <= frame`).
SW_TEST_CASE( SequencePlaybackTest, PausedPlayerStepsOverNothing )
{
    SequenceAsset asset;
    asset._frameMin = 0;
    asset._frameMax = 30;
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play();
    const SequencePlaybackStep moved = player.update( 0.55f );
    SW_REQUIRE_TRUE( moved._previousFrame < moved._frame );

    player.pause();
    for ( int32 tick = 0; tick < 3; ++tick )
    {
        const SequencePlaybackStep paused = player.update( 0.1f );
        SW_EXPECT_EQUAL( paused._previousFrame, paused._frame );
        SW_EXPECT_EQUAL( moved._frame, paused._frame );
    }
    player.resume();
    const SequencePlaybackStep resumed = player.update( 0.1f );
    SW_EXPECT_EQUAL( moved._frame, resumed._previousFrame ); // 이어서 지난 구간만 본다(멈춘 동안의 구간을 다시 보지 않는다)
    SW_EXPECT_TRUE( resumed._frame > resumed._previousFrame );
}

/** @brief [SequencePlaybackTest] 정방향: 처음 프레임(시작 갱신)부터 끝 프레임까지 이벤트마다 한 번, 끝에서 멈춘다 */
SW_TEST_CASE( SequencePlaybackTest, ForwardFiresEveryEventOnce )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play();
    vector<int32> listFired = Util::collectFired( asset, player.getStartStep() );
    for ( int32 tick = 0; tick < 100 && player.isPlaying(); ++tick )
    {
        Util::append( listFired, Util::collectFired( asset, player.update( 0.05f ) ) );
    }
    SW_EXPECT_FALSE( player.isPlaying() );
    SW_EXPECT_EQUAL( 10, player.getCurrentFrame() );
    SW_REQUIRE_EQUAL( size_t( 3 ), listFired.size() );
    SW_EXPECT_EQUAL( 0, listFired[0] );
    SW_EXPECT_EQUAL( 5, listFired[1] );
    SW_EXPECT_EQUAL( 10, listFired[2] );
}

/** @brief [SequencePlaybackTest] 역재생: 끝에서 시작해 10 · 5 · 0 차례로 한 번씩 쏘고 처음 프레임에서 멈춘다(역방향 문턱 `to <= 시작 < from`) */
SW_TEST_CASE( SequencePlaybackTest, ReverseFiresEveryEventOnceFromTheEnd )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play( PlayDirection::Reverse );
    SW_EXPECT_TRUE( player.isReversed() );
    SW_EXPECT_EQUAL( 10, player.getCurrentFrame() );
    vector<int32> listFired = Util::collectFired( asset, player.getStartStep() );
    for ( int32 tick = 0; tick < 100 && player.isPlaying(); ++tick )
    {
        Util::append( listFired, Util::collectFired( asset, player.update( 0.05f ) ) );
    }
    SW_EXPECT_EQUAL( 0, player.getCurrentFrame() );
    SW_REQUIRE_EQUAL( size_t( 3 ), listFired.size() );
    SW_EXPECT_EQUAL( 10, listFired[0] );
    SW_EXPECT_EQUAL( 5, listFired[1] );
    SW_EXPECT_EQUAL( 0, listFired[2] );
}

/** @brief [SequencePlaybackTest] 큰 dt 하나가 여러 문턱을 지나면 그 사이 이벤트를 모두 한 번씩 쏜다 */
SW_TEST_CASE( SequencePlaybackTest, LargeStepFiresEveryCrossedEventOnce )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play();
    (void)Util::collectFired( asset, player.getStartStep() );
    const vector<int32> listFired = Util::collectFired( asset, player.update( 5.0f ) ); // 5 · 10 을 한 번에 지나 끝난다
    SW_REQUIRE_EQUAL( size_t( 2 ), listFired.size() );
    SW_EXPECT_EQUAL( 5, listFired[0] );
    SW_EXPECT_EQUAL( 10, listFired[1] );
    SW_EXPECT_FALSE( player.isPlaying() );
}

/** @brief [SequencePlaybackTest] 반복: 끝을 넘는 갱신은 끝 구간(10) 다음 되감은 처음 구간(0)을 쏜다 — 경계의 두 이벤트가 한 번씩 */
SW_TEST_CASE( SequencePlaybackTest, LoopWrapFiresTheBoundaryEventsOnce )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.setLoopMode( LoopMode::Loop );
    player.play();
    (void)Util::collectFired( asset, player.getStartStep() );
    const vector<int32> listFirst = Util::collectFired( asset, player.update( 0.55f ) ); // 0 → 5.5
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_EQUAL( 5, listFirst[0] );
    const SequencePlaybackStep wrap     = player.update( 0.55f ); // 5.5 → 11 → 되감아 1
    const vector<int32>        listWrap = Util::collectFired( asset, wrap );
    SW_EXPECT_EQUAL( 2u, wrap._segmentCount );
    SW_REQUIRE_EQUAL( size_t( 2 ), listWrap.size() );
    SW_EXPECT_EQUAL( 10, listWrap[0] );
    SW_EXPECT_EQUAL( 0, listWrap[1] );
    SW_EXPECT_EQUAL( 1, player.getCurrentFrame() );
    SW_EXPECT_TRUE( player.isPlaying() );
    SW_EXPECT_TRUE( Util::collectFired( asset, player.update( 0.2f ) ).empty() ); // 1 → 3
}

/** @brief [SequencePlaybackTest] 왕복: 끝에서 꺾여 돌아오며 꺾인 끝 프레임은 한 번만 쏘고, 돌아오는 길에 5 · 0 을 쏜 뒤 다시 정방향이다 */
SW_TEST_CASE( SequencePlaybackTest, PingPongTurnsOnceAtEachEnd )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.setLoopMode( LoopMode::PingPong );
    player.play();
    (void)Util::collectFired( asset, player.getStartStep() );
    (void)Util::collectFired( asset, player.update( 0.55f ) );                          // 0 → 5.5 (5)
    const vector<int32> listTurn = Util::collectFired( asset, player.update( 0.55f ) ); // 5.5 → 11 → 꺾여 9
    SW_REQUIRE_EQUAL( size_t( 1 ), listTurn.size() );
    SW_EXPECT_EQUAL( 10, listTurn[0] );
    SW_EXPECT_TRUE( player.isReversed() );
    SW_EXPECT_EQUAL( 9, player.getCurrentFrame() );
    const vector<int32> listBack = Util::collectFired( asset, player.update( 0.5f ) ); // 9 → 4
    SW_REQUIRE_EQUAL( size_t( 1 ), listBack.size() );
    SW_EXPECT_EQUAL( 5, listBack[0] );
    const vector<int32> listStart = Util::collectFired( asset, player.update( 0.5f ) ); // 4 → -1 → 꺾여 1
    SW_REQUIRE_EQUAL( size_t( 1 ), listStart.size() );
    SW_EXPECT_EQUAL( 0, listStart[0] );
    SW_EXPECT_FALSE( player.isReversed() );
    SW_EXPECT_EQUAL( 1, player.getCurrentFrame() );
    SW_EXPECT_NEAR( 1.0f, player.getPlayRate(), 1e-6f ); // 속도 값은 그대로 — 방향 표지만 뒤집혔다
}

/** @brief [SequencePlaybackTest] 속도: 30 프레임(fps 30)을 60 Hz 갱신으로 2 배속은 30 번, 0.5 배속은 120 번에 끝낸다(정수 틱이라 정확하다) */
SW_TEST_CASE( SequencePlaybackTest, PlayRateScalesTheUpdatesToTheEnd )
{
    SequenceAsset asset;
    asset._frameMin = 0;
    asset._frameMax = 30;
    for ( const float32 rate : { 2.0f, 0.5f } )
    {
        SequencePlayer player;
        player.setAsset( asset );
        SW_REQUIRE_TRUE( player.setFramesPerSecond( 30.0f ) );
        SW_REQUIRE_TRUE( player.setPlayRate( rate ) );
        player.play();
        int32 updateCount = 0;
        while ( player.isPlaying() && updateCount < 1000 )
        {
            (void)player.update( 1.0f / 60.0f );
            ++updateCount;
        }
        SW_EXPECT_EQUAL( rate > 1.0f ? 30 : 120, updateCount );
        SW_EXPECT_EQUAL( 30, player.getCurrentFrame() );
    }
}

/** @brief [SequencePlaybackTest] 속도 0 · 음수 · 무한대는 오류를 남기고 거절한다(방향은 `PlayDirection` 이 든다). 앞 속도가 남는다 */
SW_TEST_CASE( SequencePlaybackTest, ZeroPlayRateIsRejected )
{
    SW_EXPECT_LOG( "SequencePlayer.PlayRateInvalid" );
    SequencePlayer player;
    SW_EXPECT_FALSE( player.setPlayRate( 0.0f ) );
    SW_EXPECT_FALSE( player.setPlayRate( -1.0f ) );
    SW_EXPECT_FALSE( player.setPlayRate( std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_NEAR( 1.0f, player.getPlayRate(), 1e-6f );
}

/** @brief [SequencePlaybackTest] 재생 범위: 3..7 만 돌아 그 안의 이벤트(5)만 쏘고 7 에서 끝난다. 거꾸로 된 범위 · 시퀀스 밖 범위는 거절한다 */
SW_TEST_CASE( SequencePlaybackTest, PlaybackRangeLimitsThePlayback )
{
    SW_EXPECT_LOG( "SequencePlayer.PlaybackRangeInvalid" );
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    SW_REQUIRE_TRUE( player.setPlaybackRange( 3, 7 ) );
    SW_EXPECT_FALSE( player.setPlaybackRange( 7, 3 ) );
    SW_EXPECT_FALSE( player.setPlaybackRange( 0, 11 ) );
    player.play();
    SW_EXPECT_EQUAL( 3, player.getCurrentFrame() );
    vector<int32> listFired = Util::collectFired( asset, player.getStartStep() );
    for ( int32 tick = 0; tick < 100 && player.isPlaying(); ++tick )
    {
        Util::append( listFired, Util::collectFired( asset, player.update( 0.05f ) ) );
    }
    SW_EXPECT_EQUAL( 7, player.getCurrentFrame() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFired.size() );
    SW_EXPECT_EQUAL( 5, listFired[0] );
    player.setAsset( asset ); // 에셋을 다시 주면 전체 범위다
    player.play();
    SW_EXPECT_EQUAL( 0, player.getCurrentFrame() );
    player.play( PlayDirection::Reverse ); // 역방향은 범위 끝에서 튼다
    SW_EXPECT_EQUAL( 10, player.getCurrentFrame() );
}

/** @brief [SequencePlaybackTest] 끝으로 건너뛰기는 점프다 — 구간이 없어 사이 이벤트를 쏘지 않고, 끝 프레임에 멈춘다(역방향이면 처음 프레임) */
SW_TEST_CASE( SequencePlaybackTest, SkipToEndJumpsWithoutFiring )
{
    using Util           = SequenceStepTestUtil;
    SequenceAsset  asset = Util::makeEventSequence();
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play();
    (void)player.update( 0.15f );
    const SequencePlaybackStep jump = player.skipToEnd();
    SW_EXPECT_TRUE( jump._type == SequencePlaybackStepType::Jump );
    SW_EXPECT_EQUAL( 0u, jump._segmentCount );
    SW_EXPECT_EQUAL( 10, jump._frame );
    SW_EXPECT_TRUE( Util::collectFired( asset, jump ).empty() );
    SW_EXPECT_FALSE( player.isPlaying() );
    player.play( PlayDirection::Reverse );
    (void)player.update( 0.15f );
    SW_EXPECT_EQUAL( 0, player.skipToEnd()._frame );
}

/** @brief [SequencePlaybackTest] 정수 틱이라 오래 반복해도 어긋나지 않는다 — 30 프레임 반복을 60 Hz 로 590 번(9 바퀴 + 25 프레임) 돌면 정확히 25 프레임이다 */
SW_TEST_CASE( SequencePlaybackTest, IntegerTicksDoNotDrift )
{
    SequenceAsset asset;
    asset._frameMin = 0;
    asset._frameMax = 30;
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 30.0f ) );
    player.setLoopMode( LoopMode::Loop );
    player.play();
    for ( int32 tick = 0; tick < 590; ++tick )
    {
        (void)player.update( 1.0f / 60.0f );
    }
    SW_EXPECT_EQUAL( 25, player.getCurrentFrame() );
    SW_EXPECT_TRUE( player.isPlaying() );
}

/** @brief [SequencePlaybackTest] 역재생은 컷 순서도 뒤집는다 — 끝에서 들어오며 CutB 가 먼저, CutA 가 뒤다 */
SW_TEST_CASE( SequencePlaybackTest, ReverseCameraCutsComeInReverseOrder )
{
    SequenceAsset asset;
    asset._frameMin   = 0;
    asset._frameMax   = 10;
    const uint32 cutA = asset.addBinding( "CutA" );
    const uint32 cutB = asset.addBinding( "CutB" );
    for ( const uint32 binding : { cutA, cutB } )
    {
        SequenceTrackItem cut{};
        cut._type    = SequenceItemType::CameraCut;
        cut._binding = binding;
        cut._name    = binding == cutA ? "A" : "B";
        cut._start   = binding == cutA ? 2 : 6;
        cut._end     = binding == cutA ? 4 : 8;
        asset._listItem.push_back( cut );
    }
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 10.0f ) );
    player.play( PlayDirection::Reverse );
    vector<SequenceCameraSignal> listSignal;
    SequenceTimelineUtil::collectPlaybackCameraSignals( asset, player.getStartStep(), listSignal );
    for ( int32 tick = 0; tick < 100 && player.isPlaying(); ++tick )
    {
        SequenceTimelineUtil::collectPlaybackCameraSignals( asset, player.update( 0.05f ), listSignal );
    }
    vector<string> listCut;
    uint32         beginCount = 0;
    uint32         endCount   = 0;
    for ( const SequenceCameraSignal& signal : listSignal )
    {
        if ( signal._type == SequenceCameraSignalType::CutBegin )
            listCut.push_back( signal._item._name );
        beginCount += signal._type == SequenceCameraSignalType::CinematicBegin ? 1u : 0u;
        endCount += signal._type == SequenceCameraSignalType::CinematicEnd ? 1u : 0u;
    }
    SW_REQUIRE_EQUAL( size_t( 2 ), listCut.size() );
    SW_EXPECT_TRUE( listCut[0] == "B" );
    SW_EXPECT_TRUE( listCut[1] == "A" );
    // 컷 사이(5 프레임)는 덮는 컷이 없어 시네마틱이 두 번 열리고 닫힌다
    SW_EXPECT_EQUAL( 2u, beginCount );
    SW_EXPECT_EQUAL( 2u, endCount );
}

/** @brief [SequencePlaybackTest] 구간은 상태다 — 한 갱신에 통째로 지나친 구간은 들어가지 않고, 역방향으로 들어가면 한 번 들어가 한 번 나간다 */
SW_TEST_CASE( SequencePlaybackTest, SpansFollowTheCurrentFrame )
{
    GameObjectManager manager;
    // 소리 이벤트 "Beat" 는 등록되지 않았다 — 소리 재생기가 있는 구성(오디오 엔진)이면 구간이 들어갈 때 모르는 이벤트 오류를 낸다. 이 케이스는 구간 상태만 본다.
    // 구간 처리기와 같은 길(장면의 엔진 서비스)로 찾는다 — 오디오가 없는 구성(ASan nogpu)은 소리를 내지 않아 로그도 없다.
    if ( ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) != nullptr )
        SW_EXPECT_LOG( "AudioEngine.UnknownAudioEvent" );
    SequenceAsset asset;
    asset._frameMax = 10;
    SequenceTrackItem audio{};
    audio._type  = SequenceItemType::Audio;
    audio._sound = "Beat";
    audio._start = 2;
    audio._end   = 4;
    asset._listItem.push_back( audio );
    const vector<SequenceBindingSlot> listNoSlot;
    const SequencePlayback::Context   forward{ &manager, asset, listNoSlot, 30.0f, 1.0f };
    const SequencePlayback::Context   backward{ &manager, asset, listNoSlot, 30.0f, -1.0f };
    SequencePlayback                  playback;
    SW_EXPECT_EQUAL( size_t( 0 ), SequenceStepTestUtil::applyFrame( playback, forward, 1 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), SequenceStepTestUtil::applyFrame( playback, forward, 8 ) ); // 2..4 를 통째로 지나쳤다
    SW_EXPECT_EQUAL( size_t( 1 ), SequenceStepTestUtil::applyFrame( playback, backward, 3 ) ); // 거꾸로 들어왔다
    SW_EXPECT_EQUAL( size_t( 0 ), SequenceStepTestUtil::applyFrame( playback, backward, 2 ) ); // 머문다
    SW_EXPECT_EQUAL( size_t( 0 ), SequenceStepTestUtil::applyFrame( playback, backward, 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), SequenceStepTestUtil::applyFrame( playback, backward, 3 ) ); // 나갔으므로 다시 들어간다
    playback.release( backward );
}

/** @brief [SequencePlaybackTest] 컴포넌트의 끝으로 건너뛰기: 끝 상태를 적용하고(KeepState) 정상 끝 알림 · 기록이 한 번이다. 멈춤(`stop`)은 끝 알림이 아니다 */
SW_TEST_CASE( SequencePlaybackTest, ComponentSkipToEndFinishesOnce )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::KeepState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );
    uint32             finishedCount = 0;
    const Subscription finished      = pPlayer->registerFinished( SW_DELEGATE_LAMBDA( OnSequenceFinishedDelegate, [&finishedCount]()
    { ++finishedCount; } ) );

    SW_EXPECT_FALSE( pPlayer->skipToEnd() ); // 재생 중이 아니다
    pPlayer->play();
    Util::update( manager, *pPlayer, 0.05f );
    SW_REQUIRE_TRUE( pPlayer->skipToEnd() );
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_EQUAL( 1u, finishedCount );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Finished ) );
    SW_EXPECT_NEAR( 5.0f, Util::readX( *pHero ), 1e-4f );
    pPlayer->play();
    pPlayer->stop();
    SW_EXPECT_EQUAL( 1u, finishedCount );
}

/** @brief [SequencePlaybackTest] 결함: 틱이 구간을 민 뒤 그 틱 뒤 작업 앞에서 멈추면 지난 구간을 되돌린 오브젝트에 다시 쓰고 정상 끝을 거짓으로 알렸다 */
SW_TEST_CASE( SequencePlaybackTest, StopBeforeThePostTickJobDoesNotFinish )
{
    const test::ScopedSequenceHistory history;
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );
    uint32             finishedCount = 0;
    const Subscription finished      = pPlayer->registerFinished( SW_DELEGATE_LAMBDA( OnSequenceFinishedDelegate, [&finishedCount]()
    { ++finishedCount; } ) );

    // 0.05 초는 재생 도중, 1 초는 끝에 닿아 플레이어가 이미 멈춘 때다.
    for ( const float32 deltaSeconds : { 0.05f, 1.0f } )
    {
        pPlayer->play();
        {
            TickContext context{ pPlayer->getOwner(), GameSeconds{ deltaSeconds } };
            pPlayer->onTick( context );
        }
        pPlayer->stop();
        manager.update( GameSeconds{ 0.0f } ); // 틱 뒤 큐를 비운다
        SW_EXPECT_EQUAL( 0u, finishedCount );
        SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f );
        SW_EXPECT_FALSE( pHero->isActiveSelf() );
    }
    SW_EXPECT_EQUAL( 2u, history.countOfType( *pPlayer, SequenceHistoryType::Stopped ) );
    SW_EXPECT_EQUAL( 0u, history.countOfType( *pPlayer, SequenceHistoryType::Finished ) );
}

/** @brief [SequencePlaybackTest] 결함: 끝 프레임의 이벤트를 들은 쪽이 멈추거나 다시 틀면 그 갱신이 정상 끝을 거짓으로 알리거나 새 재생을 끝냈다 */
SW_TEST_CASE( SequencePlaybackTest, EventHandlerStopOrReplayIsNotFinished )
{
    for ( const bool bReplay : { false, true } )
    {
        const test::ScopedSequenceHistory history;
        GameObjectManager                 manager;
        SequencePlayerComponent*          pPlayer = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SequencePlayerComponent>();
        SW_REQUIRE_NOT_NULL( pPlayer );
        pPlayer->setSequence( SequenceStepTestUtil::makeEventSequence() );
        uint32             finishedCount = 0;
        const Subscription finished      = pPlayer->registerFinished( SW_DELEGATE_LAMBDA( OnSequenceFinishedDelegate, [&finishedCount]()
        { ++finishedCount; } ) );
        const Subscription crossed       = pPlayer->registerSequenceEvent( SequencePlayerComponent::OnSequenceEventDelegate( [pPlayer, bReplay]( const SequencePlayerComponent::FiredEvent& event )
        {
            if ( event._item._name != "E10" )
                return;
            if ( bReplay )
                pPlayer->play();
            else
                pPlayer->stop();
        } ) );

        pPlayer->play();
        SequencePlaybackTestUtil::update( manager, *pPlayer, 1.0f ); // 끝 프레임까지 한 번에 간다
        SW_EXPECT_EQUAL( bReplay, pPlayer->isPlaying() );
        SW_EXPECT_EQUAL( 0u, finishedCount );
        SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Stopped ) );
        pPlayer->stop();
    }
}

/** @brief [SequencePlaybackTest] 결함: 카메라 신호를 들은 쪽이 시퀀스를 바꾸면 같은 갱신의 이벤트를 앞 에셋의 해제된 항목에서 읽었다. 끝 신호에서 다시 틀면 끝내기가 새 재생을 끝냈다 */
SW_TEST_CASE( SequencePlaybackTest, CameraSignalHandlerMaySwapOrReplay )
{
    const test::ScopedSequenceHistory history;
    GameObjectManager manager;
    GameObject*       pCut = manager.createGameObject( hashed_string( "Cut" ) );
    (void)pCut->addComponent<CameraComponent>();
    SequencePlayerComponent* pPlayer = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    SequenceAsset     asset = SequenceStepTestUtil::makeEventSequence();
    SequenceTrackItem cut{};
    cut._type    = SequenceItemType::CameraCut;
    cut._binding = asset.addBinding( "Cut" );
    cut._start   = 0;
    cut._end     = 10;
    asset._listItem.push_back( cut );
    pPlayer->setBinding( cut._binding, pCut->getHandle() );

    vector<string>     listFired;
    const Subscription crossed = pPlayer->registerSequenceEvent( SequencePlayerComponent::OnSequenceEventDelegate( [&listFired]( const SequencePlayerComponent::FiredEvent& event )
    { listFired.push_back( event._item._name ); } ) );
    {
        const Subscription swap = pPlayer->registerCameraSignal( OnSequenceCameraSignalDelegate( [pPlayer]( const SequenceCameraSignal& signal )
        {
            if ( signal._type == SequenceCameraSignalType::CutBegin )
                pPlayer->setSequence( SequenceAsset{} );
        } ) );
        pPlayer->setSequence( asset );
        pPlayer->play();
        SW_EXPECT_FALSE( pPlayer->isPlaying() );
        SW_REQUIRE_EQUAL( size_t( 1 ), listFired.size() );
        SW_EXPECT_TRUE( listFired[0] == "E0" );
    }

    const Subscription replay = pPlayer->registerCameraSignal( OnSequenceCameraSignalDelegate( [pPlayer, &history]( const SequenceCameraSignal& signal )
    {
        if ( signal._type == SequenceCameraSignalType::PlaybackEnd && history.countOfType( *pPlayer, SequenceHistoryType::Started ) == 2 )
            pPlayer->play();
    } ) );
    pPlayer->setSequence( asset );
    pPlayer->play();
    pPlayer->stop();
    SW_EXPECT_TRUE( pPlayer->isPlaying() ); // 끝 신호에서 튼 재생이 산다
    pPlayer->stop();
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
}

/** @brief [SequencePlaybackTest] 구간 섞임 가중치: 머리 4 프레임 동안 오르고 꼬리 2 프레임 동안 내린다(곡선은 블렌드 표), 구간 밖은 0 */
SW_TEST_CASE( SequencePlaybackTest, SectionEaseWeightRisesAndFalls )
{
    SequenceTrackItem item{};
    item._type          = SequenceItemType::Animation;
    item._start         = 0;
    item._end           = 10;
    item._easeInFrames  = 4;
    item._easeOutFrames = 2;
    item._easeInCurve   = BlendCurve::Linear;
    item._easeOutCurve  = BlendCurve::Linear;
    SW_EXPECT_NEAR( 0.0f, item.computeEaseWeight( 0 ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, item.computeEaseWeight( 2 ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, item.computeEaseWeight( 5 ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, item.computeEaseWeight( 9 ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, item.computeEaseWeight( 10 ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, item.computeEaseWeight( 11 ), 1e-6f );
    item._easeInCurve = BlendCurve::SmoothStep;
    SW_EXPECT_NEAR( 0.5f, item.computeEaseWeight( 2 ), 1e-6f );
    SW_EXPECT_NEAR( 0.15625f, item.computeEaseWeight( 1 ), 1e-6f );
}

/** @brief [SequencePlaybackTest] 프레임 → 벽시계 초는 한 식이다(÷ fps ÷ |속도|) — 2 배속이면 자막 · 흔들림 · 대기 뷰 · 컷 섞임이 모두 반 시간이다 */
SW_TEST_CASE( SequencePlaybackTest, WallSecondsDivideByTheRateMagnitude )
{
    SW_EXPECT_NEAR( 1.0, SequenceTimelineUtil::toWallSeconds( 30, 30.0f, 1.0f ).toSeconds(), 1e-6 );
    SW_EXPECT_NEAR( 0.5, SequenceTimelineUtil::toWallSeconds( 30, 30.0f, 2.0f ).toSeconds(), 1e-6 );
    SW_EXPECT_NEAR( 0.5, SequenceTimelineUtil::toWallSeconds( 30, 30.0f, -2.0f ).toSeconds(), 1e-6 ); // 역재생도 같은 길이
    SequenceTrackItem item{};
    item._start = 10;
    item._end   = 19;
    SW_EXPECT_EQUAL( 10, item.getFrameCount() ); // 끝 프레임도 구간이다
}

/** @brief [SequencePlaybackTest] 프로퍼티 트랙의 되돌림은 float64 다 — 2^24 를 넘는 int32 값이 반올림 없이 돌아온다 */
SW_TEST_CASE( SequencePlaybackTest, RestoreKeepsLargeIntegerPropertiesExact )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Cam" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CameraComponent* pCamera = pObject->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );
    constexpr int32 kLargePriority = ( 1 << 24 ) + 1; // float32 로는 16777216 이 된다
    pCamera->setPriority( kLargePriority );

    SequenceAsset    asset;
    const uint32     camID = asset.addBinding( "Cam" );
    SequenceKeyTrack track{};
    track._type         = SequenceTrackType::Property;
    track._binding      = camID;
    track._propertyPath = "CameraComponent._priority";
    track.fitChannelsToType();
    (void)track.setChannelKey( 0, 0.0f, 3.0f );
    asset._listTrack.push_back( track );

    SequenceBindingSlot slot;
    slot._binding = camID;
    slot._object  = pObject->getHandle();
    vector<SequenceBindingSlot> listSlot;
    listSlot.push_back( slot );
    const SequencePlayback::Context context{ &manager, asset, listSlot, 30.0f, 1.0f };
    SequencePlayback                playback;
    playback.captureRestore( context );
    pCamera->setPriority( 3 );
    playback.release( context );
    SW_EXPECT_EQUAL( kLargePriority, pCamera->getPriority() );
}

/** @brief [SequencePlaybackTest] 카메라는 범위 밖 화각(0 · π 이상)을 거절하고 지금 값을 둔다 — 렌즈 키 · 카메라 포즈 · 에디터가 모두 이 길로 쓴다 */
SW_TEST_CASE( SequencePlaybackTest, CameraRefusesAFieldOfViewOutsideItsRange )
{
    SW_EXPECT_LOG( "Camera.FieldOfViewOutOfRange" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Cam" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CameraComponent* pCamera = pObject->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );
    pCamera->setFieldOfViewY( 1.0f );
    pCamera->setFieldOfViewY( 0.0f );
    pCamera->setFieldOfViewY( MathUtil::kPi );
    SW_EXPECT_NEAR( 1.0f, pCamera->getFieldOfViewY(), 1e-6f );
}

/** @brief [SequencePlaybackTest] 이징 키의 값은 프레임의 값이다 — 정방향으로 닿은 4 프레임과 역방향으로 닿은 4 프레임의 위치가 같고, 그 값이 스무스스텝 표본이다 */
SW_TEST_CASE( SequencePlaybackTest, EasedKeysGiveTheSameValueInReverse )
{
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SequenceAsset asset;
    asset._frameMin         = 0;
    asset._frameMax         = 10;
    asset._whenFinished     = SequenceFinishPolicy::KeepState;
    const uint32     heroID = asset.addBinding( "Hero" );
    SequenceKeyTrack track{};
    track._type    = SequenceTrackType::Transform;
    track._binding = heroID;
    track.fitChannelsToType();
    (void)track.setChannelKey( 0, 0.0f, 0.0f );
    (void)track.setChannelKey( 0, 10.0f, 10.0f );
    track._listChannel[0]._listKey[0]._interpolation = CurveInterpolation::Eased;
    track._listChannel[0]._listKey[0]._easing        = BlendCurve::SmoothStep;
    asset._listTrack.push_back( track );
    pPlayer->setSequence( asset );
    pPlayer->setBinding( heroID, pHero->getHandle() );

    pPlayer->play();
    while ( pPlayer->isPlaying() && pPlayer->getCurrentFrame() < 4 )
    {
        Util::update( manager, *pPlayer, 1.0f / 30.0f );
    }
    SW_REQUIRE_EQUAL( 4, pPlayer->getCurrentFrame() );
    const float32 forwardX = Util::readX( *pHero );
    SW_EXPECT_NEAR( 3.52f, forwardX, 1e-4f ); // 10 × (3 · 0.4² - 2 · 0.4³)

    pPlayer->play( PlayDirection::Reverse );
    while ( pPlayer->isPlaying() && pPlayer->getCurrentFrame() > 4 )
    {
        Util::update( manager, *pPlayer, 1.0f / 30.0f );
    }
    SW_REQUIRE_EQUAL( 4, pPlayer->getCurrentFrame() );
    SW_EXPECT_NEAR( forwardX, Util::readX( *pHero ), 1e-6f );
}

/** @brief [SequencePlaybackTest] 범위 제한 컷씬: 대상이 중심 둘레 반지름 밖으로 나가면 틱 뒤에 경계로 되돌린다. 칸이 비었으면 오류를 남기고 틀지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, ConfinedCutsceneKeepsTheTargetInsideTheRadius )
{
    SW_EXPECT_LOG( "SequencePlayer.ConfineIncomplete" );
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    GameObject* pCenter = manager.createGameObject( hashed_string( "Center" ) );
    (void)pCenter->addComponent<SceneComponent>();
    SequenceAsset asset;
    asset._frameMax     = 300;
    asset._whenFinished = SequenceFinishPolicy::KeepState;
    pPlayer->setSequence( asset );
    pPlayer->setPlayerMovement( SequencePlayerMovement::Confined );

    pPlayer->play(); // 대상 · 중심 · 반지름이 없다
    SW_EXPECT_FALSE( pPlayer->isPlaying() );

    pPlayer->setConfine( pHero->getHandle(), pCenter->getHandle(), 2.0f );
    pPlayer->play();
    SW_REQUIRE_TRUE( pPlayer->isPlaying() );
    pHero->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    Util::update( manager, *pPlayer, 1.0f / 30.0f );
    SW_EXPECT_NEAR( 2.0f, Util::readX( *pHero ), 1e-4f );
    pHero->getPrimarySceneComponent()->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    Util::update( manager, *pPlayer, 1.0f / 30.0f );
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pHero ), 1e-4f ); // 안이면 그대로
}

/**
 * @brief [SequencePlaybackTest] 컷씬 도중(왕복이 꺾인 뒤) 뜬 상태를 다시 지은 플레이어에 돌려주면 시작이 스스로 틀지 않고 같은 틱 위치 · 방향에서 이어,
 *        다음 틱들의 트랙 값이 기록과 같고 멈추면 저장 쪽의 되돌릴 값(재생 전 위치 · 활성)으로 돌아간다
 */
SW_TEST_CASE( SequencePlaybackTest, SavedStateMidCutsceneContinuesTheSamePlayback )
{
    const test::ScopedSequenceHistory history;
    using Util          = SequencePlaybackTestUtil;
    SequenceAsset asset = Util::makeMoveSequence( SequenceFinishPolicy::RestoreState );
    (void)asset._listTrack[0].setChannelKey( 0, 10.0f, 10.0f ); // 0 프레임 5 → 10 프레임 10

    GameObjectManager        recordManager;
    GameObject*              pRecordHero = nullptr;
    SequencePlayerComponent* pRecord     = Util::makeScene( recordManager, pRecordHero );
    SW_REQUIRE_NOT_NULL( pRecord );
    pRecord->setSequence( asset );
    pRecord->setBinding( 1, pRecordHero->getHandle() );
    pRecord->setLoopMode( LoopMode::PingPong );
    pRecord->play();
    for ( int32 tickIndex = 0; tickIndex < 5; ++tickIndex )
    {
        Util::update( recordManager, *pRecord, 0.1f ); // 15 프레임을 지나 끝에서 꺾여 돌아오는 중이다
    }
    SW_REQUIRE_TRUE( pRecord->isPlaying() && Util::isReversed( *pRecord ) );
    Archive archive;
    StateIO::writeObject( *pRecord, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager        resumeManager;
    GameObject*              pResumeHero = nullptr;
    SequencePlayerComponent* pResume     = Util::makeScene( resumeManager, pResumeHero );
    SW_REQUIRE_NOT_NULL( pResume );
    pResume->setSequence( asset );
    pResume->setBinding( 1, pResumeHero->getHandle() );
    pResume->setLoopMode( LoopMode::PingPong );
    ComponentStateCodec::restoreComponent( *pResume, std::move( bytes ) ); // 시작 전이라 보관한다
    resumeManager.beginPlay();
    SW_REQUIRE_TRUE( pResume->isPlaying() );
    SW_EXPECT_EQUAL( pRecord->getCurrentFrame(), pResume->getCurrentFrame() );
    SW_EXPECT_TRUE( Util::isReversed( *pResume ) );
    SW_EXPECT_EQUAL( 0u, history.countOfType( *pResume, SequenceHistoryType::Started ) ); // 스스로 틀지 않았다
    SW_EXPECT_NEAR( Util::readX( *pRecordHero ), Util::readX( *pResumeHero ), 1e-5f );
    SW_EXPECT_TRUE( pResumeHero->isActiveSelf() );

    for ( int32 tickIndex = 0; tickIndex < 8; ++tickIndex )
    {
        Util::update( recordManager, *pRecord, 0.07f );
        Util::update( resumeManager, *pResume, 0.07f );
        SW_EXPECT_EQUAL( pRecord->getCurrentFrame(), pResume->getCurrentFrame() );
        SW_EXPECT_EQUAL( Util::isReversed( *pRecord ), Util::isReversed( *pResume ) );
        SW_EXPECT_NEAR( Util::readX( *pRecordHero ), Util::readX( *pResumeHero ), 1e-5f );
    }

    pResume->stop();
    SW_EXPECT_NEAR( 1.0f, Util::readX( *pResumeHero ), 1e-4f ); // 실린 되돌릴 값이다(다시 지은 쪽의 지금 값이 아니다)
    SW_EXPECT_FALSE( pResumeHero->isActiveSelf() );
    resumeManager.endPlay();
}

/** @brief [SequencePlaybackTest] 멈춘 플레이어의 상태를 돌려주면 스스로 틀기(Auto Play)를 하지 않고 멈춘 채 시작한다 */
SW_TEST_CASE( SequencePlaybackTest, SavedStoppedStateDoesNotAutoPlay )
{
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::RestoreState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );
    Archive archive;
    StateIO::writeObject( *pPlayer, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    ComponentStateCodec::restoreComponent( *pPlayer, std::move( bytes ) );
    manager.beginPlay();
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( pHero->isActiveSelf() );
    manager.endPlay();
}

/** @brief [SequencePlaybackTest] 정수가 안 된 틱 몫을 다음 갱신으로 넘긴다. 갱신 하나가 0.4 틱인 느린 재생도 나아가고, 2.6 틱 갱신이 3 틱으로 반올림돼 빨라지지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, TickFractionCarriesOverUpdates )
{
    SequenceAsset asset;
    asset._frameMin = 0;
    asset._frameMax = 30;
    SequencePlayer slow;
    slow.setAsset( asset );
    SW_REQUIRE_TRUE( slow.setFramesPerSecond( 30.0f ) );
    SW_REQUIRE_TRUE( slow.setPlayRate( 0.002f ) ); // 1/144 초에 0.4 틱
    slow.play();
    for ( int32 tick = 0; tick < 3000; ++tick )
    {
        (void)slow.update( 1.0f / 144.0f );
    }
    SW_EXPECT_EQUAL( 1, slow.getCurrentFrame() ); // 1200 틱

    SequencePlayer biased;
    biased.setAsset( asset );
    SW_REQUIRE_TRUE( biased.setFramesPerSecond( 30.0f ) );
    SW_REQUIRE_TRUE( biased.setPlayRate( 0.013f ) ); // 1/144 초에 2.6 틱이라 28800 틱 끝까지 약 11077 번
    biased.play();
    int32 updateCount = 0;
    while ( biased.isPlaying() && updateCount < 20000 )
    {
        (void)biased.update( 1.0f / 144.0f );
        ++updateCount;
    }
    SW_EXPECT_TRUE( 11070 <= updateCount && updateCount <= 11085 ); // 몫을 버리면 3 틱씩 9600 번에 끝난다
}

/** @brief [SequencePlaybackTest] 무한대 dt 는 빈 갱신이고, 아주 큰 진행은 바퀴 안 위치로 줄여 틱 위치가 넘치지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, HugeOrInfiniteDeltaStaysInRange )
{
    SequenceAsset asset;
    asset._frameMin = 0;
    asset._frameMax = 30;
    SequencePlayer player;
    player.setAsset( asset );
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 30.0f ) );
    player.setLoopMode( LoopMode::Loop );
    player.play();
    const SequencePlaybackStep infinite = player.update( std::numeric_limits<float32>::infinity() );
    SW_EXPECT_EQUAL( 0u, infinite._segmentCount );
    SW_EXPECT_EQUAL( 0, player.getCurrentFrame() );

    SW_REQUIRE_TRUE( player.setPlayRate( 1e30f ) );
    for ( int32 tick = 0; tick < 4; ++tick )
    {
        (void)player.update( 1e30f );
        SW_EXPECT_TRUE( 0 <= player.getCurrentFrame() && player.getCurrentFrame() <= 30 );
    }
    SW_EXPECT_TRUE( player.isPlaying() );

    player.setLoopMode( LoopMode::PingPong );
    (void)player.update( 1e30f );
    SW_EXPECT_TRUE( 0 <= player.getCurrentFrame() && player.getCurrentFrame() <= 30 );
    player.setLoopMode( LoopMode::Once );
    (void)player.update( 1e30f );
    SW_EXPECT_FALSE( player.isPlaying() );
}

/** @brief [SequencePlaybackTest] fps 0 이하는 거절하고(false) 앞 값을 남긴다. 컴포넌트 시작이 이 결과로 재생을 막는다 */
SW_TEST_CASE( SequencePlaybackTest, InvalidFramesPerSecondIsRejected )
{
    SW_EXPECT_LOG( "SequencePlayer.FramesPerSecondInvalid" );
    SequencePlayer player;
    SW_REQUIRE_TRUE( player.setFramesPerSecond( 24.0f ) );
    SW_EXPECT_FALSE( player.setFramesPerSecond( 0.0f ) );
    SW_EXPECT_NEAR( 24.0f, player.getFramesPerSecond(), 1e-6f );
}

/** @brief [SequencePlaybackTest] 읽기에 실패한 시퀀스는 지금 시퀀스와 재생을 바꾸지 않는다. 빈 id 도 에셋을 비우지 않는다 */
SW_TEST_CASE( SequencePlaybackTest, FailedLoadKeepsTheCurrentSequence )
{
    using Util          = SequencePlaybackTestUtil;
    SequenceAsset asset = Util::makeMoveSequence( SequenceFinishPolicy::KeepState );
    SW_EXPECT_FALSE( asset.loadFromAsset( AssetID{} ) );
    SW_EXPECT_EQUAL( 10, asset._frameMax );

    SW_EXPECT_LOG( "Xml.FileNotFound" );
    SW_EXPECT_LOG( "SequencePlayer.SequenceCouldNotLoaded" );
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( asset );
    pPlayer->setBinding( 1, pHero->getHandle() );
    pPlayer->play();
    Util::update( manager, *pPlayer, 0.1f );
    const int32 frame = pPlayer->getCurrentFrame();
    pPlayer->setSequencePath( "engine/sequences/missing_for_test.seq.xml" );
    SW_EXPECT_TRUE( pPlayer->isPlaying() );
    SW_EXPECT_EQUAL( frame, pPlayer->getCurrentFrame() );
    SW_EXPECT_EQUAL( 10, pPlayer->getAsset()._frameMax );
}

/** @brief [SequencePlaybackTest] 시퀀스 파일은 미리 읽기에 고정을 내주고 스폰 프리팹을 함께 읽을 에셋으로 적으며, 연 플레이어가 캐시의 한 벌을 쥔다 — 빠지면 시작 프레임이 게임 스레드에서 파일을 읽었다 */
SW_TEST_CASE( SequencePlaybackTest, SequenceFileIsPreloadableAndHeld )
{
    using Util = SequencePlaybackTestUtil;
    SequenceAsset     asset;
    SequenceTrackItem item;
    item._spawnPrefab = string( "game/x/prefabs/spawned.prefab.xml" );
    asset._listItem.push_back( item );
    asset._listItem.push_back( SequenceTrackItem{} ); // 스폰이 아닌 항목은 적지 않는다
    vector<string> listPath;
    asset.collectReferencedAssetPaths( listPath );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    SW_EXPECT_TRUE( listPath[0] == item._spawnPrefab.path() );

    const string             path   = "game/cinematics/wild_west/arrival.seq.xml";
    AssetManager&            assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    {
        const AssetPin pin = assets.getCacheRegistry().pinAsset( path );
        SW_REQUIRE_TRUE( pin._pLoad != nullptr );
        pin._pLoad->wait();
        SW_EXPECT_TRUE( pin._pLoad->getState() == AsyncLoadState::Ready );
        pPlayer->setSequencePath( path );
    }
    SW_EXPECT_TRUE( assets.getAssetCache<SharedAssetCache<SequenceAsset>>().isCached( path ) ); // 고정을 놓은 뒤에도 플레이어가 쥔다
}

/** @brief [SequencePlaybackTest] 원격 재생(서버가 쥔 재생)의 건너뛰기는 요청만 남기고 재생을 바꾸지 않는다. 로컬 재생은 바로 끝난다 */
SW_TEST_CASE( SequencePlaybackTest, RemoteDrivenSkipOnlyRequests )
{
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::KeepState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );

    SW_REQUIRE_TRUE( pPlayer->playRemote( 0 ) );
    SW_EXPECT_TRUE( pPlayer->requestSkip() );
    SW_EXPECT_TRUE( pPlayer->isPlaying() );
    SW_EXPECT_TRUE( pPlayer->consumeSkipRequest() );
    SW_EXPECT_FALSE( pPlayer->consumeSkipRequest() );
    SW_EXPECT_TRUE( pPlayer->skipToEnd() ); // 서버가 보낸 끝
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pPlayer, kRemoteDrivenField ) ); // 끝내기가 표지를 푼다

    pPlayer->play();
    SW_EXPECT_TRUE( pPlayer->requestSkip() );
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( pPlayer->consumeSkipRequest() );
}

/** @brief [SequencePlaybackTest] 원격 재생이 서버의 끝보다 먼저 끝 프레임에 닿아도 표지가 풀려, 다음 로컬 재생의 건너뛰기는 바로 끝낸다 */
SW_TEST_CASE( SequencePlaybackTest, RemoteDrivenClearsWhenPlaybackFinishesLocally )
{
    using Util = SequencePlaybackTestUtil;
    GameObjectManager        manager;
    GameObject*              pHero   = nullptr;
    SequencePlayerComponent* pPlayer = Util::makeScene( manager, pHero );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( Util::makeMoveSequence( SequenceFinishPolicy::KeepState ) );
    pPlayer->setBinding( 1, pHero->getHandle() );

    SW_REQUIRE_TRUE( pPlayer->playRemote( 0 ) );
    for ( int32 tickIndex = 0; tickIndex < 20 && pPlayer->isPlaying(); ++tickIndex )
    {
        Util::update( manager, *pPlayer, 0.05f );
    }
    SW_REQUIRE_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pPlayer, kRemoteDrivenField ) );

    pPlayer->play();
    SW_EXPECT_TRUE( pPlayer->requestSkip() );
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( pPlayer->consumeSkipRequest() );
}

/** @brief [SequencePlaybackTest] 프로퍼티 트랙은 색 성분과 비트필드 깃발을 몬다. 깃발은 키 사이를 섞지 않고, 키 없는 성분은 그대로이며 되돌리면 재생 전 값이다 */
SW_TEST_CASE( SequencePlaybackTest, PropertyTrackDrivesColorComponentsAndFlags )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lamp" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    PointLightComponent* pLight = pObject->addComponent<PointLightComponent>();
    SW_REQUIRE_NOT_NULL( pLight );
    pLight->setColor( SRGBColor{ 0.0f, 0.0f, 0.0f, 1.0f } );
    pLight->setUseTemperature( false );

    SequenceAsset    asset;
    const uint32     lampID = asset.addBinding( "Lamp" );
    SequenceKeyTrack color{};
    color._type         = SequenceTrackType::Property;
    color._binding      = lampID;
    color._propertyPath = "PointLightComponent._color";
    color._listChannel.resize( 3 );
    (void)color.setChannelKey( 0, 0.0f, 0.0f );
    (void)color.setChannelKey( 0, 10.0f, 1.0f );
    (void)color.setChannelKey( 2, 0.0f, 0.5f );
    asset._listTrack.push_back( color );
    SequenceKeyTrack flag{};
    flag._type         = SequenceTrackType::Property;
    flag._binding      = lampID;
    flag._propertyPath = "PointLightComponent._bUseTemperature";
    flag.fitChannelsToType();
    (void)flag.setChannelKey( 0, 0.0f, 0.0f );
    (void)flag.setChannelKey( 0, 8.0f, 1.0f );
    asset._listTrack.push_back( flag );

    SequenceBindingSlot slot;
    slot._binding = lampID;
    slot._object  = pObject->getHandle();
    vector<SequenceBindingSlot> listSlot;
    listSlot.push_back( slot );
    const SequencePlayback::Context context{ &manager, asset, listSlot, 30.0f, 1.0f };
    SequencePlayback                playback;
    playback.captureRestore( context );
    (void)SequenceStepTestUtil::applyFrame( playback, context, 5 );
    AnimatedValue value{};
    SW_REQUIRE_TRUE( pLight->readAnimatedValue( "_color", value ) );
    SW_REQUIRE_EQUAL( 4u, value._channelCount );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( value._arrChannel[0] ), 1e-3f );
    SW_EXPECT_NEAR( 0.0f, static_cast<float32>( value._arrChannel[1] ), 1e-4f );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( value._arrChannel[2] ), 1e-4f );
    SW_REQUIRE_TRUE( pLight->readAnimatedValue( "_bUseTemperature", value ) );
    SW_EXPECT_EQUAL( 0.0, value._arrChannel[0] );

    (void)SequenceStepTestUtil::applyFrame( playback, context, 9 );
    SW_REQUIRE_TRUE( pLight->readAnimatedValue( "_bUseTemperature", value ) );
    SW_EXPECT_EQUAL( 1.0, value._arrChannel[0] );

    playback.release( context );
    SW_REQUIRE_TRUE( pLight->readAnimatedValue( "_color", value ) );
    SW_EXPECT_EQUAL( 0.0, value._arrChannel[0] );
    SW_EXPECT_EQUAL( 0.0, value._arrChannel[2] );
    SW_REQUIRE_TRUE( pLight->readAnimatedValue( "_bUseTemperature", value ) );
    SW_EXPECT_EQUAL( 0.0, value._arrChannel[0] );
}

/** @brief [SequencePlaybackTest] `TweenTiming` 은 지연 동안 시작하지 않고, 왕복의 둘째 바퀴는 거꾸로이며, 반복 수를 채우면 끝난다 */
SW_TEST_CASE( SequencePlaybackTest, TweenTimingDelaysLoopsAndReturns )
{
    TweenTiming timing{};
    timing._delay     = Duration::fromSeconds( 1 );
    timing._duration  = Duration::fromSeconds( 2 );
    timing._curve     = BlendCurve::Linear;
    timing._loopCount = 2;
    timing._loopMode  = LoopMode::PingPong;

    SW_EXPECT_FALSE( timing.sample( 0.5f )._bStarted );
    SW_EXPECT_NEAR( 0.5f, timing.sample( 2.0f )._weight, 1e-4f );
    SW_EXPECT_NEAR( 0.75f, timing.sample( 3.5f )._weight, 1e-4f );
    const TweenTiming::Sample end = timing.sample( 5.0f );
    SW_EXPECT_TRUE( end._bFinished );
    SW_EXPECT_NEAR( 0.0f, end._weight, 1e-4f );
}

/** @brief [SequencePlaybackTest] `TweenComponent` 는 지금 값에서 끝값까지 옮기고, 끝나면 `_playOnFinish` 묶음을 잇는다 */
SW_TEST_CASE( SequencePlaybackTest, TweenComponentEasesAndChains )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lamp" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    PointLightComponent* pLight = pObject->addComponent<PointLightComponent>();
    TweenComponent*      pTween = pObject->addComponent<TweenComponent>();
    SW_REQUIRE_NOT_NULL( pLight );
    SW_REQUIRE_NOT_NULL( pTween );
    AnimatedValue value{};
    value._channelCount  = 1;
    value._arrChannel[0] = 2.0;
    SW_REQUIRE_TRUE( pLight->writeAnimatedValue( "_radius", value ) );
    value._arrChannel[0] = 0.0;
    (void)pLight->writeAnimatedValue( "_intensity", value ); // 기본값이 0 이면 바뀌지 않는다

    vector<TweenDesc>& listTween = test::ReflectedFieldRead::edit<vector<TweenDesc>>( *pTween, "_listTween" );
    TweenDesc          intro{};
    intro._path             = "PointLightComponent._radius";
    intro._to               = float4{ 10.0f, 0.0f, 0.0f, 0.0f };
    intro._timing._duration = Duration::fromSeconds( 1 );
    intro._timing._curve    = BlendCurve::Linear;
    intro._group            = hashed_string( "intro" );
    intro._playOnFinish     = hashed_string( "ramp" );
    listTween.push_back( intro );
    TweenDesc ramp{};
    ramp._path             = "PointLightComponent._intensity";
    ramp._to               = float4{ 8.0f, 0.0f, 0.0f, 0.0f };
    ramp._timing._duration = Duration::fromSeconds( 4 );
    ramp._timing._curve    = BlendCurve::Linear;
    ramp._group            = hashed_string( "ramp" );
    ramp._bAutoPlay        = false;
    listTween.push_back( ramp );
    uint32             finishedCount = 0;
    const Subscription finished      = pTween->registerFinished( OnTweenFinishedDelegate( [&finishedCount]( const TweenDesc& )
    { ++finishedCount; } ) );
    TweenDesc          blink{};
    blink._path             = "PointLightComponent._bUseTemperature";
    blink._to               = float4{ 1.0f, 0.0f, 0.0f, 0.0f };
    blink._timing._duration = Duration::fromSeconds( 8 );
    blink._timing._loopMode = LoopMode::Loop;
    pLight->setUseTemperature( false );

    manager.beginPlay();

    const auto step = [&manager, pTween]( float32 deltaSeconds )
    {
        TickContext context{ pTween->getOwner(), GameSeconds{ deltaSeconds } };
        pTween->onTick( context );
        manager.update( GameSeconds{ 0.0f } ); // 틱 뒤 큐를 비운다(시간은 흐르지 않는다)
    };
    const auto read = [pLight]( const utf8* pPath )
    {
        AnimatedValue current{};
        (void)pLight->readAnimatedValue( pPath, current ); // 못 읽으면 0 이라 부르는 쪽의 비교가 진다
        return static_cast<float32>( current._arrChannel[0] );
    };

    step( 0.5f );
    SW_EXPECT_NEAR( 6.0f, read( "_radius" ), 1e-3f );
    SW_EXPECT_NEAR( 0.0f, read( "_intensity" ), 1e-3f ); // 저절로 틀지 않는 ramp 는 아직 돌지 않는다
    step( 0.5f );
    SW_EXPECT_NEAR( 10.0f, read( "_radius" ), 1e-3f );
    SW_REQUIRE_EQUAL( 1u, finishedCount ); // intro 가 끝나 ramp 를 이었다
    step( 1.0f );
    SW_EXPECT_NEAR( 2.0f, read( "_intensity" ), 1e-3f );
    step( 4.0f );
    SW_EXPECT_NEAR( 8.0f, read( "_intensity" ), 1e-3f );
    SW_EXPECT_EQUAL( 2u, finishedCount );
    step( 1.0f );
    SW_EXPECT_EQUAL( 2u, finishedCount ); // 끝난 트윈은 목록에서 빠져 다시 알리지 않는다

    // 반복하는 bool 은 바퀴 가운데에서 켜진다
    TweenComponentTestAccess::play( *pTween, blink );
    step( 2.0f );
    SW_EXPECT_EQUAL( 0.0f, read( "_bUseTemperature" ) );
    step( 4.0f );
    SW_EXPECT_EQUAL( 1.0f, read( "_bUseTemperature" ) );
}

SW_TEST_FILE_END()
