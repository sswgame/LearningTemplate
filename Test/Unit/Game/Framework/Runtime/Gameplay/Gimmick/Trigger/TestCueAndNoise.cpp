// GimmickSignalTest — 장치의 연출 신호가 큐 표의 연출을 걸고 이벤트도 내는지, 소리가 AI 자극 색인에 걸렸다 다음 프레임에 거둬지는지 본다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickCueEvent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/InfectedComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestCueAndNoise )

using namespace sw;

namespace
{
    /** @brief 받은 연출을 세는 창구입니다(프리팹 · 소리를 내지 않는다). */
    class RecordingCueSink final : public IAbilityCueSink
    {
    public:
        int32  _presentCount{ 0 };
        TagID  _lastTag{};
        float3 _lastPosition{};

        void presentCue( const GameObjectManager& manager, const AbilityCueDef& cueDef, const float3& position ) override
        {
            (void)manager;
            ++_presentCount;
            _lastTag      = cueDef._cueTag;
            _lastPosition = position;
        }
    };
} // namespace

/**
 * @brief [GimmickSignalTest] 연출 신호는 큐 표에 있으면 그 연출을 신호 자리 + 오프셋에 걸고, 표에 없으면 연출 없이 지나가며, 둘 다 "game" 채널 이벤트는 낸다
 */
SW_TEST_CASE( GimmickSignalTest, CuePresentsFromTheCueTableAndSendsTheEvent )
{
    AbilityCatalog catalog;
    AbilityCueDef  blastCue;
    blastCue._cueTag = "Explosion"_tag;
    blastCue._offset = float3{ 0.0f, 1.0f, 0.0f };
    SW_REQUIRE_TRUE( AbilityCatalogTestAccess::addCue( catalog, blastCue ).has_value() );
    RecordingCueSink         sink;
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<const AbilityCatalog>( &catalog ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<IAbilityCueSink>( &sink ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );

    int32              eventCount   = 0;
    const Subscription subscription = dispatcher.subscribe<GimmickCueEvent>( GameEventUtil::getChannel(), [&eventCount]( const GimmickCueEvent& )
    { ++eventCount; } );

    GameObjectManager manager;
    GameObject*       pBarrel = manager.createGameObject( hashed_string( "Barrel" ) );
    GimmickUtil::sendCue( *pBarrel, hashed_string( "Explosion" ), float3{ 2.0f, 0.0f, 0.0f }, 10.0f ); // 틱 밖이라 연출도 바로 건다
    SW_EXPECT_EQUAL( 1, eventCount );
    SW_EXPECT_EQUAL( 1, sink._presentCount );
    SW_EXPECT_TRUE( sink._lastTag == blastCue._cueTag );
    SW_EXPECT_NEAR( 2.0f, sink._lastPosition._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, sink._lastPosition._y, 1e-5f );

    (void)"Test.Cue.Unlisted"_tag; // 선언은 됐지만 큐 표에 없는 태그다 — 선언 안 된 이름은 태그 표가 오류로 거절한다(`DeclaredNameRegistry.Undeclared`)
    GimmickUtil::sendCue( *pBarrel, hashed_string( "Test.Cue.Unlisted" ), float3{}, 0.0f );
    SW_EXPECT_EQUAL( 2, eventCount );
    SW_EXPECT_EQUAL( 1, sink._presentCount );
}

/** @brief [GimmickSignalTest] 흔들림만 적은 큐도 큐다 — 크기 · 길이 · 반경을 읽는다. 길이 없는 흔들림은 오류를 남기고 넣지 않는다 */
SW_TEST_CASE( GimmickSignalTest, ShakeOnlyCueIsReadAndNeedsItsLength )
{
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityCue tag="Explosion" shake="0.2" shakeDuration="0.5" shakeRadius="20"/></AbilityCatalog>)", "GimmickSignalTest" ) );
    const AbilityCueDef* pCue = catalog.findCue( "Explosion"_tag );
    SW_REQUIRE_NOT_NULL( pCue );
    SW_EXPECT_NEAR( 0.2f, pCue->_shake, 1e-5f );
    SW_EXPECT_TRUE( pCue->_shakeDuration == Duration::fromSeconds( 0.5 ) );
    SW_EXPECT_NEAR( 20.0f, pCue->_shakeRadius, 1e-5f );

    SW_EXPECT_LOG( "AbilityCatalog.GameplayCueShakeWithoutTime" );
    AbilityCatalog broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<AbilityCatalog><AbilityCue tag="Explosion" shake="0.2"/><AbilityCue tag="Noise" sound="Any"/></AbilityCatalog>)", "GimmickSignalTest" ) );
    SW_EXPECT_EQUAL( 0u, broken.getCueCount() ); // 전부 아니면 없음: 맞는 큐(Noise)도 들어가지 않는다
}

/**
 * @brief [GimmickSignalTest] 소리 내기는 같은 오브젝트의 자극 원천에 반경을 걸어 다른 팀 감각의 질의에 잡히고, 연출 신호 "Noise" 를 내며, 다음 프레임 틱에서 거둬진다
 */
SW_TEST_CASE( GimmickSignalTest, NoiseReachesTheAIStimulusIndex )
{
    GameObjectManager manager;
    GameObject*       pFloor = manager.createGameObject( hashed_string( "SqueakyFloor" ) );
    pFloor->addComponent<SceneComponent>()->setLocalPosition( float3{ 15.0f, 0.0f, 0.0f } ); // 시야 상자(반 크기 10) 밖 — 소리로만 잡힌다
    SW_REQUIRE_NOT_NULL( pFloor->addComponent<AIStimulusSourceComponent>() );
    NoiseEmitterComponent* pEmitter = pFloor->addComponent<NoiseEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pEmitter );
    manager.beginPlay();

    vector<AIStimulus> listStimulus;
    vector<Component*> listKey;
    AbilityCatalog     catalog;
    AbilityCueDef      noiseCue;
    noiseCue._cueTag = "Noise"_tag;
    SW_REQUIRE_TRUE( AbilityCatalogTestAccess::addCue( catalog, noiseCue ).has_value() );
    RecordingCueSink    sink;
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<const AbilityCatalog>( &catalog ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<IAbilityCueSink>( &sink ) );
    game::ScopedGameScope scopedScope( scope );

    NoiseEmitterComponentTestAccess::emit( *pEmitter, 8.0f ); // 틱 밖이라 색인을 바로 고친다
    SW_EXPECT_EQUAL( 1, sink._presentCount );                 // 들리는 소리는 연출 신호 "Noise" 로 큐 표를 지난다
    SW_EXPECT_NEAR( 15.0f, sink._lastPosition._x, 1e-5f );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listStimulus.size() );
    SW_EXPECT_EQUAL( pFloor->getObjectID(), listStimulus[0].getID() );
    SW_EXPECT_NEAR( 8.0f, listStimulus[0].getNoiseRadius(), 1e-5f );

    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 다음 프레임 — 지난 소리를 거둔다
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
}

/** @brief [GimmickSignalTest] 틱 안에서 한 번 낸 소리를 틱 뒤 큐의 프레임 시스템 감각(감염체)도 듣고 다가온다 */
SW_TEST_CASE( GimmickSignalTest, OneShotNoiseFromATickReachesAFrameSystemListener )
{
    GameObjectManager manager;
    GameObject*       pMachine = manager.createGameObject( hashed_string( "Machine" ) );
    (void)pMachine->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pMachine->addComponent<AIStimulusSourceComponent>() );
    NoiseEmitterComponent* pEmitter = pMachine->addComponent<NoiseEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pEmitter );
    test::ReflectedFieldRead::write( *pEmitter, "_interval", Duration::fromSeconds( 0.5 ) );
    test::ReflectedFieldRead::write( *pEmitter, "_radius", 150.0f );
    // 시야 상자 밖(100 m)에 둔다 — 색인에 소리 반경이 서야만 잡힌다
    GameObject*     pListener = manager.createGameObject( hashed_string( "Listener" ) );
    SceneComponent* pScene    = pListener->addComponent<SceneComponent>();
    pScene->setLocalPosition( float3{ 100.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pListener->addComponent<InfectedComponent>() );

    AbilityCatalog catalog;
    AbilityCueDef  noiseCue;
    noiseCue._cueTag = "Noise"_tag;
    SW_REQUIRE_TRUE( AbilityCatalogTestAccess::addCue( catalog, noiseCue ).has_value() );
    RecordingCueSink         sink;
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<const AbilityCatalog>( &catalog ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<IAbilityCueSink>( &sink ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    manager.beginPlay();

    for ( int32 frame = 0; frame < 90; ++frame )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( pScene->getWorldPosition()._x < 99.0f );
}

SW_TEST_FILE_END()
