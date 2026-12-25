// SurfaceReactionTest — 강체 접촉 사건이 반응 표의 충돌 · 끌림 · 구름 줄로 바뀌는 판정(문턱 · 반복 억제 · 미끄러짐과 구름 · 반복 소리 상한)과 씬 데칼 상한. 소리 · 물리 없음(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/World/Environment/Surface/SurfaceKindCatalog.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSurfaceReaction )

using namespace sw;

namespace
{
    struct SurfaceReactionTestUtil
    {
        static constexpr const utf8* kTableXML =
            R"(<SurfaceKindCatalog _waterKind="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listKind><SurfaceKindDef _name="Water"/><SurfaceKindDef _name="Wood"><_listReaction><SurfaceReactionDef _name="impact" _event="Impact" _sound="Hit.Wood"/><SurfaceReactionDef _name="slide" _event="Slide" _sound="Slide.Wood"/><SurfaceReactionDef _name="roll" _event="Roll" _sound="Roll.Wood"/></_listReaction></SurfaceKindDef></_listKind></SurfaceKindCatalog>)";

        static RigidBodyReactionSettings makeConfig( uint32 maxLoopVoices )
        {
            RigidBodyReactionSettings config;
            config._impactMinImpulse = 2.0f;
            config._slideMinSpeed    = 0.3f;
            config._rollMinSpeed     = 0.3f;
            config._rollMaxSlipRatio = 0.2f;
            config._repeatInterval   = Duration::fromSeconds( 0.1 );
            config._maxLoopVoices    = maxLoopVoices;
            config._loopFade         = Duration::fromSeconds( 0.1 );
            config._speedParameter   = hashed_string( "Speed" );
            config._maxDecals        = 4;
            config._decalDepth       = 0.2f;
            return config;
        }

        /** @brief 바디 @p first · @p second 짝의 나무 접촉 사건 하나입니다(법선 +Y). */
        static PhysicsContactEvent3D makeEvent( uint64 first, uint64 second, PhysicsContactPhase phase, float32 impulse, const float3& slip, const float3& move )
        {
            PhysicsContactEvent3D event;
            event._bodyA                  = PhysicsBodyHandle::fromPacked( first );
            event._bodyB                  = PhysicsBodyHandle::fromPacked( second );
            event._phase                  = phase;
            event._normal                 = float3{ 0.0f, 1.0f, 0.0f };
            event._impulse                = impulse;
            event._relativeVelocity       = slip;
            event._relativeLinearVelocity = move;
            event._surfaceA               = hashed_string( "Wood" );
            event._surfaceB               = hashed_string( "Water" );
            return event;
        }

        static vector<SurfaceReactionRequest> resolve( RigidBodyReactionResolver& resolver, const SurfaceKindCatalog& table, const PhysicsContactEvent3D& event, float64 now,
                                                       const hashed_string& unnamedSurface = hashed_string{} )
        {
            vector<SurfaceReactionRequest> listRequest;
            resolver.resolve( span<const PhysicsContactEvent3D>{ &event, 1 }, table, unnamedSurface, now, listRequest );
            return listRequest;
        }

        static bool loadTable( SurfaceKindCatalog& outTable )
        {
            const AbsolutePath path = test::makeScratchPath( "reaction.surfacekinds.xml" );
            return FileUtil::writeFile( path, kTableXML ).has_value() && outTable.loadFromFile( path );
        }
    };
} // namespace

/**
 * @brief [SurfaceReactionTest] 충돌은 문턱 이상의 충격만 내고, 같은 짝이 억제 시간 안에 다시 닿으면 내지 않는다
 * @details 변이: 문턱을 보지 않으면 첫 단언이, 반복 억제가 없으면 튀어 다시 닿은 사건이 소리를 내 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, ImpactNeedsTheThresholdAndRepeatInterval )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceKindCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 4 ) };

    SW_EXPECT_TRUE( Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Begin, 1.0f, {}, {} ), 0.0 ).empty() ); // 문턱 아래는 소리 없음
    const vector<SurfaceReactionRequest> listHit = Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.0 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listHit.size() );
    SW_EXPECT_TRUE( listHit[0]._action == SurfaceReactionAction::Play );
    SW_EXPECT_TRUE( listHit[0]._pReaction->_sound == hashed_string( "Hit.Wood" ) );
    SW_EXPECT_NEAR( 1.0f, listHit[0]._normal._y, 1.0e-5f ); // 나무(A)의 밖 법선

    (void)Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::End, 0.0f, {}, {} ), 0.02 );
    SW_EXPECT_TRUE( Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.05 ).empty() );              // 억제 시간 안
    SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 3, 4, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.05 ).size() ); // 다른 짝은 따로 센다
    SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.5 ).size() );
}

/**
 * @brief [SurfaceReactionTest] 억제 시간 안에 떨어진 짝(튀는 공)의 충돌 기억은 그 짝이 다시 닿지 않아도 시간이 지나면 지워진다
 * @details 변이: 끝 사건에서만 지우면 짝마다 기억이 남아 마지막 단언이 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, ImpactMemoryExpiresWithoutAnotherContact )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceKindCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 4 ) };

    for ( uint64 pairIndex = 0; pairIndex < 8; ++pairIndex )
    {
        SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 10 + pairIndex * 2, 11 + pairIndex * 2, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.0 ).size() );
        (void)Util::resolve( resolver, table, Util::makeEvent( 10 + pairIndex * 2, 11 + pairIndex * 2, PhysicsContactPhase::End, 0.0f, {}, {} ), 0.01 ); // 억제 시간 안에 떨어진다
    }
    SW_EXPECT_EQUAL( 8u, resolver.getImpactMemoryCount() );
    (void)Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, {}, {} ), 0.5 ); // 다른 짝의 사건만 온다
    SW_EXPECT_EQUAL( 0u, resolver.getImpactMemoryCount() );
}

/**
 * @brief [SurfaceReactionTest] 유지 사건은 접점이 미끄러지면 끌림, 몸은 가는데 접점이 서 있으면(각속도 × 반경 ≈ 속도) 구름을 잡고, 바뀌면 앞 소리를 놓고, 끝 사건에 놓는다
 * @details 변이: 접점 속도와 몸 속도를 가르지 않으면 굴러가는 공이 끌림을 내 진다. 끝에서 놓지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, StayTellsSlideFromRoll )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceKindCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 4 ) };
    const float3              along{ 1.0f, 0.0f, 0.0f };

    SW_EXPECT_TRUE( Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, along * 0.1f, along * 0.1f ), 0.0 ).empty() ); // 느리면 소리 없음

    const vector<SurfaceReactionRequest> listSlide = Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, along, along ), 0.1 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSlide.size() );
    SW_EXPECT_TRUE( listSlide[0]._action == SurfaceReactionAction::LoopStart );
    SW_EXPECT_TRUE( listSlide[0]._pReaction->_event == SurfaceEvent::Slide );
    SW_EXPECT_NEAR( 1.0f, listSlide[0]._speed, 1.0e-5f );

    const vector<SurfaceReactionRequest> listRoll = Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, along * 0.05f, along * 2.0f ), 0.2 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRoll.size() );
    SW_EXPECT_TRUE( listRoll[0]._action == SurfaceReactionAction::LoopStop );
    SW_EXPECT_TRUE( listRoll[1]._action == SurfaceReactionAction::LoopStart );
    SW_EXPECT_TRUE( listRoll[1]._pReaction->_event == SurfaceEvent::Roll );
    SW_EXPECT_NEAR( 2.0f, listRoll[1]._speed, 1.0e-5f );

    const vector<SurfaceReactionRequest> listKeep = Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, along * 0.05f, along * 3.0f ), 0.3 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listKeep.size() );
    SW_EXPECT_TRUE( listKeep[0]._action == SurfaceReactionAction::LoopUpdate );
    SW_EXPECT_NEAR( 3.0f, listKeep[0]._speed, 1.0e-5f );

    const vector<SurfaceReactionRequest> listEnd = Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::End, 0.0f, {}, {} ), 0.4 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEnd.size() );
    SW_EXPECT_TRUE( listEnd[0]._action == SurfaceReactionAction::LoopStop );
    SW_EXPECT_EQUAL( 0u, resolver.getLoopCount() );
}

/**
 * @brief [SurfaceReactionTest] 반복 소리는 동시 상한까지만 잡는다 — 넘는 접촉은 조용하고, 잡은 것이 놓이면 다음 유지에서 잡는다
 * @details 변이: 상한을 보지 않으면 셋째 접촉이 소리를 잡아 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, LoopVoicesStopAtTheCap )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceKindCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 2 ) };
    const float3              slide{ 1.0f, 0.0f, 0.0f };

    SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, slide, slide ), 0.0 ).size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 3, 4, PhysicsContactPhase::Stay, 0.0f, slide, slide ), 0.0 ).size() );
    SW_EXPECT_TRUE( Util::resolve( resolver, table, Util::makeEvent( 5, 6, PhysicsContactPhase::Stay, 0.0f, slide, slide ), 0.0 ).empty() );
    SW_EXPECT_EQUAL( 2u, resolver.getLoopCount() );

    (void)Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::End, 0.0f, {}, {} ), 0.1 );
    const vector<SurfaceReactionRequest> listLate = Util::resolve( resolver, table, Util::makeEvent( 5, 6, PhysicsContactPhase::Stay, 0.0f, slide, slide ), 0.1 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLate.size() );
    SW_EXPECT_TRUE( listLate[0]._action == SurfaceReactionAction::LoopStart );
}

/**
 * @brief [SurfaceReactionTest] 재질 이름을 적지 않은 셰이프(빈 표면)는 물리 설정의 `_defaultMaterial` 이다 — 광선 표면(`SurfaceSample::resolveMaterialName`)과 같은 규칙이라
 *        같은 바닥을 광선으로 묻든 접촉으로 받든 같은 종류다. 빈 이름을 그대로 두면 반응이 나지 않아 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, UnnamedSurfaceIsTheDefaultMaterial )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceKindCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 2 ) };
    PhysicsContactEvent3D     event                  = Util::makeEvent( 1, 2, PhysicsContactPhase::Begin, 10.0f, {}, {} );
    event._surfaceA                                  = hashed_string{};
    event._surfaceB                                  = hashed_string{};
    const vector<SurfaceReactionRequest> listRequest = Util::resolve( resolver, table, event, 0.0, hashed_string( "Wood" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._pReaction->_sound == hashed_string( "Hit.Wood" ) );
}

/**
 * @brief [SurfaceReactionTest] 씬의 데칼 상한은 한 목록이다(탄흔 · 충돌 자국 · 맞음 피). 스스로 사라진 것(수명 · 비)을 먼저 빼고, 상한에 닿아 있으면 가장 오래된 것부터 지운다.
 *        사라진 것을 빼지 않으면 살아 있는 데칼이 대신 지워져 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, DecalCapRemovesTheOldestAfterTheVanished )
{
    constexpr uint32         kCap = 2;
    GameObjectManager        manager;
    vector<GameObjectHandle> listHandle;
    for ( const utf8* pName : { "Decal0", "Decal1", "Decal2", "Decal3" } )
    {
        GameObject* const pDecal = manager.createGameObject( hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pDecal );
        listHandle.push_back( pDecal->getHandle() );
    }
    manager.beginPlay();

    vector<GameObjectHandle> listDecal;
    SurfaceReactionSubsystem::addDecalWithLimit( manager, listDecal, listHandle[0], kCap );
    SurfaceReactionSubsystem::addDecalWithLimit( manager, listDecal, listHandle[1], kCap );
    SurfaceReactionSubsystem::addDecalWithLimit( manager, listDecal, listHandle[2], kCap ); // 상한에 닿아 가장 오래된 0 을 지운다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[0] ) == nullptr );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[1] ) != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecal.size() );

    // 2 가 스스로 사라졌다 — 3 을 넣으면 빈자리가 생겨 1 은 남는다.
    manager.destroyGameObject( manager.resolveGameObject( listHandle[2] ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SurfaceReactionSubsystem::addDecalWithLimit( manager, listDecal, listHandle[3], kCap );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[1] ) != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecal.size() );
    SW_EXPECT_TRUE( listDecal.front() == listHandle[1] );
    SW_EXPECT_TRUE( listDecal.back() == listHandle[3] );
}

/**
 * @brief [SurfaceReactionTest] 반응은 데칼 · 효과를 만들므로 그리기 전 갱신(`FlushEnd` 끝)보다 앞 단계에서 돌고 씬 쓰기를 선언한다
 * @details 변이: `FlushEnd` 로 되돌리면 메시 LOD 가 사본을 뜬 뒤에 씬을 고친다.
 */
SW_TEST_CASE( SurfaceReactionTest, SceneWritesRunBeforeTheRenderFrameJobs )
{
    const SceneSubsystemRegistration& registration = SurfaceReactionSubsystem::getSceneSubsystemRegistration();
    SW_EXPECT_TRUE( registration._frameStep < SceneFrameStep::FlushEnd );
    SW_EXPECT_TRUE( registration._updateAccess._writes.contains( SceneDataKind::Structure ) );
    SW_EXPECT_TRUE( registration._updateAccess._writes.contains( SceneDataKind::Transform ) );
}

SW_TEST_FILE_END()
