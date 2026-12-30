// SurfaceReactionTest — 강체 접촉 사건이 반응 표의 충돌 · 끌림 · 구름 줄로 바뀌는 판정(문턱 · 반복 억제 · 미끄러짐과 구름 · 반복 소리 상한), 강체의 입수, 씬 데칼 상한. 소리 없음(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/ReflectedXMLAssetTestAccess.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSurfaceReaction )

using namespace sw;

namespace
{
    /** @struct SurfaceReactionSubsystemTestAccess @brief `SurfaceReactionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurfaceReactionSubsystemTestAccess
    {
        static constexpr const utf8* kAddDecalWithLimit = "addDecalWithLimit";

        static void addDecalWithLimit( GameObjectManager& manager, vector<GameObjectHandle>& inoutListDecal, GameObjectHandle decal, uint32 maxCount ) { test::ReflectedMethod<void( GameObjectManager&, vector<GameObjectHandle>&, GameObjectHandle, uint32 )>::callStatic<SurfaceReactionSubsystem>( kAddDecalWithLimit, manager, inoutListDecal, decal, maxCount ); }
    };

    /** @struct RigidBodyReactionResolverTestAccess @brief `RigidBodyReactionResolver` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RigidBodyReactionResolverTestAccess
    {
        static constexpr const utf8* kMapLastImpactField = "_mapLastImpact";

        static uint32 getImpactMemoryCount( const RigidBodyReactionResolver& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<unordered_map<PhysicsBodyPairKey, float64>>( self, kMapLastImpactField ).size() ); }
    };

    struct SurfaceReactionTestUtil
    {
        static constexpr const utf8* kDecalPrefabXML =
            R"(<Prefab formatVersion="0" name="Mark"><GameObject _schemaVersion="0" _name="Mark" _bActive="true"><_listComponent><DecalComponent _localID="1" /></_listComponent></GameObject></Prefab>)";
        static constexpr const utf8* kTableXML =
            R"(<SurfaceTypeCatalog _waterType="Water" _deformResolution="64" _deformExtent="8" _deformDepthRange="0.1" _wetnessCollection="engine/materials/nature/weather.matparams.xml" _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="4" _wetPrintSize="0.1,0.2" _wetPrintDrySpeed="0.1" _stepEffectPoolSize="4"><_listType><SurfaceTypeDef _name="Water"/><SurfaceTypeDef _name="Wood"><_listReaction><SurfaceReactionDef _name="impact" _event="Impact" _sound="Hit.Wood"/><SurfaceReactionDef _name="slide" _event="Slide" _sound="Slide.Wood"/><SurfaceReactionDef _name="roll" _event="Roll" _sound="Roll.Wood"/></_listReaction></SurfaceTypeDef></_listType></SurfaceTypeCatalog>)";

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

        static vector<SurfaceReactionRequest> resolve( RigidBodyReactionResolver& resolver, const SurfaceTypeCatalog& table, const PhysicsContactEvent3D& event, float64 now,
                                                       const hashed_string& unnamedSurface = hashed_string{} )
        {
            vector<SurfaceReactionRequest> listRequest;
            resolver.resolve( span<const PhysicsContactEvent3D>{ &event, 1 }, table, unnamedSurface, now, listRequest );
            return listRequest;
        }

        static bool loadTable( SurfaceTypeCatalog& outTable )
        {
            const AbsolutePath path = test::TestRunner::makeScratchPath( "reaction.surfacetypes.xml" );
            return FileUtil::writeFile( path, kTableXML ).has_value() && ReflectedXMLAssetTestAccess::loadFromFile( outTable, path );
        }

        /** @brief 수면이 y = 0 인 잔잔한 40 m 호수입니다. 종류 @p type 가 비면 표의 물 종류다. */
        static bool spawnLake( GameObjectManager& manager, const hashed_string& type )
        {
            GameObject* const         pObject = manager.createGameObject( hashed_string( "Lake" ) );
            WaterBodyComponent* const pWater  = pObject != nullptr ? pObject->addComponent<WaterBodyComponent>() : nullptr;
            if ( pWater == nullptr )
                return false;
            pWater->setSize( float2{ 40.0f, 40.0f } );
            pWater->setSurfaceType( type );
            pWater->setWaves( {} );
            pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
            WaterBodyComponentTestAccess::rebuildSurface( *pWater );
            return true;
        }

        /** @brief 물보다 무거운 반지름 0.15 m 공(40 kg)입니다. */
        static RigidBodyComponent* spawnBall( GameObjectManager& manager, const float3& position )
        {
            GameObject* const         pObject = manager.createGameObject( hashed_string( "Ball" ) );
            RigidBodyComponent* const pBody   = pObject != nullptr ? pObject->addComponent<RigidBodyComponent>() : nullptr;
            if ( pBody == nullptr )
                return nullptr;
            PhysicsShapeDesc3D ball;
            ball._type   = PhysicsShapeType3D::Sphere;
            ball._radius = 0.15f;
            pBody->setShape( ball );
            pBody->setMass( 40.0f );
            pBody->setLocalPosition( position );
            return pBody;
        }

        /** @brief @p manager 를 @p frameCount 프레임 돌리며 @p tracker 가 낸 입수 사건을 모읍니다. */
        static vector<PhysicsContactEvent3D> runWaterEntry( GameObjectManager& manager, WaterEntryTracker& tracker, float32 minSpeed, uint32 frameCount )
        {
            vector<PhysicsContactEvent3D> listEvent;
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ 1.0f / 60.0f } );
                tracker.collect( manager, minSpeed, listEvent );
            }
            return listEvent;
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
    SurfaceTypeCatalog table;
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
    SurfaceTypeCatalog table;
    SW_REQUIRE_TRUE( Util::loadTable( table ) );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 4 ) };

    for ( uint64 pairIndex = 0; pairIndex < 8; ++pairIndex )
    {
        SW_EXPECT_EQUAL( size_t{ 1 }, Util::resolve( resolver, table, Util::makeEvent( 10 + pairIndex * 2, 11 + pairIndex * 2, PhysicsContactPhase::Begin, 5.0f, {}, {} ), 0.0 ).size() );
        (void)Util::resolve( resolver, table, Util::makeEvent( 10 + pairIndex * 2, 11 + pairIndex * 2, PhysicsContactPhase::End, 0.0f, {}, {} ), 0.01 ); // 억제 시간 안에 떨어진다
    }
    SW_EXPECT_EQUAL( 8u, RigidBodyReactionResolverTestAccess::getImpactMemoryCount( resolver ) );
    (void)Util::resolve( resolver, table, Util::makeEvent( 1, 2, PhysicsContactPhase::Stay, 0.0f, {}, {} ), 0.5 ); // 다른 짝의 사건만 온다
    SW_EXPECT_EQUAL( 0u, RigidBodyReactionResolverTestAccess::getImpactMemoryCount( resolver ) );
}

/**
 * @brief [SurfaceReactionTest] 유지 사건은 접점이 미끄러지면 끌림, 몸은 가는데 접점이 서 있으면(각속도 × 반경 ≈ 속도) 구름을 잡고, 바뀌면 앞 소리를 놓고, 끝 사건에 놓는다
 * @details 변이: 접점 속도와 몸 속도를 가르지 않으면 굴러가는 공이 끌림을 내 진다. 끝에서 놓지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, StayTellsSlideFromRoll )
{
    using Util = SurfaceReactionTestUtil;
    SurfaceTypeCatalog table;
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
    SurfaceTypeCatalog table;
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
    SurfaceTypeCatalog table;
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
 * @brief [SurfaceReactionTest] 발밑 표면 질의(`SurfaceSample::trySampleBelow`)는 배포 설정의 땅 층만 본다 — 위의 캐릭터를 지나 아래 땅을 고른다
 * @details 변이: 모든 층을 보면 지나가는 몸이 발소리 · 탈것의 표면이 되어 맞은 점이 캐릭터 윗면이라 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, SurfaceBelowSkipsCharacters )
{
    GameObjectManager         manager;
    const float3              halfExtents{ 0.5f, 1.0f, 0.5f };
    RigidBodyComponent* const pGround = test::PhysicsTestBodies::addBox( manager, "Ground", float3{ 0.0f, -1.0f, 0.0f }, halfExtents, PhysicsBodyType::Static ); // 윗면 y 0
    RigidBodyComponent* const pHero   = test::PhysicsTestBodies::addBox( manager, "Hero", float3{ 0.0f, 2.0f, 0.0f }, halfExtents, PhysicsBodyType::Static );    // y 1 ~ 3
    SW_REQUIRE_NOT_NULL( pGround );
    SW_REQUIRE_NOT_NULL( pHero );
    pGround->setLayer( hashed_string( "Static" ) );
    pHero->setLayer( hashed_string( "Character" ) );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 1 );

    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    SurfaceSample sample;
    SW_REQUIRE_TRUE( SurfaceSample::trySampleBelow( manager, *pTable, float3{ 0.0f, 5.0f, 0.0f }, float3{ 0.0f, -5.0f, 0.0f }, 0, false, sample ) );
    SW_EXPECT_NEAR( 0.0f, sample._point._y, 0.01f );
}

/**
 * @brief [SurfaceReactionTest] 반응 한 줄 내기(`play`)는 효과를 `_point` 에, 데칼을 `_decalPoint` 에 `_decalScale` 배로 세워 돌려준다 — 몸에 맞은 탄의 피는 몸 뒤의 면에 튄다
 * @details 변이: 데칼이 `_decalPoint` 를 보지 않으면 몸의 맞은 점(z 0)에 서서 지고, 배율을 버리면 크기 단언이 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, PlayPutsTheDecalOnItsOwnPoint )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 반응을 내지 않는다" );
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mark.prefab.xml" ), SurfaceReactionTestUtil::kDecalPrefabXML ).has_value() );
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* const pSnow = pTable->findType( "Snow" );
    SW_REQUIRE_NOT_NULL( pSnow );
    const SurfaceReactionDef* const pStep = pSnow->findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pStep );
    SurfaceReactionDef reaction;
    reaction._effect    = pStep->_effect; // 풀의 오브젝트를 만드는 실제 효과 하나
    reaction._decal     = test::ScopedScratchDomain::makeID( "mark.prefab.xml" ).str();
    reaction._decalSize = 0.5f;

    GameObjectManager                  manager;
    SurfaceReactionSubsystem&          reactions = manager.getSubsystem<SurfaceReactionSubsystem>();
    SurfaceReactionSubsystem::PlayDesc desc;
    desc._point          = float3{ 0.0f, 1.0f, 0.0f };
    desc._decalPoint     = float3{ 0.0f, 1.0f, 3.0f };
    desc._normal         = float3{ 0.0f, 0.0f, -1.0f };
    desc._decalScale     = 2.0f;
    desc._effectPoolSize = 4;
    const GameObject* const pPlayed = reactions.play( reaction, desc );

    SW_REQUIRE_EQUAL( 1u, test::ReflectedFieldRead::read<uint32>( reactions, "_decalSpawnedCount" ) );
    const GameObject* const pDecal  = manager.resolveGameObject( test::ReflectedFieldRead::readReference<vector<GameObjectHandle>>( reactions, "_listDecal" ).back() );
    const GameObject* const pEffect = manager.findGameObjectByName( hashed_string( "VFXPooledEffect" ) );
    SW_REQUIRE_NOT_NULL( pDecal );
    SW_REQUIRE_NOT_NULL( pEffect );
    SW_EXPECT_TRUE( pPlayed == pDecal );
    const float4x4 decalWorld = pDecal->getPrimarySceneComponent()->getWorldMatrix();
    SW_EXPECT_NEAR( 1.0f, float3( decalWorld._11, decalWorld._12, decalWorld._13 ).getLength(), 1.0e-5f ); // 줄의 한 변 0.5 × 배율 2
    SW_EXPECT_NEAR( 3.0f, pDecal->getPrimarySceneComponent()->getWorldPosition()._z, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, pEffect->getPrimarySceneComponent()->getWorldPosition()._z, 1.0e-5f );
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
    SurfaceReactionSubsystemTestAccess::addDecalWithLimit( manager, listDecal, listHandle[0], kCap );
    SurfaceReactionSubsystemTestAccess::addDecalWithLimit( manager, listDecal, listHandle[1], kCap );
    SurfaceReactionSubsystemTestAccess::addDecalWithLimit( manager, listDecal, listHandle[2], kCap ); // 상한에 닿아 가장 오래된 0 을 지운다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[0] ) == nullptr );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[1] ) != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecal.size() );

    // 2 가 스스로 사라졌다 — 3 을 넣으면 빈자리가 생겨 1 은 남는다.
    manager.destroyGameObject( manager.resolveGameObject( listHandle[2] ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SurfaceReactionSubsystemTestAccess::addDecalWithLimit( manager, listDecal, listHandle[3], kCap );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( listHandle[1] ) != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDecal.size() );
    SW_EXPECT_TRUE( listDecal.front() == listHandle[1] );
    SW_EXPECT_TRUE( listDecal.back() == listHandle[3] );
}

/**
 * @brief [SurfaceReactionTest] 물 위에서 떨어진 강체는 수면에 드는 순간 한 번 엔진 표의 물 충돌 줄(물결 있음)을 낸다. 물속에서 생긴 강체 · 물 밖 강체 · 문턱보다 느린 입수는 내지 않는다
 * @details 변이: 지난 프레임에 물 위였는지를 보지 않으면 물속에서 생겨 가라앉는 공이 사건을 내고, 가라앉는 동안 프레임마다 다시 내 진다.
 */
SW_TEST_CASE( SurfaceReactionTest, BodyFallingIntoWaterRaisesOneWaterImpact )
{
    using Util = SurfaceReactionTestUtil;
    GameObjectManager manager;
    SW_REQUIRE_TRUE( Util::spawnLake( manager, hashed_string{} ) );
    SW_REQUIRE_NOT_NULL( Util::spawnBall( manager, float3{ 3.0f, 1.0f, 2.0f } ) );   // 1 m 위 — 수면에서 4 m/s 남짓
    SW_REQUIRE_NOT_NULL( Util::spawnBall( manager, float3{ -5.0f, -1.0f, 0.0f } ) ); // 물속
    SW_REQUIRE_NOT_NULL( Util::spawnBall( manager, float3{ 60.0f, 1.0f, 0.0f } ) );  // 물 밖
    manager.beginPlay();
    WaterEntryTracker                   tracker;
    const vector<PhysicsContactEvent3D> listEvent = Util::runWaterEntry( manager, tracker, 1.0f, 120 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_NEAR( 3.0f, listEvent[0]._point._x, 0.1f );
    SW_EXPECT_NEAR( 0.0f, listEvent[0]._point._y, 1.0e-4f );
    SW_EXPECT_TRUE( listEvent[0]._impulse > 40.0f * 3.0f );

    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    RigidBodyReactionResolver            resolver{ Util::makeConfig( 4 ) };
    const vector<SurfaceReactionRequest> listRequest = Util::resolve( resolver, *pTable, listEvent[0], 0.0, pTable->_waterType );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._action == SurfaceReactionAction::Play );
    SW_EXPECT_TRUE( listRequest[0]._pReaction->_ripple.isSet() );
    SW_EXPECT_NEAR( 1.0f, listRequest[0]._normal._y, 1.0e-5f );

    GameObjectManager slowManager;
    SW_REQUIRE_TRUE( Util::spawnLake( slowManager, hashed_string{} ) );
    SW_REQUIRE_NOT_NULL( Util::spawnBall( slowManager, float3{ 0.0f, 1.0f, 0.0f } ) );
    slowManager.beginPlay();
    WaterEntryTracker slowTracker;
    SW_EXPECT_TRUE( Util::runWaterEntry( slowManager, slowTracker, 20.0f, 120 ).empty() ); // 4 m/s 는 문턱 20 m/s 아래다
}

/**
 * @brief [SurfaceReactionTest] 충돌 줄이 없는 액체(엔진 표의 Lava)에 든 강체는 조용하다 — 물 종류나 강체 재질의 줄을 대신 내지 않는다
 */
SW_TEST_CASE( SurfaceReactionTest, LiquidWithoutAnImpactRowStaysSilent )
{
    using Util = SurfaceReactionTestUtil;
    GameObjectManager manager;
    SW_REQUIRE_TRUE( Util::spawnLake( manager, hashed_string( "Lava" ) ) );
    SW_REQUIRE_NOT_NULL( Util::spawnBall( manager, float3{ 0.0f, 1.0f, 0.0f } ) );
    manager.beginPlay();
    WaterEntryTracker                   tracker;
    const vector<PhysicsContactEvent3D> listEvent = Util::runWaterEntry( manager, tracker, 1.0f, 120 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    RigidBodyReactionResolver resolver{ Util::makeConfig( 4 ) };
    SW_EXPECT_TRUE( Util::resolve( resolver, *pTable, listEvent[0], 0.0, pTable->_waterType ).empty() );
}

/**
 * @brief [SurfaceReactionTest] 반응은 데칼 · 효과를 만들므로 그리기 전 갱신(`FlushEnd` 끝)보다 앞 단계에서 돌고 씬 쓰기를 선언한다
 * @details 변이: `FlushEnd` 로 되돌리면 메시 LOD 가 사본을 뜬 뒤에 씬을 고친다.
 */
SW_TEST_CASE( SurfaceReactionTest, SceneWritesRunBeforeTheRenderFrameJobs )
{
    const SceneSubsystemRegistration& registration = SurfaceReactionSubsystem::getSceneSubsystemRegistration();
    SW_EXPECT_TRUE( registration._frameStep < SceneFrameStep::FlushEnd );
    SW_EXPECT_TRUE( registration._updateAccess._writes.contains( SceneDataType::Structure ) );
    SW_EXPECT_TRUE( registration._updateAccess._writes.contains( SceneDataType::Transform ) );
}

SW_TEST_FILE_END()
