// 상호작용 진단 — 시작할 수 없는 까닭(사유별)과 정의의 효과 칸(시작 · 완료 · 취소)을 데이터에서 읽는다(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestInteractionBlockReason )

using namespace sw;

namespace
{
    /** @struct InteractableComponentTestAccess @brief `InteractableComponent` 의 비공개 값을 테스트에 엽니다. */
    struct InteractableComponentTestAccess
    {
        static constexpr const utf8* kCooldownLeftField = "_cooldownLeft";

        static float32 getCooldownRemaining( const InteractableComponent& self ) { return test::ReflectedFieldRead::readReference<Countdown>( self, kCooldownLeftField ).getRemaining(); }
    };
} // namespace

/** @brief [InteractionBlockReasonTest] 까닭은 정의 · 꺼짐 · 필수 태그 · 금지 태그 순으로 첫 것이고, 모두 맞으면 None(= isAvailableFor) */
SW_TEST_CASE( InteractionBlockReasonTest, ReasonsComeInOrder )
{
    GameObjectManager      manager;
    GameObject&            lever  = *manager.createGameObject( hashed_string( "Lever" ) );
    GameObject&            player = *manager.createGameObject( hashed_string( "Player" ) );
    InteractableComponent* pUse   = lever.addComponent<InteractableComponent>();
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::NoDefinition );

    InteractionDef def;
    def._id = hashed_string( "pull" );
    def._requiredTags.addTag( "Test.Has.Gloves"_tag );
    def._forbiddenTags.addTag( "Test.State.Stunned"_tag );
    pUse->setDefinition( def );
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::MissingRequiredTag );
    player.addTag( "Test.Has.Gloves"_tag );
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::None );
    SW_EXPECT_TRUE( pUse->isAvailableFor( player ) );
    player.addTag( "Test.State.Stunned"_tag );
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::ForbiddenTag );
    pUse->setEnabled( false );
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::Disabled );
}

/** @brief [InteractionBlockReasonTest] 정의의 효과 칸은 XML 속성으로 읽고, 시작 효과는 기본으로 끝에 지운다(endStartEffect) */
SW_TEST_CASE( InteractionBlockReasonTest, EffectPropertiesReadFromData )
{
    InteractionCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<Interactions>
  <Interaction id="channel" mode="Hold" duration="2" startEffect="GE_Channel" completeEffect="GE_Blessing" cancelEffect="GE_Drained"/>
  <Interaction id="keep" mode="Press" startEffect="GE_Mark" endStartEffect="false"/>
</Interactions>)",
                                                   "InteractionBlockReasonTest" ) );
    const InteractionDef* pChannel = catalog.findInteraction( hashed_string( "channel" ) );
    SW_REQUIRE_TRUE( pChannel != nullptr );
    SW_EXPECT_TRUE( pChannel->_startEffect == hashed_string( "GE_Channel" ) );
    SW_EXPECT_TRUE( pChannel->_completeEffect == hashed_string( "GE_Blessing" ) );
    SW_EXPECT_TRUE( pChannel->_cancelEffect == hashed_string( "GE_Drained" ) );
    SW_EXPECT_TRUE( pChannel->_bEndStartEffect == SW_TRUE );
    const InteractionDef* pKeep = catalog.findInteraction( hashed_string( "keep" ) );
    SW_REQUIRE_TRUE( pKeep != nullptr );
    SW_EXPECT_TRUE( pKeep->_bEndStartEffect == SW_FALSE );
}

/** @brief [InteractionBlockReasonTest] 단계가 시작할 페어드 애니메이션은 미리 읽기 목록에 든다 — 빼면 상호작용하는 순간 게임 스레드가 정의를 읽는다 */
SW_TEST_CASE( InteractionBlockReasonTest, PairedAnimationsAreCollectedForPreload )
{
    InteractionCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<Interactions>
  <Interaction id="takedown" pairedAnimation="a/front.pairedanim.xml;a/back.pairedanim.xml" interactorRole="Attacker" interactableRole="Victim"/>
  <Interaction id="open"/>
</Interactions>)",
                                                   "InteractionBlockReasonTest" ) );
    vector<string> listPath;
    catalog.collectReferencedAssetPaths( listPath );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "a/front.pairedanim.xml" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "a/back.pairedanim.xml" ), listPath[1] );
}

/** @brief [InteractionBlockReasonTest] 내려가 있던 시간은 따라잡기 인터페이스로 쿨다운에서 흘러간다 — 인터페이스를 내보내지 않으면 첫 단언이 진다 */
SW_TEST_CASE( InteractionBlockReasonTest, CatchUpDrainsTheCooldown )
{
    GameObjectManager      manager;
    GameObject&            lever  = *manager.createGameObject( hashed_string( "Lever" ) );
    GameObject&            player = *manager.createGameObject( hashed_string( "Player" ) );
    InteractableComponent* pUse   = lever.addComponent<InteractableComponent>();
    InteractionDef         def;
    def._id       = hashed_string( "pull" );
    def._cooldown = Duration::fromSeconds( 5 );
    pUse->setDefinition( def );
    manager.mergePendingAdds();
    manager.beginPlay();
    pUse->completeInteraction( player );

    vector<ITimeCatchUp*> listTarget;
    lever.findInterfaces<ITimeCatchUp>( listTarget );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listTarget.size() );
    listTarget[0]->catchUpTime( GameSeconds{ 3.0f } );
    SW_EXPECT_NEAR( 2.0f, InteractableComponentTestAccess::getCooldownRemaining( *pUse ), 1e-4f );
    listTarget[0]->catchUpTime( GameSeconds{ 3.0f } );
    SW_EXPECT_TRUE( pUse->findBlockReason( player ) == InteractionBlockReason::None );
}

SW_TEST_FILE_END()
