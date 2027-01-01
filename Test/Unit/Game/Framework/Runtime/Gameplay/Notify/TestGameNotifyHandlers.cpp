// GameNotifyHandlerTest — 알림 표의 `when` 과 게임 층 처리기(`Cue` · `GameAction`)를 컴포넌트에 알림 프레임을 직접 넣어 본다(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Animation/Core/IAnimationPlayable.h"
#include "Engine/Animation/IAnimationNotifyListener.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGameNotifyHandlers )

using namespace sw;

namespace
{
    /** @brief 구간 알림의 출처가 되는 재생할 것입니다. */
    class GameNotifyTestClip final : public IAnimationPlayable
    {
    public:
        float32  getPlayLength() const override { return 1.0f; }
        LoopMode getDefaultLoopMode() const override { return LoopMode::Loop; }
    };

    struct GameNotifyTestUtil
    {
        static inline uint32 s_pingCount = 0;

        static ActionResult ping( ActionContext& /*context*/, const EmptyParams& /*params*/ )
        {
            ++s_pingCount;
            return ActionResult::Succeeded;
        }

        /** @brief 알림 프레임 하나를 넣습니다. @p pFired 가 nullptr 이면 울린 알림이 없습니다. */
        static void processFrame( AnimationNotifyComponent& notify, const AnimationFiredNotify* pFired, vector_reference<const IAnimationPlayable* const> listActive )
        {
            AnimationNotifyFrame frame{};
            if ( pFired != nullptr )
                frame._listFired = vector_reference<const AnimationFiredNotify>{ pFired, 1 };
            frame._listActivePlayable = listActive;
            frame._deltaSeconds       = 1.0f / 60.0f;
            notify.processFrame( frame );
        }

        static AnimationFiredNotify makeFired( const utf8* pName, const IAnimationPlayable* pSource, AnimationNotifyPhase phase )
        {
            AnimationFiredNotify fired{};
            fired._name    = hashed_string( pName );
            fired._pSource = pSource;
            fired._phase   = phase;
            return fired;
        }

        static size_t countAction( const AnimationNotifyComponent& notify )
        {
            return ReflectedFieldRead::readReference<vector<AnimationNotifyComponent::Action>>( notify, "_listAction" ).size();
        }
    };

    SW_GAME_ACTION( NotifyTestPing, "notifyTest.ping", EmptyParams, &GameNotifyTestUtil::ping );

    /** @brief 알림 표 하나를 단 오브젝트와, 큐 처리기가 찾는 게임 서비스(소리 창구 · 카탈로그)입니다. */
    class GameNotifyTestScene
    {
    public:
        static constexpr const utf8* kCatalogXML = R"(<AbilityCatalog>
  <AbilityCue tag="GameNotifyTest.Trail"><Item type="Sound" event="Notify.Trail"/></AbilityCue>
</AbilityCatalog>)";
        static constexpr const utf8* kNotifyXML  = R"xml(<AnimationNotifies>
  <Notify name="Glow" handler="AbilityEvent" event="Glow" when="tag(GameNotifyTest.Angry)"/>
  <Notify name="Trail" handler="Cue" cue="GameNotifyTest.Trail"/>
  <Notify name="Ping" handler="GameAction" action="notifyTest.ping"/>
</AnimationNotifies>)xml";

        test::ScopedScratchDomain _domain;
        RecordingSoundPlayer      _soundPlayer;
        GameTimeScaleSubsystem    _timeScale;
        SubsystemCollection       _scope;
        game::ScopedGameScope     _scopedScope;
        AbilityCatalog            _catalog;
        GameObjectManager         _manager;
        GameObject*               _pOwner;
        AnimationNotifyComponent* _pNotify;

    public:
        GameNotifyTestScene()
            : _domain{}
            , _soundPlayer{}
            , _timeScale{}
            , _scope{}
            , _scopedScope{ _scope }
            , _catalog{}
            , _manager{}
            , _pOwner{ nullptr }
            , _pNotify{ nullptr }
        {
            SW_REQUIRE_TRUE( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_timeScale ) );
            SW_REQUIRE_TRUE( _scope.registerBorrowed<const AbilityCatalog>( &_catalog ) );
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kCatalogXML, "GameNotifyHandlerTest" ) );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "unit.notifies.xml" ), kNotifyXML ).has_value() );
            _pOwner = _manager.createGameObject( hashed_string( "Caster" ) );
            SW_REQUIRE_NOT_NULL( _pOwner );
            _pNotify = _pOwner->addComponent<AnimationNotifyComponent>();
            SW_REQUIRE_NOT_NULL( _pNotify );
            _pNotify->setNotifyTablePath( test::ScopedScratchDomain::makeID( "unit.notifies.xml" ).str() );
            SW_EXPECT_LOG( "AnimationNotify.AnimationNotifyNoAnimator" ); // 애니메이터 없이 알림을 직접 넣는다
            _manager.beginPlay();
        }
    };
} // namespace

/** @brief [GameNotifyHandlerTest] `when` 이 거짓이면 처리기가 불리지 않는다 — 구간 알림은 시작에서 거짓이면 열리지 않아 틱 · 끝도 없다. 조건은 알림을 받은 오브젝트의 태그를 읽는다 */
SW_TEST_CASE( GameNotifyHandlerTest, FalseWhenNeverReachesTheHandler )
{
    const TagID angry = "GameNotifyTest.Angry"_tag;
    (void)"GameNotifyTest.Trail"_tag;
    GameNotifyTestScene            scene;
    const GameNotifyTestClip       clip{};
    const IAnimationPlayable*      arrActive[] = { &clip };
    const AnimationFiredNotify     begin       = GameNotifyTestUtil::makeFired( "Glow", &clip, AnimationNotifyPhase::Begin );
    const AnimationFiredNotify     end         = GameNotifyTestUtil::makeFired( "Glow", &clip, AnimationNotifyPhase::End );
    AnimationNotifyComponent&      notify      = *scene._pNotify;

    GameNotifyTestUtil::processFrame( notify, &begin, { arrActive, 1 } );
    SW_EXPECT_EQUAL( size_t{ 0 }, GameNotifyTestUtil::countAction( notify ) );
    GameNotifyTestUtil::processFrame( notify, &end, { arrActive, 1 } );
    SW_EXPECT_EQUAL( size_t{ 0 }, GameNotifyTestUtil::countAction( notify ) );

    scene._pOwner->addTag( angry );
    GameNotifyTestUtil::processFrame( notify, &begin, { arrActive, 1 } );
    SW_EXPECT_EQUAL( size_t{ 1 }, GameNotifyTestUtil::countAction( notify ) );
    GameNotifyTestUtil::processFrame( notify, &end, { arrActive, 1 } );
    SW_EXPECT_EQUAL( size_t{ 1 }, GameNotifyTestUtil::countAction( notify ) );
}

/** @brief [GameNotifyHandlerTest] 구간 알림의 큐는 클립이 끊기면 꺼진다. 크로스페이드로 같은 큐를 쥔 두 구간은 서로의 것을 끄지 않는다 */
SW_TEST_CASE( GameNotifyHandlerTest, StateCueTurnsOffWhenItsClipDrops )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "큐는 연출이라 전용 서버가 내지 않는다(App 이 확인한다)" );
    (void)"GameNotifyTest.Angry"_tag;
    (void)"GameNotifyTest.Trail"_tag;
    GameNotifyTestScene        scene;
    const GameNotifyTestClip   fromClip{};
    const GameNotifyTestClip   toClip{};
    const IAnimationPlayable*  arrFrom[] = { &fromClip };
    const IAnimationPlayable*  arrBoth[] = { &fromClip, &toClip };
    const IAnimationPlayable*  arrTo[]   = { &toClip };
    const AnimationFiredNotify fromBegin = GameNotifyTestUtil::makeFired( "Trail", &fromClip, AnimationNotifyPhase::Begin );
    const AnimationFiredNotify toBegin   = GameNotifyTestUtil::makeFired( "Trail", &toClip, AnimationNotifyPhase::Begin );
    AnimationNotifyComponent&  notify    = *scene._pNotify;

    GameNotifyTestUtil::processFrame( notify, &fromBegin, { arrFrom, 1 } );
    GameNotifyTestUtil::processFrame( notify, &toBegin, { arrBoth, 2 } );
    SW_EXPECT_EQUAL( 2, scene._soundPlayer.countPosted( "Notify.Trail" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, scene._soundPlayer.getStopped().size() );

    GameNotifyTestUtil::processFrame( notify, nullptr, { arrTo, 1 } );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene._soundPlayer.getStopped().size() );
    GameNotifyTestUtil::processFrame( notify, nullptr, {} );
    SW_EXPECT_EQUAL( size_t{ 2 }, scene._soundPlayer.getStopped().size() );
}

/** @brief [GameNotifyHandlerTest] `GameAction` 알림은 등록된 동작을 알림마다 한 번 부른다 */
SW_TEST_CASE( GameNotifyHandlerTest, GameActionNotifyInvokesTheAction )
{
    (void)"GameNotifyTest.Angry"_tag;
    (void)"GameNotifyTest.Trail"_tag;
    GameNotifyTestScene scene;
    const uint32        countBefore = GameNotifyTestUtil::s_pingCount;
    SW_REQUIRE_TRUE( scene._pNotify->processExternalNotify( GameNotifyTestUtil::makeFired( "Ping", nullptr, AnimationNotifyPhase::Instant ) ) );
    SW_EXPECT_EQUAL( countBefore + 1, GameNotifyTestUtil::s_pingCount );
}

SW_TEST_FILE_END()
