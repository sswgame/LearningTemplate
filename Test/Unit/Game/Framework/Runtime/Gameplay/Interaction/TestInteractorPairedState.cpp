// InteractorPairedStateTest — 상호작용이 연 페어드 애니메이션: 하는 쪽의 상태 코덱이 상호작용 진행과 세션 진행을 싣고, 복원한 뒤 다음 틱들이 기록과 같다(nogpu).
#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Component/SkeletalAnimatorComponentTestAccess.h"
#include "Unit/Engine/World/Character/PairedAnimation/PairedAnimationSessionTestAccess.h"
#include "Unit/Engine/World/Character/PairedAnimation/PairedAnimationTestFixture.h"

SW_TEST_FILE_BEGIN( TestInteractorPairedState )

using namespace sw;

namespace
{
    struct InteractorPairedStateTestUtil
    {
        static constexpr float32 kDeltaSeconds = 0.05f;

        /** @brief 한 틱의 기록입니다. */
        struct Frame
        {
            float32 _holdProgress{ 0.0f };
            float32 _attackerTime{ 0.0f };
            float32 _victimTime{ 0.0f };
            float32 _anchorTime{ 0.0f };
        };

        /**
         * @brief 누른 채 한 프레임을 돕니다. 매니저 갱신(프레임 시스템 → 틱 → 틱 뒤) 뒤 애니메이션 평가 자리에서 두 애니메이터의 시각을 민다.
         * @details 이 매니저에는 애니메이션 단계(스켈레탈 메시)가 없어 평가를 손으로 흉내 낸다.
         */
        static void stepFrame( GameObjectManager& manager, InteractorComponent& interactor, SkeletalAnimatorComponent& attacker, SkeletalAnimatorComponent& victim )
        {
            interactor.setInput( true );
            manager.update( GameSeconds{ kDeltaSeconds } );
            for ( SkeletalAnimatorComponent* pAnimator : { &attacker, &victim } )
            {
                const AnimationPlayer& player = pAnimator->getGraphPlayer().getPlayer();
                if ( player.getCurrentPlayable() != nullptr )
                    (void)pAnimator->seekCurrentTime( MathUtil::min( player.getCurrentTime() + kDeltaSeconds, player.getCurrentPlayable()->getPlayLength() ) );
            }
        }

        /** @brief 재생 중인 세션입니다(이 테스트에는 하나뿐). 없으면 nullptr 입니다. */
        static const PairedAnimationSession* findPlayingSession( const GameObjectManager& manager )
        {
            const PairedAnimationSystem* pSystem = PairedAnimationSystem::find( manager );
            for ( uint32 index = 0; pSystem != nullptr && index < pSystem->getSessionCount(); ++index )
            {
                if ( pSystem->getSessionAt( index ).isPlaying() )
                    return &pSystem->getSessionAt( index );
            }
            return nullptr;
        }

        static Frame readFrame( const GameObjectManager& manager, const InteractorComponent& interactor, const SkeletalAnimatorComponent& attacker, const SkeletalAnimatorComponent& victim )
        {
            const PairedAnimationSession* pSession = findPlayingSession( manager );
            Frame                         frame{};
            frame._holdProgress = interactor.getSession().getStepProgress();
            frame._attackerTime = attacker.getGraphPlayer().getPlayer().getCurrentTime();
            frame._victimTime   = victim.getGraphPlayer().getPlayer().getCurrentTime();
            frame._anchorTime   = pSession != nullptr ? PairedAnimationSessionTestAccess::getTime( *pSession ) : -1.0f;
            return frame;
        }
    };
} // namespace

/**
 * @brief [InteractorPairedStateTest] 누르고 있기 상호작용이 연 페어드 애니메이션 도중 하는 쪽의 상태를 떠 돌려주면, 상호작용 진행과 세션이 뜬 자리에서 다시 서고 다음 6 틱이 기록과 같다
 * @details 기록은 뜬 뒤 6 틱을 더 돌고, 복원은 그 끝에서 뜬 바이트를 돌려준다. 세션은 시스템에서 빠지고 같은 길(`PairedAnimationSystem::resumeSession`)로 다시 선다.
 *          변이: 하는 쪽 코덱이 페어드 진행을 싣지 않으면 복원 뒤 재생 중 세션이 없어 앵커 시각이 -1 이고, 상호작용 진행을 싣지 않으면 누르고 있기 진행이 기록보다 앞선다.
 */
SW_TEST_CASE( InteractorPairedStateTest, SavedStateMidPairedInteractionContinuesInStep )
{
    using Util = InteractorPairedStateTestUtil;
    test::ScopedScratchDomain domain;
    (void)test::PairedAnimationTestFixture::writeAssets( domain );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "interact.pairedanim.xml" ), test::PairedAnimationTestFixture::kDefXML ).has_value() );
    const string pairedPath = test::ScopedScratchDomain::makeID( "interact.pairedanim.xml" ).str();

    GameObjectManager manager;
    GameObject&       hero = *manager.createGameObject( hashed_string( "Hero" ) );
    (void)hero.addComponent<SceneComponent>();
    SkeletalAnimatorComponent* pAttacker   = hero.addComponent<SkeletalAnimatorComponent>();
    InteractorComponent*       pInteractor = hero.addComponent<InteractorComponent>();
    GameObject*                pChest      = manager.createGameObject( hashed_string( "Chest" ) );
    pChest->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    SkeletalAnimatorComponent* pVictim = pChest->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pAttacker != nullptr && pVictim != nullptr && pInteractor != nullptr );
    test::PairedAnimationTestFixture::useAnimationSet( *pAttacker ); // 역할 클립은 셋의 이름이다
    test::PairedAnimationTestFixture::useAnimationSet( *pVictim );
    InteractionDef def;
    def._id           = hashed_string( "takedown" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode             = InteractionInputMode::Hold;
    step._duration         = Duration::fromSeconds( 10 );
    step._interactorRole   = hashed_string( "Attacker" );
    step._interactableRole = hashed_string( "Victim" );
    step._pairedAnimationPaths.push_back( pairedPath );
    def._steps.push_back( step );
    pChest->addComponent<InteractableComponent>()->setDefinition( def );
    manager.beginPlay();
    SkeletalAnimatorComponentTestAccess::waitForAnimationAssets( *pAttacker );
    SkeletalAnimatorComponentTestAccess::waitForAnimationAssets( *pVictim );

    for ( int32 tickIndex = 0; tickIndex < 6; ++tickIndex )
    {
        Util::stepFrame( manager, *pInteractor, *pAttacker, *pVictim );
    }
    SW_REQUIRE_TRUE( pInteractor->isInteracting() );
    SW_REQUIRE_NOT_NULL( Util::findPlayingSession( manager ) );
    Archive archive;
    StateIO::writeObject( *pInteractor, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    vector<Util::Frame> recordedList;
    for ( int32 tickIndex = 0; tickIndex < 6; ++tickIndex )
    {
        Util::stepFrame( manager, *pInteractor, *pAttacker, *pVictim );
        recordedList.push_back( Util::readFrame( manager, *pInteractor, *pAttacker, *pVictim ) );
    }

    ComponentStateCodec::restoreComponent( *pInteractor, std::move( bytes ) );
    SW_EXPECT_TRUE( pInteractor->getDeferredStateRestore().hasHeldBytes() == false );
    SW_REQUIRE_TRUE( pInteractor->isInteracting() );
    SW_REQUIRE_NOT_NULL( Util::findPlayingSession( manager ) );
    for ( const Util::Frame& recorded : recordedList )
    {
        Util::stepFrame( manager, *pInteractor, *pAttacker, *pVictim );
        const Util::Frame resumed = Util::readFrame( manager, *pInteractor, *pAttacker, *pVictim );
        SW_EXPECT_NEAR( recorded._holdProgress, resumed._holdProgress, 1e-5f );
        SW_EXPECT_NEAR( recorded._attackerTime, resumed._attackerTime, 1e-5f );
        SW_EXPECT_NEAR( recorded._victimTime, resumed._victimTime, 1e-5f );
        SW_EXPECT_NEAR( recorded._anchorTime, resumed._anchorTime, 1e-5f );
    }
    SW_EXPECT_TRUE( pInteractor->isInteracting() );
    manager.endPlay();
}

/**
 * @brief [InteractorPairedStateTest] 결함: 끝난 상호작용의 대상이 사라진 뒤(주운 물건) 뜬 상태를 돌려주면 정의를 못 찾아 `Interactor.SavedStateUnread` 경고를 냈다(inventory 시나리오의 세이브 · 로드).
 *        끝나고 이벤트도 꺼낸 세션은 정의 없이 읽혀 경고 없이 끝난 상태로 돌아온다.
 */
SW_TEST_CASE( InteractorPairedStateTest, FinishedInteractionWithAGoneTargetRestoresQuietly )
{
    GameObjectManager    manager;
    GameObject&          hero        = *manager.createGameObject( hashed_string( "Hero" ) );
    InteractorComponent* pInteractor = hero.addComponent<InteractorComponent>();
    (void)hero.addComponent<SceneComponent>();
    GameObject* pPickup = manager.createGameObject( hashed_string( "Pickup" ) );
    pPickup->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id           = hashed_string( "take" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode = InteractionInputMode::Press;
    def._steps.push_back( step );
    pPickup->addComponent<InteractableComponent>()->setDefinition( def );
    manager.beginPlay();

    pInteractor->setInput( true );
    manager.update( GameSeconds{ InteractorPairedStateTestUtil::kDeltaSeconds } );
    SW_REQUIRE_TRUE( pInteractor->getSession().getState() == InteractionSessionState::Completed );
    pInteractor->setInput( false );
    manager.destroyGameObject( pPickup );
    manager.update( GameSeconds{ InteractorPairedStateTestUtil::kDeltaSeconds } );
    SW_REQUIRE_TRUE( manager.findGameObjectByName( hashed_string( "Pickup" ) ) == nullptr );

    Archive archive;
    StateIO::writeObject( *pInteractor, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );
    ComponentStateCodec::restoreComponent( *pInteractor, std::move( bytes ) ); // 경고가 나면 선언 안 된 로그로 테스트가 진다
    SW_EXPECT_TRUE( pInteractor->getSession().getState() == InteractionSessionState::Completed );
    SW_EXPECT_TRUE( pInteractor->getSession().getDefinition() == nullptr );
    manager.endPlay();
}

SW_TEST_FILE_END()
