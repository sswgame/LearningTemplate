// PairedAnimationSessionTest — 세션 수명: 참가자가 계층에서 꺼지면(풀 반환) 세션이 "잃은 역할" 로 정해진 까닭(`ParticipantDeactivated`)과 알림 로그로 끝난다.
// 키 · 세이브 복원: 시작한 컴포넌트의 상태 코덱이 세션 진행을 싣고, 복원한 세션이 기록과 같은 시각으로 두 참가자를 잇는다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Animation/Component/MotionWarpingComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationComponent.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Character/PairedAnimation/PairedAnimationSessionTestAccess.h"
#include "Unit/Engine/World/Character/PairedAnimation/PairedAnimationTestFixture.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPairedAnimationSession )

using namespace sw;

namespace
{
    struct PairedAnimationStateTestUtil
    {
        static constexpr float32 kDeltaSeconds = 0.05f;
        // 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
        static constexpr const utf8* kSessionIDField  = "_sessionID";
        static constexpr const utf8* kStartRetryField = "_startRetryFrames";
        static constexpr const utf8* kClipTableField  = "_clipTable";
        static constexpr const utf8* kTrackMapField   = "_mapTrackToBone";
        static constexpr const utf8* kWarpWindowField = "_listWindow";

        /** @brief 두 참가자의 세션 클립 시각입니다(한 틱의 기록). */
        struct Frame
        {
            float32 _attackerTime{ 0.0f };
            float32 _victimTime{ 0.0f };
            float32 _anchorTime{ 0.0f };
        };

        /**
         * @brief 한 프레임을 돕니다. 프레임 시스템 단계(세션 갱신) 뒤 애니메이션 평가 자리에서 두 애니메이터의 시각을 @p deltaSeconds 만큼 민다.
         * @details 이 매니저에는 애니메이션 단계가 없어 평가를 손으로 흉내 낸다 — 시계를 멈추면(`update( 0 )`) 진행을 싣는지 볼 수 없다.
         */
        static void stepFrame( GameObjectManager& manager, SkeletalAnimatorComponent& attacker, SkeletalAnimatorComponent& victim )
        {
            PairedAnimationSystem* pSystem = PairedAnimationSystem::find( manager );
            SW_REQUIRE_NOT_NULL( pSystem );
            pSystem->runMain( manager, GameSeconds{ kDeltaSeconds } );
            for ( SkeletalAnimatorComponent* pAnimator : { &attacker, &victim } )
            {
                const AnimationPlayer& player = pAnimator->getGraphPlayer().getPlayer();
                if ( player.getCurrentPlayable() != nullptr )
                    (void)pAnimator->seekCurrentTime( MathUtil::min( player.getCurrentTime() + kDeltaSeconds, player.getCurrentPlayable()->getPlayLength() ) );
            }
        }

        static Frame readFrame( const PairedAnimationComponent& paired, const SkeletalAnimatorComponent& attacker, const SkeletalAnimatorComponent& victim )
        {
            PairedAnimationSystem*        pSystem  = PairedAnimationSystem::find( *paired.getOwner().getManager() );
            const PairedAnimationSession* pSession = pSystem != nullptr ? pSystem->findSession( test::ReflectedFieldRead::read<uint32>( paired, kSessionIDField ) ) : nullptr;
            Frame                         frame{};
            frame._attackerTime = attacker.getGraphPlayer().getPlayer().getCurrentTime();
            frame._victimTime   = victim.getGraphPlayer().getPlayer().getCurrentTime();
            frame._anchorTime   = pSession != nullptr ? PairedAnimationSessionTestAccess::getTime( *pSession ) : -1.0f;
            return frame;
        }
    };
} // namespace

/**
 * @brief [PairedAnimationSessionTest] 켜진 채로는 세션이 이어지고, 필수 참가자를 끄면 `ParticipantDeactivated` 로 중단된다 — 예전에는 시계가 멈춰 시각 어긋남(오용 ERROR)으로 끝났다
 * @details 변이: `loseVanishedRoles` 의 꺼짐 판정을 빼면 시계를 멈춘 이 틀에서는 세션이 계속 재생돼 둘째 단언이 진다.
 */
SW_TEST_CASE( PairedAnimationSessionTest, DeactivatedParticipantEndsTheSession )
{
    test::PairedAnimationTestFixture fixture;
    fixture.update();
    fixture.update();
    SW_REQUIRE_TRUE( fixture.getSession().isPlaying() ); // 대조: 켜진 채로는 이어진다
    SW_EXPECT_TRUE( fixture.getSession().getAbortReason() == PairedAnimationAbortReason::None );

    fixture.getVictim().getOwner().setActive( false );
    fixture.update();
    SW_EXPECT_FALSE( fixture.getSession().isPlaying() );
    SW_EXPECT_TRUE( fixture.getSession().getState() == RunState::Failed );
    SW_EXPECT_TRUE( fixture.getSession().getAbortReason() == PairedAnimationAbortReason::ParticipantDeactivated );
}

/**
 * @brief [PairedAnimationSessionTest] 끝난 틱에 같은 클립으로 다시 시작한 앵커의 시각은 새로 들어오는 슬롯에서 읽는다 — 예전에는 앞 세션의 끝난 클립을 읽어 다른 역할이 어긋났다며 중단하고, 재시작마다 되풀이됐다
 */
SW_TEST_CASE( PairedAnimationSessionTest, RestartOnTheSameClipReadsTheIncomingSlot )
{
    test::PairedAnimationTestFixture fixture;
    const Duration                   exitBlend  = Duration::fromMilliseconds( 200 );
    const Duration                   enterBlend = Duration::fromMilliseconds( 100 );
    // 앞 세션의 끝(0.9 초) → 종료 상태로 넘어가는 중 → 새 세션의 같은 클립: 현재 슬롯에 옛 클립이, 다음 슬롯에 새 클립이 있다
    SW_REQUIRE_TRUE( fixture.getAttacker().seekCurrentTime( 0.9f ) );
    SW_REQUIRE_TRUE( fixture.getAttacker().crossfade( hashed_string( "idle" ), LoopMode::Loop, exitBlend ) );
    SW_REQUIRE_TRUE( fixture.getAttacker().crossfade( hashed_string( "attacker" ), LoopMode::Once, enterBlend ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.getSession().isPlaying() );
    SW_EXPECT_NEAR( 0.0f, PairedAnimationSessionTestAccess::getTime( fixture.getSession() ), 1.0e-4f );
}

/** @brief [PairedAnimationSessionTest] 번호 0("없음")과 최댓값(다음 번호가 0 으로 넘친다)을 든 스냅샷은 복원하지 않는다 */
SW_TEST_CASE( PairedAnimationSessionTest, SnapshotWithoutUsableSessionIDIsRefused )
{
    SW_EXPECT_LOG( "PairedAnimation.PairedAnimationSnapshotNo" );
    test::PairedAnimationTestFixture           fixture;
    PairedAnimationSystem&                     system = PairedAnimationSystem::getOrCreate( fixture.getManager() );
    const shared_ptr<const PairedAnimationDef> def    = make_shared<PairedAnimationDef>();
    for ( const uint32 sessionID : { 0u, UINT32_MAX } )
    {
        PairedAnimationSessionSnapshot snapshot;
        snapshot._sessionID = sessionID;
        SW_EXPECT_TRUE( system.restoreSession( fixture.getManager(), def, {}, snapshot ) == PairedAnimationStartResult::InvalidSnapshot );
    }
}

/** @brief [PairedAnimationSessionTest] 다시 시작한 컴포넌트는 앞 실행에서 센 시작 재시도 횟수를 잇지 않는다 */
SW_TEST_CASE( PairedAnimationSessionTest, BeginPlayClearsStartRetryCount )
{
    GameObjectManager         manager;
    PairedAnimationComponent* pPaired = manager.createGameObject( hashed_string( "Attacker" ) )->addComponent<PairedAnimationComponent>();
    SW_REQUIRE_NOT_NULL( pPaired );
    test::ReflectedFieldRead::write( *pPaired, PairedAnimationStateTestUtil::kStartRetryField, uint16{ 5 } );
    manager.mergePendingAdds();
    manager.beginPlay();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( test::ReflectedFieldRead::read<uint16>( *pPaired, PairedAnimationStateTestUtil::kStartRetryField ) ) );
    manager.endPlay();
}

/**
 * @brief [PairedAnimationSessionTest] 부른 쪽의 중단은 `Requested` 로 끝난다 — 까닭이 끝난 길마다 갈린다
 */
SW_TEST_CASE( PairedAnimationSessionTest, RequestedAbortHasItsOwnReason )
{
    test::PairedAnimationTestFixture fixture;
    fixture.update();
    fixture.getSession().abort( fixture.getManager() );
    SW_EXPECT_TRUE( fixture.getSession().getState() == RunState::Failed );
    SW_EXPECT_TRUE( fixture.getSession().getAbortReason() == PairedAnimationAbortReason::Requested );
}

/**
 * @brief [PairedAnimationSessionTest] 역할 이름으로 재생 중인지 묻는다 — 들어온 역할은 재생 중이고, 없는 역할과 세션이 끝난 뒤의 역할은 아니다
 */
SW_TEST_CASE( PairedAnimationSessionTest, RolePlayingAnswersByRoleName )
{
    test::PairedAnimationTestFixture fixture;
    fixture.update();
    SW_REQUIRE_TRUE( fixture.getSession().isPlaying() );
    SW_EXPECT_TRUE( fixture.getSession().isRolePlaying( hashed_string( "Attacker" ) ) );
    SW_EXPECT_TRUE( fixture.getSession().isRolePlaying( hashed_string( "Victim" ) ) );
    SW_EXPECT_FALSE( fixture.getSession().isRolePlaying( hashed_string( "Bystander" ) ) ); // 묻는 함수다 — 없는 역할은 오류가 아니라 "아님"

    fixture.getSession().abort( fixture.getManager() );
    SW_EXPECT_FALSE( fixture.getSession().isRolePlaying( hashed_string( "Attacker" ) ) );
    SW_EXPECT_FALSE( fixture.getSession().isRolePlaying( hashed_string( "Victim" ) ) );
}

/**
 * @brief [PairedAnimationSessionTest] 세션 도중 뜬 컴포넌트 상태를 돌려주면 세션이 뜬 시각에서 다시 서고, 다음 틱들의 두 참가자 클립 시각 · 앵커 시각이 기록과 같다
 * @details 기록은 뜬 뒤 6 틱을 더 돌고(앵커 0.3 → 0.6 초), 복원은 그 끝(0.6 초)에서 뜬 바이트를 돌려준다. 세션은 중단 없이 목록에서 빠지고 뜬 시각(평가 뒤 0.3 초)으로 다시 선다.
 *          변이: `captureResumeSnapshot` 이 지난 갱신이 읽은 시각(0.25 초)을 실으면 첫 비교가 한 틱 어긋나고, 코덱이 진행을 싣지 않으면 복원 뒤 세션이 없다.
 */
SW_TEST_CASE( PairedAnimationSessionTest, SavedStateMidSessionContinuesBothRolesInStep )
{
    using Util = PairedAnimationStateTestUtil;
    test::ScopedScratchDomain                  domain;
    const shared_ptr<const PairedAnimationDef> def = test::PairedAnimationTestFixture::writeAssets( domain );
    GameObjectManager                          manager;
    GameObject*                                pAttackerObject = manager.createGameObject( hashed_string( "Attacker" ) );
    GameObject*                                pVictimObject   = manager.createGameObject( hashed_string( "Victim" ) );
    SkeletalAnimatorComponent*                 pAttacker       = pAttackerObject->addComponent<SkeletalAnimatorComponent>();
    SkeletalAnimatorComponent*                 pVictim         = pVictimObject->addComponent<SkeletalAnimatorComponent>();
    PairedAnimationComponent*                  pPaired         = pAttackerObject->addComponent<PairedAnimationComponent>();
    SW_REQUIRE_TRUE( pAttacker != nullptr && pVictim != nullptr && pPaired != nullptr );
    test::PairedAnimationTestFixture::useAnimationSet( *pAttacker ); // 역할 클립은 셋의 이름이다
    test::PairedAnimationTestFixture::useAnimationSet( *pVictim );
    pPaired->setPairedAnimationDef( def );
    pPaired->setRole( "Attacker" );
    manager.mergePendingAdds();
    manager.beginPlay();
    const vector<PairedAnimationBinding> listOther{
        PairedAnimationBinding{ hashed_string( "Victim" ), TComponentHandle<SkeletalAnimatorComponent>{ pVictim } }
    };
    SW_REQUIRE_TRUE( pPaired->startSession( listOther ) == PairedAnimationStartResult::Started );
    for ( int32 tickIndex = 0; tickIndex < 6; ++tickIndex )
    {
        Util::stepFrame( manager, *pAttacker, *pVictim );
    }
    Archive archive;
    StateIO::writeObject( *pPaired, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    vector<Util::Frame> listRecorded;
    for ( int32 tickIndex = 0; tickIndex < 6; ++tickIndex )
    {
        Util::stepFrame( manager, *pAttacker, *pVictim );
        listRecorded.push_back( Util::readFrame( *pPaired, *pAttacker, *pVictim ) );
    }
    SW_REQUIRE_TRUE( pPaired->getSessionState() == RunState::Running );

    ComponentStateCodec::restoreComponent( *pPaired, std::move( bytes ) );
    SW_REQUIRE_TRUE( pPaired->getSessionState() == RunState::Running );
    SW_EXPECT_TRUE( pPaired->getDeferredStateRestore().hasHeldBytes() == false );
    SW_EXPECT_NEAR( 0.3f, pAttacker->getGraphPlayer().getPlayer().getCurrentTime(), 1e-4f ); // 뜬 시각(평가 뒤)으로 되감겼다
    SW_EXPECT_NEAR( 0.3f, pVictim->getGraphPlayer().getPlayer().getCurrentTime(), 1e-4f );
    for ( const Util::Frame& recorded : listRecorded )
    {
        Util::stepFrame( manager, *pAttacker, *pVictim );
        const Util::Frame resumed = Util::readFrame( *pPaired, *pAttacker, *pVictim );
        SW_EXPECT_NEAR( recorded._attackerTime, resumed._attackerTime, 1e-5f );
        SW_EXPECT_NEAR( recorded._victimTime, resumed._victimTime, 1e-5f );
        SW_EXPECT_NEAR( recorded._anchorTime, resumed._anchorTime, 1e-5f );
    }
    SW_EXPECT_TRUE( pPaired->getSessionState() == RunState::Running );
    manager.endPlay();
}

/** @brief [MotionWarpingTest] 워프 창은 애니메이터가 바로 재생하는 클립에서만 열린다 — 블렌드 스페이스 표본처럼 재생 슬롯에 없는 클립의 창은 영영 맞지 않으므로 오류로 거절한다 */
SW_TEST_CASE( MotionWarpingTest, WindowOpensOnlyOnDirectlyPlayedClip )
{
    SW_EXPECT_LOG( "MotionWarping.WindowNotOnPlayedClip" );
    test::PairedAnimationTestFixture fixture;
    SkeletalAnimatorComponent&       attacker = fixture.getAttacker();
    MotionWarpingComponent*          pWarping = attacker.getOwner().addComponent<MotionWarpingComponent>();
    SW_REQUIRE_NOT_NULL( pWarping );
    fixture.getManager().mergePendingAdds();
    const AnimationPlayer&    player   = attacker.getGraphPlayer().getPlayer();
    const IAnimationPlayable* pPlaying = player.getNextPlayable() != nullptr ? player.getNextPlayable() : player.getCurrentPlayable();
    SW_REQUIRE_NOT_NULL( pPlaying );

    MotionWarpingComponent::WarpWindow window{};
    window._target  = hashed_string( "Target" );
    window._pClip   = pPlaying;
    window._endTime = 0.5f;
    SW_EXPECT_TRUE( pWarping->beginWindow( window ) );

    const test::TestPlayable sampleClip( 1.0f, LoopMode::Loop ); // 블렌드 스페이스 표본 클립 자리(재생 슬롯에 없다)
    window._pClip = &sampleClip;
    SW_EXPECT_FALSE( pWarping->beginWindow( window ) );
    const vector<MotionWarpingComponent::WarpWindow>& listWindow =
        test::ReflectedFieldRead::readReference<vector<MotionWarpingComponent::WarpWindow>>( *pWarping, PairedAnimationStateTestUtil::kWarpWindowField );
    SW_EXPECT_EQUAL( size_t{ 1 }, listWindow.size() );
}

/**
 * @brief [PairedAnimationSessionTest] 애니메이터의 클립 이름은 셋의 이름뿐이다 — 경로 모양 이름(`/`)이 셋을 건너 파일을 읽지 않고, 파일은 `preloadClipFile` 로만 읽는다
 * @details 결함: 이름에 `/` 가 있으면 경로로 보고 파일을 읽어, 셋 이름과 경로가 글 모양 하나로 갈렸다. 변이: 그 갈래를 되살리면 첫 단언이 진다.
 */
SW_TEST_CASE( PairedAnimationSessionTest, AnimatorClipNamesAreSetNamesOnly )
{
    test::ScopedScratchDomain domain;
    (void)test::PairedAnimationTestFixture::writeAssets( domain );
    GameObjectManager          manager;
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Body" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pAnimator != nullptr );
    const hashed_string pathName( test::ScopedScratchDomain::makeID( "paired/attacker" ).view() );
    SW_EXPECT_FALSE( pAnimator->preloadClip( pathName ) ); // 셋이 없다
    SW_EXPECT_TRUE( pAnimator->preloadClipFile( hashed_string( "preview" ), test::ScopedScratchDomain::makeID( "paired/attacker.animclip" ) ) );
    SW_EXPECT_TRUE( pAnimator->getClipTable().findClip( hashed_string( "preview" ) ) != nullptr );
    test::PairedAnimationTestFixture::useAnimationSet( *pAnimator );
    SW_EXPECT_TRUE( pAnimator->preloadClip( hashed_string( "victim" ) ) );
}

/** @brief [PairedAnimationSessionTest] 같은 이름에 클립 파일을 다시 걸면 클립 주소를 키로 하는 트랙 → 본 표를 버린다 */
SW_TEST_CASE( PairedAnimationSessionTest, ReplacingAClipFileDropsTheTrackMaps )
{
    using TrackMap = unordered_map<const AnimationClip*, vector<optional<uint32>>>;
    test::ScopedScratchDomain domain;
    (void)test::PairedAnimationTestFixture::writeAssets( domain );
    GameObjectManager          manager;
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Body" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_NOT_NULL( pAnimator );
    SW_REQUIRE_TRUE( pAnimator->preloadClipFile( hashed_string( "preview" ), test::ScopedScratchDomain::makeID( "paired/attacker.animclip" ) ) );
    AnimationClipTable& clipTable      = test::ReflectedFieldRead::edit<AnimationClipTable>( *pAnimator, PairedAnimationStateTestUtil::kClipTableField );
    TrackMap&           mapTrackToBone = test::ReflectedFieldRead::edit<TrackMap>( clipTable, PairedAnimationStateTestUtil::kTrackMapField );
    mapTrackToBone[pAnimator->getClipTable().findClip( hashed_string( "preview" ) )] = {};
    SW_REQUIRE_TRUE( pAnimator->preloadClipFile( hashed_string( "preview" ), test::ScopedScratchDomain::makeID( "paired/victim.animclip" ) ) );
    SW_EXPECT_TRUE( mapTrackToBone.empty() );
}

/**
 * @brief [PairedAnimationSessionTest] 코드가 건 클립은 셋을 다시 걸어도 같은 이름의 셋 클립을 이긴다 — 시작의 비동기 요청도 그 이름을 셋에서 읽지 않는다(`contains`)
 * @details 결함: 비동기 요청이 셋 표만 보아, 셋을 바꾼 뒤 시작하면 코드가 건 클립 대신 셋의 파일을 읽어 표에 먼저 넣었다. 변이: `contains` 에서 코드가 건 표를 빼면 셋째 단언이 진다.
 */
SW_TEST_CASE( PairedAnimationSessionTest, RuntimeClipOutlivesTheAnimationSet )
{
    test::ScopedScratchDomain domain;
    (void)test::PairedAnimationTestFixture::writeAssets( domain );
    GameObjectManager          manager;
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Body" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_NOT_NULL( pAnimator );
    const hashed_string                 name( "victim" ); // 셋에도 있는 이름
    const shared_ptr<const AnimationClip> clip = sw::make_shared<AnimationClip>();
    pAnimator->setClip( name, clip );
    test::PairedAnimationTestFixture::useAnimationSet( *pAnimator );
    SW_EXPECT_TRUE( pAnimator->getClipTable().findClip( name ) == nullptr ); // 셋에서 읽은 표는 비웠다
    SW_REQUIRE_FALSE( pAnimator->getClipTable().makeClipPath( name ).empty() );
    SW_EXPECT_TRUE( pAnimator->getClipTable().contains( name ) );
    SW_EXPECT_TRUE( pAnimator->preloadClip( name ) );
    SW_EXPECT_TRUE( pAnimator->getClipTable().findClip( name ) == clip.get() );
}

SW_TEST_FILE_END()
