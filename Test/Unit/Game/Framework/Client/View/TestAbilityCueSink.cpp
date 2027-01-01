// AbilityCueSinkTest — 클라이언트의 어빌리티 큐 창구가 항목 종류마다 연출을 내고, 이펙트가 풀리면 묶음 전체(이어진 큐 · 기다리는 항목 포함)를 멈추며,
// 지연 · 수명 · 조건 · 확률 · 품질 · 표면 · 소켓 · 붙임을 항목마다 지키는지 본다(nogpu).
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스(`AssetPaths`)를 직접 쓴다
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/CameraShakeChannel.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/Platform/Input/RecordingPadBackend.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestAbilityCueSink )

using namespace sw;

namespace
{
    constexpr ActiveEffectHandle kEffect{ 7 }; ///< 풀리는 이펙트의 핸들. 묶음의 열쇠라 값은 무엇이든 된다

    /** @brief 카탈로그 글 하나로 큐를 내고 멈추는 씬입니다. 소리 창구와 실제 시간은 테스트의 것이다. */
    class CueTestScene
    {
    public:
        static constexpr float32 kFrame = test::PhysicsTestBodies::kFrame;
        static constexpr float3  kCuePosition{ 0.0f, 0.5f, 0.0f };

        RecordingSoundPlayer   _soundPlayer;
        GameTimeScaleSubsystem _timeScale;
        SubsystemCollection    _scope;
        game::ScopedGameScope  _scopedScope;
        AbilityCatalog         _catalog;
        GameObjectManager      _manager;
        GameObject*            _pOwner;
        IAbilityCueSink*       _pSink;

    public:
        explicit CueTestScene( string_view catalogXML )
            : _soundPlayer{}
            , _timeScale{}
            , _scope{}
            , _scopedScope{ _scope }
            , _catalog{}
            , _manager{}
            , _pOwner{ nullptr }
            , _pSink{ GameInstanceSubsystem::findSubsystem<IAbilityCueSink>() }
        {
            _timeScale.setUnscaledDeltaTime( RealSeconds{ kFrame } );
            SW_REQUIRE_NOT_NULL( _pSink );
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_timeScale ) );
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( catalogXML, "AbilityCueSinkTest" ) );
            _pOwner = _manager.createGameObject( hashed_string( "Caster" ) );
            SW_REQUIRE_NOT_NULL( _pOwner );
        }

        /** @brief 큐 @p cueTag 를 냅니다. @p effect 가 유효하면 걸린 이펙트의 큐이고 `stop` 이 멈춥니다. */
        void present( TagID cueTag, ActiveEffectHandle effect = {} )
        {
            const AbilityCueDef* const pCue = _catalog.findCue( cueTag );
            SW_REQUIRE_NOT_NULL( pCue );
            _pSink->presentCue( _manager, *pCue, AbilityCueTarget{ _pOwner->getHandle(), kCuePosition, effect } );
        }

        /** @brief 이펙트 `kEffect` 가 풀린 것처럼 큐 @p cueTag 를 멈춥니다. */
        void stop( TagID cueTag )
        {
            const AbilityCueDef* const pCue = _catalog.findCue( cueTag );
            SW_REQUIRE_NOT_NULL( pCue );
            _pSink->stopCue( _manager, *pCue, AbilityCueTarget{ _pOwner->getHandle(), kCuePosition, kEffect } );
        }

        /** @brief @p frameCount 프레임을 흘립니다. */
        void advance( uint32 frameCount ) { test::PhysicsTestBodies::runFrames( _manager, frameCount ); }

        /** @brief 형식 T 의 컴포넌트를 단 살아 있는 오브젝트들입니다. */
        template <typename T>
        vector<T*> collect()
        {
            vector<GameObject*> listObject;
            vector<T*>          listComponent;
            _manager.getAllGameObjects( SceneIterationTestAccess::getKey(), listObject );
            for ( const GameObject* pObject : listObject )
            {
                GameObject* const pAlive     = _manager.resolveGameObject( pObject->getHandle() ); // 지우기를 기다리는 것은 뺀다
                T* const          pComponent = pAlive != nullptr ? pAlive->getComponent<T>() : nullptr;
                if ( pComponent != nullptr )
                    listComponent.push_back( pComponent );
            }
            return listComponent;
        }
    };

    struct AbilityCueSinkTestUtil
    {
        static constexpr const utf8* kMarkPrefabXML =
            R"(<Prefab formatVersion="0" name="Mark"><GameObject _schemaVersion="0" _name="Mark" _bActive="true"><_listComponent><DecalComponent _localID="1" /></_listComponent></GameObject></Prefab>)";
        static constexpr const utf8* kSocketXML = R"(<SocketSet><Socket name="hand" translation="2 0 0" type="Attach"/></SocketSet>)";

        /** @brief 윗면이 y = 0 인 돌 상자 땅을 원점에 둡니다. 층은 땅 질의가 보는 Static 입니다. */
        static void addStoneGround( GameObjectManager& manager )
        {
            RigidBodyComponent* const pGround = test::PhysicsTestBodies::addBox( manager, "Ground", float3{ 0.0f, -1.0f, 0.0f }, float3{ 5.0f, 1.0f, 5.0f }, PhysicsBodyType::Static );
            SW_REQUIRE_NOT_NULL( pGround );
            PhysicsShapeDesc3D shape = pGround->getShapes()[0];
            shape._material          = hashed_string( "Stone" );
            pGround->setShape( shape );
            pGround->setLayer( hashed_string( "Static" ) );
        }
    };
} // namespace

/** @brief [AbilityCueSinkTest] 빈 큐는 아무것도 스폰하지 않고 씬의 오브젝트는 그대로다 */
SW_TEST_CASE( AbilityCueSinkTest, EmptyCueSpawnsNothing )
{
    IAbilityCueSink* const pSink = GameInstanceSubsystem::findSubsystem<IAbilityCueSink>();
    SW_REQUIRE_NOT_NULL( pSink );
    GameObjectManager manager;
    (void)manager.createGameObject( hashed_string( "Caster" ) );
    manager.beginPlay();
    vector<GameObject*> listObject;
    manager.getAllGameObjects( SceneIterationTestAccess::getKey(), listObject );
    const size_t  countBefore = listObject.size();
    AbilityCueDef cue;
    cue._cueTag = "AbilityCueSinkTest.Empty"_tag;
    pSink->presentCue( manager, cue, AbilityCueTarget{ GameObjectHandle{}, float3{ 1.0f, 2.0f, 3.0f }, ActiveEffectHandle{} } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.getAllGameObjects( SceneIterationTestAccess::getKey(), listObject );
    SW_EXPECT_EQUAL( countBefore, listObject.size() );
}

/** @brief [AbilityCueSinkTest] 코드가 만든 흔들림 항목은 큐 자리에서 준 크기 · 길이 · 반경으로 흔들림을 한 번 요청하고, 던지고 잊는 큐는 멈춤을 요청하지 않는다 */
SW_TEST_CASE( AbilityCueSinkTest, ShakeCueRequestsCameraShake )
{
    IAbilityCueSink* const pSink = GameInstanceSubsystem::findSubsystem<IAbilityCueSink>();
    SW_REQUIRE_NOT_NULL( pSink );
    GameObjectManager  manager;
    CameraShakeRequest last;
    int32              shakeCount   = 0;
    const Subscription subscription = manager.getCameraRegistry().getShakeChannel().add( SW_DELEGATE_LAMBDA( CameraShakeRequestDelegate, [&]( const CameraShakeRequest& request )
    {
        last = request;
        ++shakeCount;
    } ) );
    AbilityCueDef cue;
    cue._cueTag = "AbilityCueSinkTest.Shake"_tag;
    cue._listItem.push_back( AbilityCueItemDef::makeCameraShake( 0.2f, Duration::fromSeconds( 0.4 ), 15.0f ) );
    pSink->presentCue( manager, cue, AbilityCueTarget{ GameObjectHandle{}, float3{ 1.0f, 2.0f, 3.0f }, ActiveEffectHandle{} } );
    SW_REQUIRE_EQUAL( 1, shakeCount );
    SW_EXPECT_FALSE( last._bStop );
    SW_EXPECT_NEAR( 2.0f, last._origin._y, 1e-5f );
    SW_EXPECT_NEAR( 0.2f, last._amplitude, 1e-5f );
    SW_EXPECT_NEAR( 0.4, last._duration.toSeconds(), 1e-5 );
    SW_EXPECT_NEAR( 15.0f, last._falloffRadius, 1e-5f );
}

/** @brief [AbilityCueSinkTest] 큐 하나가 항목 종류 열을 모두 내고(이어진 큐 포함), 이펙트가 풀리면 남김없이 멈춘다 */
SW_TEST_CASE( AbilityCueSinkTest, EveryItemTypePlaysAndStopsWithItsEffect )
{
    const TagID                     allTag = "AbilityCueSinkTest.All"_tag;
    const TagID                     linked = "AbilityCueSinkTest.Linked"_tag;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mark.prefab.xml" ), AbilityCueSinkTestUtil::kMarkPrefabXML ).has_value() );
    const string                              markPath = test::ScopedScratchDomain::makeID( "mark.prefab.xml" ).str();
    StringBuilder<constant::buffer::kMax2048> text;
    text.appendFormat( R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.All">
    <Item type="VFX" effect="engine/vfx/footstep/dust.vfx.xml"/>
    <Item type="Prefab" prefab="%#"/>
    <Item type="Sound" event="Cue.Loop"/>
    <Item type="CameraShake" amplitude="0.2" duration="0.5" radius="15"/>
    <Item type="Decal" prefab="%#" size="0.5" depth="0.2"/>
    <Item type="Light" intensity="3" radius="4"/>
    <Item type="PostProcess" saturation="0.2"/>
    <Item type="Haptic" effect="engine/input/haptics/impact_light.haptic.xml"/>
    <Item type="HitStop" duration="0.2"/>
    <Item type="Cue" tag="AbilityCueSinkTest.Linked"/>
  </AbilityCue>
  <AbilityCue tag="AbilityCueSinkTest.Linked"><Item type="Light" intensity="2"/></AbilityCue>
</AbilityCatalog>)",
                       markPath, markPath );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    unique_ptr<RecordingPadBackend> pBackend = make_unique<RecordingPadBackend>();
    RecordingPadBackend* const      pPadLog  = pBackend.get();
    unique_ptr<GamepadDevice>       pPad     = make_unique<GamepadDevice>( 0u, std::move( pBackend ) );
    pPad->setHardwareConnected( true );
    InputSubsystemTestAccess::unregisterDevice( input, input.getGamepad( 0 ) ); // 이 컴퓨터에 꽂힌 패드 대신 기록하는 패드를 둔다
    InputSubsystemTestAccess::registerDevice( input, std::move( pPad ) );
    {
        CueTestScene scene{ text.view() };
        SW_REQUIRE_TRUE( scene._scope.registerBorrowed<InputSubsystem>( &input ) );
        SW_REQUIRE_NOT_NULL( scene._catalog.findCue( linked ) );
        vector<CameraShakeRequest> listShake;
        const Subscription         subscription = scene._manager.getCameraRegistry().getShakeChannel().add(
            SW_DELEGATE_LAMBDA( CameraShakeRequestDelegate, [&listShake]( const CameraShakeRequest& request )
        { listShake.push_back( request ); } ) );
        AbilityCueSinkTestUtil::addStoneGround( scene._manager );
        scene._manager.beginPlay();
        scene.advance( 1 );
        const SceneTimeClocks& clocks = scene._manager.getTimeClocks();

        scene.present( allTag, kEffect );
        SW_EXPECT_EQUAL( size_t{ 1 }, scene.collect<VFXComponent>().size() );
        SW_EXPECT_EQUAL( size_t{ 2 }, scene.collect<DecalComponent>().size() ); // 프리팹 항목과 데칼 항목이 같은 프리팹을 세운다
        SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Loop" ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listShake.size() );
        SW_EXPECT_EQUAL( size_t{ 2 }, scene.collect<PointLightComponent>().size() ); // 제 것과 이어진 큐의 것
        SW_EXPECT_EQUAL( size_t{ 1 }, scene.collect<PostProcessVolumeComponent>().size() );
        SW_EXPECT_TRUE( pPadLog->_lowFrequency > 0.0f );
        SW_EXPECT_EQUAL( 0.0f, clocks.computeScale( SceneTimeClocks::kWorldClock ) );

        scene.present( allTag, kEffect ); // 같은 이펙트가 다시 걸리면 겹치지 않고 처음부터 낸다
        SW_EXPECT_EQUAL( size_t{ 2 }, scene.collect<PointLightComponent>().size() );

        scene.stop( allTag );
        SW_EXPECT_TRUE( scene.collect<VFXComponent>().empty() );
        SW_EXPECT_TRUE( scene.collect<DecalComponent>().empty() );
        SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
        SW_EXPECT_TRUE( scene.collect<PostProcessVolumeComponent>().empty() );
        SW_EXPECT_EQUAL( size_t{ 2 }, scene._soundPlayer.getStopped().size() ); // 두 번 낸 소리를 저마다 멈췄다
        SW_REQUIRE_EQUAL( size_t{ 4 }, listShake.size() );                      // 냄 · 멈춤 · 냄 · 멈춤
        SW_EXPECT_TRUE( listShake.back()._bStop );
        SW_EXPECT_EQUAL( listShake[2]._playID, listShake.back()._playID );
        SW_EXPECT_EQUAL( 0.0f, pPadLog->_lowFrequency );
        SW_EXPECT_EQUAL( 1.0f, clocks.computeScale( SceneTimeClocks::kWorldClock ) );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [AbilityCueSinkTest] 항목은 지연 뒤에 나가고 수명이 끝나면 스스로 사라진다. 지연을 기다리는 동안 풀린 묶음은 이어진 큐의 항목까지 끝내 나가지 않는다 */
SW_TEST_CASE( AbilityCueSinkTest, DelayedItemsWaitAndNeverPlayOnceStopped )
{
    const TagID  delayed = "AbilityCueSinkTest.Delayed"_tag;
    const TagID  caller  = "AbilityCueSinkTest.Caller"_tag;
    CueTestScene scene{ R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Delayed"><Item type="Light" intensity="1" delay="0.1" lifetime="0.1"/></AbilityCue>
  <AbilityCue tag="AbilityCueSinkTest.Caller"><Item type="Cue" tag="AbilityCueSinkTest.Delayed"/></AbilityCue>
</AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( delayed );
    scene.advance( 3 );
    SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
    scene.advance( 6 );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene.collect<PointLightComponent>().size() );
    scene.advance( 12 );
    SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );

    scene.present( caller, kEffect );
    scene.advance( 2 );
    scene.stop( caller );
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        scene.advance( 1 );
        SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
    }
}

/** @brief [AbilityCueSinkTest] 풀릴 때 내는 항목(`onRemoved`)은 걸릴 때 나지 않고 풀릴 때 한 번 난다 */
SW_TEST_CASE( AbilityCueSinkTest, OnRemovedItemPlaysWhenTheEffectEnds )
{
    const TagID  cue = "AbilityCueSinkTest.Removed"_tag;
    CueTestScene scene{ R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Removed"><Item type="Sound" event="Cue.Start"/><Item type="Sound" event="Cue.End" onRemoved="true"/></AbilityCue>
</AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( cue, kEffect );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Start" ) );
    SW_EXPECT_EQUAL( 0, scene._soundPlayer.countPosted( "Cue.End" ) );
    scene.stop( cue );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Start" ) );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.End" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene._soundPlayer.getStopped().size() );
}

/** @brief [AbilityCueSinkTest] `stopTag` 항목은 이펙트 없이도 나 있다가 대상이 그 태그를 받으면 멈추고, 태그가 있는 동안에는 나지 않는다 */
SW_TEST_CASE( AbilityCueSinkTest, StopTagEndsAPlayingItem )
{
    const TagID  cue     = "AbilityCueSinkTest.Aura"_tag;
    const TagID  stopped = "AbilityCueSinkTest.Stopped"_tag;
    CueTestScene scene{ R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Aura"><Item type="Sound" event="Cue.Aura" stopTag="AbilityCueSinkTest.Stopped"/></AbilityCue>
</AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( cue );
    scene.advance( 3 );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Aura" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, scene._soundPlayer.getStopped().size() );

    scene._pOwner->addTag( stopped );
    scene.advance( 2 );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene._soundPlayer.getStopped().size() );
    scene.present( cue );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Aura" ) );
}

/** @brief [AbilityCueSinkTest] 조건 · 확률 · 품질 등급 · 표면 종류가 맞는 항목만 난다 */
SW_TEST_CASE( AbilityCueSinkTest, FiltersPickTheItemsThatPlay )
{
    const TagID                 cue     = "AbilityCueSinkTest.Filtered"_tag;
    const TagID                 burning = "AbilityCueSinkTest.Burning"_tag;
    const test::ScopedAssetTags scopedTags{ AssetTagSet{} };
    CueTestScene                scene{ R"xml(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Filtered">
    <Item type="Sound" event="Cue.Burning" when="tag(AbilityCueSinkTest.Burning)"/>
    <Item type="Sound" event="Cue.Never" chance="0"/>
    <Item type="Sound" event="Cue.LowQuality" quality="low"/>
    <Item type="Sound" event="Cue.Stone" surface="Stone"/>
    <Item type="Sound" event="Cue.Snow" surface="Snow"/>
  </AbilityCue>
</AbilityCatalog>)xml" };
    AbilityCueSinkTestUtil::addStoneGround( scene._manager );
    scene._manager.beginPlay();
    scene.advance( 1 );
    SW_REQUIRE_TRUE( GameInstanceSubsystem::getSubsystem<AssetTags>().setAxisValue( "quality", "high" ) );
    scene.present( cue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, scene._soundPlayer.getPosted().size() );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Stone" ) );

    SW_REQUIRE_TRUE( GameInstanceSubsystem::getSubsystem<AssetTags>().setAxisValue( "quality", "low" ) );
    scene._pOwner->addTag( burning );
    scene.present( cue );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Burning" ) );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.LowQuality" ) );
    SW_EXPECT_EQUAL( 2, scene._soundPlayer.countPosted( "Cue.Stone" ) );
    SW_EXPECT_EQUAL( 0, scene._soundPlayer.countPosted( "Cue.Never" ) );
    SW_EXPECT_EQUAL( 0, scene._soundPlayer.countPosted( "Cue.Snow" ) );
}

/** @brief [AbilityCueSinkTest] 지연을 기다리는 사이 대상이 사라진 원샷도 조건의 월드 플래그는 읽는다 */
SW_TEST_CASE( AbilityCueSinkTest, DeadTargetOneShotStillReadsWorldFlags )
{
    const FlagName flag = test::TestRunner::declareTestFlag( "abilityCueSinkTest.gore" );
    const TagID    cue  = "AbilityCueSinkTest.Flagged"_tag;
    CueTestScene   scene{ R"xml(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Flagged"><Item type="Sound" event="Cue.Gore" delay="0.1" when="flag(abilityCueSinkTest.gore)"/></AbilityCue>
</AbilityCatalog>)xml" };
    GameStateComponent* const pState = scene._manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    pState->findOpenFlags( FlagScope::World, nullptr )->setFlag( flag );
    scene._manager.beginPlay();
    scene.present( cue );
    scene._manager.destroyGameObject( scene._pOwner );
    scene.advance( 12 );
    SW_EXPECT_EQUAL( 1, scene._soundPlayer.countPosted( "Cue.Gore" ) );
}

/** @brief [AbilityCueSinkTest] 붙은 항목은 대상과 소켓을 따라 움직이고, 대상이 사라지면 함께 멈춘다 */
SW_TEST_CASE( AbilityCueSinkTest, AttachedItemsFollowTheOwnerAndItsSocket )
{
    const TagID                     cue = "AbilityCueSinkTest.Attached"_tag;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "caster.sockets.xml" ), AbilityCueSinkTestUtil::kSocketXML ).has_value() );
    CueTestScene scene{ R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Attached">
    <Item type="Light" intensity="1" offset="0,1,0" attach="true" lifetime="100"/>
    <Item type="Light" intensity="2" offset="0,1,0" socket="hand" attach="true" lifetime="100"/>
    <Item type="Sound" event="Cue.Follow" attach="true" lifetime="100"/>
  </AbilityCue>
</AbilityCatalog>)" };
    SkeletalMeshComponent* const pBody    = scene._pOwner->addComponent<SkeletalMeshComponent>();
    SocketSetComponent* const    pSockets = scene._pOwner->addComponent<SocketSetComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    SW_REQUIRE_NOT_NULL( pSockets );
    pSockets->setSocketSetPath( test::ScopedScratchDomain::makeID( "caster.sockets.xml" ).str() );
    scene._manager.beginPlay();
    scene.present( cue );
    pBody->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    scene.advance( 3 );

    const vector<PointLightComponent*> listLight = scene.collect<PointLightComponent>();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLight.size() );
    for ( const PointLightComponent* pLight : listLight )
    {
        const float3 position = pLight->getWorldPosition();
        SW_EXPECT_NEAR( pLight->getIntensity() > 1.5f ? 7.0f : 5.0f, position._x, 1.0e-4f ); // 소켓은 몸에서 2 m 옆이다
        SW_EXPECT_NEAR( 1.0f, position._y, 1.0e-4f );
    }
    SW_EXPECT_NEAR( 5.0f, scene._soundPlayer.getLastX(), 1.0e-4f );

    scene._manager.destroyGameObject( scene._pOwner );
    scene.advance( 3 );
    SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene._soundPlayer.getStopped().size() );
}

/** @brief [AbilityCueSinkTest] 대상에 없는 소켓을 적은 항목은 원점에 나지 않고 오류를 남긴다 */
SW_TEST_CASE( AbilityCueSinkTest, MissingSocketIsReported )
{
    SW_EXPECT_LOG( "AbilityCue.SocketMissing" );
    const TagID  cue = "AbilityCueSinkTest.NoSocket"_tag;
    CueTestScene scene{ R"(<AbilityCatalog><AbilityCue tag="AbilityCueSinkTest.NoSocket"><Item type="Light" intensity="1" socket="hand" lifetime="1"/></AbilityCue></AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( cue );
    SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
}

/** @brief [AbilityCueSinkTest] 스스로 끝나지 않는 항목(빛)을 수명도 풀릴 이펙트도 없이 내면 영원히 남기지 않고 오류를 남긴다 */
SW_TEST_CASE( AbilityCueSinkTest, EndlessItemWithoutAnEndIsRefused )
{
    SW_EXPECT_LOG( "AbilityCue.ItemNeverEnds" );
    const TagID  cue = "AbilityCueSinkTest.Endless"_tag;
    CueTestScene scene{ R"(<AbilityCatalog><AbilityCue tag="AbilityCueSinkTest.Endless"><Item type="Light" intensity="1"/></AbilityCue></AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( cue );
    SW_EXPECT_TRUE( scene.collect<PointLightComponent>().empty() );
}

/** @brief [AbilityCueSinkTest] 끝까지 난 이펙트의 오브젝트는 지워지고, 히트 스톱은 게임 시간이 멈춘 동안에도 실제 시간으로 풀린다 */
SW_TEST_CASE( AbilityCueSinkTest, FinishedItemsCleanUpAndHitStopEndsInRealTime )
{
    const TagID  vfx  = "AbilityCueSinkTest.Dust"_tag;
    const TagID  hit  = "AbilityCueSinkTest.HitStop"_tag;
    CueTestScene scene{ R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCueSinkTest.Dust"><Item type="VFX" effect="engine/vfx/footstep/dust.vfx.xml"/></AbilityCue>
  <AbilityCue tag="AbilityCueSinkTest.HitStop"><Item type="HitStop" duration="0.15"/></AbilityCue>
</AbilityCatalog>)" };
    scene._manager.beginPlay();
    scene.present( vfx );
    scene.advance( 2 );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene.collect<VFXComponent>().size() );
    scene.advance( 90 ); // 뿜기 0.1 초 + 입자 수명 0.8 초보다 길다
    SW_EXPECT_TRUE( scene.collect<VFXComponent>().empty() );

    const SceneTimeClocks& clocks = scene._manager.getTimeClocks();
    scene.present( hit );
    scene.advance( 5 );
    SW_EXPECT_EQUAL( 0.0f, clocks.computeScale( SceneTimeClocks::kWorldClock ) );
    scene.advance( 6 );
    SW_EXPECT_EQUAL( 1.0f, clocks.computeScale( SceneTimeClocks::kWorldClock ) );
}

SW_TEST_FILE_END()
