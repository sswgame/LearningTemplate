// 발걸음(SurfaceFootprintSubsystem) — 고른 줄을 한 번 내기(소리 · 효과 · 도장 · 데칼 끔) · 발걸음 알림(소켓 → 광선 → 반응) · 발자국 · 젖은 발 · 물결 · 오브젝트 기록(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Core/IAnimationPlayable.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceFootprintSubsystem.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "shared/surface/surface_deform_math.hlsli"

#include "Foundation/Reflection/ReflectedFieldRead.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Surface/SurfaceDeformLayerTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"

SW_TEST_FILE_BEGIN( TestSurfaceFootprint )

using namespace sw;

namespace
{
    /** @brief `SurfaceFootprintSubsystem` 의 비공개 칸을 읽습니다. */
    struct SurfaceFootprintSubsystemTestAccess
    {
        using FootstepRecord = SurfaceFootprintSubsystem::FootstepRecord;

        static uint32                getPlacedCount( const SurfaceFootprintSubsystem& self ) { return ReflectedFieldRead::read<uint32>( self, "_placedCount" ); }
        static uint32                getWetPrintCount( const SurfaceFootprintSubsystem& self ) { return ReflectedFieldRead::read<uint32>( self, "_wetPrintCount" ); }
        static const FootstepRecord& getSceneRecord( const SurfaceFootprintSubsystem& self ) { return ReflectedFieldRead::readReference<FootstepRecord>( self, "_sceneRecord" ); }
        static bool                  hasObjectRecord( const SurfaceFootprintSubsystem& self, uint64 objectID ) { return ReflectedFieldRead::readReference<unordered_map<uint64, FootstepRecord>>( self, "_mapObjectRecord" ).count( objectID ) > 0; }
    };

    struct SurfaceFootprintTestUtil
    {
        static constexpr const utf8* kSocketXML = R"(<SocketSet><Socket name="foot_l" translation="2 0 0" type="Attach"/></SocketSet>)";
        static constexpr const utf8* kNotifyXML = R"(<AnimationNotifies><Notify name="FootL" handler="Footstep" socket="foot_l" distance="0.5"/></AnimationNotifies>)";

        /** @brief 윗면이 y = 0 인 폭 1 m 의 정적 상자 땅을 @p x 에 둡니다. 재질은 @p pMaterial, 층은 땅 질의가 보는 Static 입니다. */
        static RigidBodyComponent* addGround( GameObjectManager& manager, const utf8* pMaterial, float32 x )
        {
            RigidBodyComponent* const pGround = test::PhysicsTestBodies::addBox( manager, pMaterial, float3{ x, -1.0f, 0.0f }, float3{ 0.5f, 1.0f, 0.5f }, PhysicsBodyType::Static );
            if ( pGround == nullptr )
                return nullptr;
            PhysicsShapeDesc3D shape = pGround->getShapes()[0];
            shape._material          = hashed_string( pMaterial );
            pGround->setShape( shape );
            pGround->setLayer( hashed_string( "Static" ) );
            return pGround;
        }

        /** @brief @p type 의 사본에서 소리 · 효과를 뺀 종류입니다 — 이벤트 라이브러리는 게임 것이라 이 테스트가 싣지 않고, 효과는 풀의 오브젝트를 만든다. 표본이 가리키므로 테스트가 표본보다 오래 쥔다. */
        static SurfaceTypeDef makeSilent( const SurfaceTypeDef& type )
        {
            SurfaceTypeDef silent = type;
            for ( SurfaceReactionDef& reaction : silent._listReaction )
            {
                reaction._sound  = hashed_string{};
                reaction._effect = DataPath{};
            }
            return silent;
        }

        /** @brief 종류 @p type(표본보다 오래 산다)를 젖음 @p wetness 로 @p point 에서 밟은 표면 질의 결과입니다(`SurfaceSample::_pType`). */
        static SurfaceSample makeSample( const SurfaceTypeDef& type, const float3& point, float32 wetness )
        {
            SurfaceSample sample;
            sample._pType    = &type;
            sample._material = type._name;
            sample._point    = point;
            sample._normal   = float3{ 0.0f, 1.0f, 0.0f };
            sample._wetness  = wetness;
            return sample;
        }
    };
} // namespace

/**
 * @brief [SurfaceFootprintTest] 발걸음 하나는 줄의 소리 · 효과 · 도장을 한 번씩 걸은 오브젝트의 시계로 내고, 줄에 데칼이 있어도 세우지 않으며, 충돌 · 반복의 마지막 소리 기록을 덮지 않는다
 * @details 변이: `PlayDesc::_bDecal` 을 끄지 않으면 데칼이 서고, `_pClockSource` 를 넘기지 않으면 효과가 월드 시계로 돌아 진다.
 */
SW_TEST_CASE( SurfaceFootprintTest, FootstepPlaysItsRowOnceWithoutTheDecal )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 반응을 내지 않는다" );
    RecordingSoundPlayer soundPlayer;
    SubsystemCollection  scope{ engine::EngineScopeUtil::getEngineSubsystems() };
    SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &soundPlayer ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;
    GameObjectManager manager{ services };

    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* const pSnow = pTable->findType( "Snow" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SurfaceTypeDef snow = *pSnow;
    for ( SurfaceReactionDef& reaction : snow._listReaction )
    {
        reaction._sound = hashed_string( "Step.Snow" );
        reaction._decal = "common/prefabs/gimmicks/combat/destructible_cover.prefab.xml";
    }
    const SurfaceReactionDef* const pStep = snow.findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pStep );
    SW_REQUIRE_TRUE( pStep->_effect.isSet() );
    SW_REQUIRE_FALSE( pStep->_decal.empty() );

    GameObject* const pPerson = manager.createGameObject( hashed_string( "Person" ) );
    SW_REQUIRE_NOT_NULL( pPerson );
    const uint16 clock = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    pPerson->setTimeClock( clock );

    manager.getSubsystem<SurfaceFootprintSubsystem>().addFootstep( SurfaceFootprintTestUtil::makeSample( snow, float3{ 0.0f, 0.0f, 0.0f }, 0.0f ), *pTable, 0.0f, pPerson );

    SW_EXPECT_EQUAL( 1, soundPlayer.countPosted( "Step.Snow" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, manager.getComponentRegistry().getAll<VFXComponent>().size() ); // 재생 중인 효과를 다시 틀면 풀이 하나를 더 만든다
    SW_EXPECT_EQUAL( 1u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( manager.getSubsystem<SurfaceFootprintSubsystem>() ) );
    const GameObject* const pEffect = manager.findGameObjectByName( hashed_string( "VFXPooledEffect" ) );
    SW_REQUIRE_NOT_NULL( pEffect );
    SW_EXPECT_EQUAL( clock, pEffect->getTimeClock() );
    const SurfaceReactionSubsystem& reactions = manager.getSubsystem<SurfaceReactionSubsystem>();
    SW_EXPECT_EQUAL( 0u, ReflectedFieldRead::read<uint32>( reactions, "_decalSpawnedCount" ) );
    SW_EXPECT_TRUE( ReflectedFieldRead::readReference<hashed_string>( reactions, "_lastReactionSound" ).empty() );
}

/**
 * @brief [SurfaceFootprintTest] 발걸음 알림(`Footstep` 처리기)은 표에 적은 발 소켓에서 광선을 쏴 맞은 땅의 발걸음 줄을 낸다 — 효과 하나 · 발자국 하나, 기록은 맞은 땅이다
 * @details 변이: 소켓 대신 몸(루트)에서 쏘면 돌 상자를 맞혀 눈의 효과 · 발자국이 0 이다.
 */
SW_TEST_CASE( SurfaceFootprintTest, FootstepNotifyCastsFromTheSocketAndPlaysItsRow )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 반응을 내지 않는다" );
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "person.sockets.xml" ), SurfaceFootprintTestUtil::kSocketXML ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "person.notifies.xml" ), SurfaceFootprintTestUtil::kNotifyXML ).has_value() );

    RecordingSoundPlayer soundPlayer;
    SubsystemCollection  scope{ engine::EngineScopeUtil::getEngineSubsystems() };
    SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &soundPlayer ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;
    GameObjectManager               manager{ services };
    RigidBodyComponent* const       pStoneGround = SurfaceFootprintTestUtil::addGround( manager, "Stone", 0.0f ); // 몸 아래
    RigidBodyComponent* const       pSnowGround  = SurfaceFootprintTestUtil::addGround( manager, "Snow", 2.0f );  // 소켓 아래
    GameObject* const               pPerson      = manager.createGameObject( hashed_string( "Person" ) );
    SW_REQUIRE_NOT_NULL( pStoneGround );
    SW_REQUIRE_NOT_NULL( pSnowGround );
    SW_REQUIRE_NOT_NULL( pPerson );
    SkeletalMeshComponent* const    pBody    = pPerson->addComponent<SkeletalMeshComponent>(); // 없으면 2D 씬에 묻는다
    SocketSetComponent* const       pSockets = pPerson->addComponent<SocketSetComponent>();
    AnimationNotifyComponent* const pNotify  = pPerson->addComponent<AnimationNotifyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    SW_REQUIRE_NOT_NULL( pSockets );
    SW_REQUIRE_NOT_NULL( pNotify );
    pBody->setLocalPosition( float3{ 0.0f, 0.1f, 0.0f } );
    pSockets->setSocketSetPath( test::ScopedScratchDomain::makeID( "person.sockets.xml" ).str() );
    pNotify->setNotifyTablePath( test::ScopedScratchDomain::makeID( "person.notifies.xml" ).str() );
    SW_EXPECT_LOG( "AnimationNotify.AnimationNotifyNoAnimator" ); // 애니메이터 없이 알림을 직접 넣는다
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 1 );

    AnimationFiredNotify fired{};
    fired._name = hashed_string( "FootL" );
    SW_REQUIRE_TRUE( pNotify->processExternalNotify( fired ) );

    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* const pSnow = pTable->findType( "Snow" );
    SW_REQUIRE_NOT_NULL( pSnow );
    const SurfaceReactionDef* const pStep = pSnow->findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pStep );
    SW_REQUIRE_TRUE( pStep->_effect.isSet() );
    SW_EXPECT_EQUAL( 1, soundPlayer.countPosted( "Footstep.Snow" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, manager.getComponentRegistry().getAll<VFXComponent>().size() );
    SW_EXPECT_EQUAL( 1u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( manager.getSubsystem<SurfaceFootprintSubsystem>() ) );
    const vector<AnimationNotifyComponent::Action>& listAction = ReflectedFieldRead::readReference<vector<AnimationNotifyComponent::Action>>( *pNotify, "_listAction" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listAction.size() );
    const AnimationNotifyComponent::Action& action = listAction[0];
    SW_EXPECT_TRUE( action._detail == hashed_string( "Snow" ) );
    SW_EXPECT_NEAR( 2.0f, action._position._x, 0.01f );
    SW_EXPECT_NEAR( 0.0f, action._position._y, 0.01f );
    SW_EXPECT_EQUAL( pSnowGround->getOwner().getObjectID(), action._targetObjectID );

    // 깊이 배율 0 인 캐릭터는 같은 알림에도 찍지 않는다.
    ReflectedFieldRead::write<float32>( *pNotify, "_footstepDepthScale", 0.0f );
    SW_REQUIRE_TRUE( pNotify->processExternalNotify( fired ) );
    SW_EXPECT_EQUAL( 1u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( manager.getSubsystem<SurfaceFootprintSubsystem>() ) );
}

/**
 * @brief [SurfaceFootprintTest] 걸음의 태그는 같은 표면에서 태그 줄의 발자국을 고르고, 깊이 배율은 도장에 곱한다 — 배율 0 이면 찍지 않는다
 */
SW_TEST_CASE( SurfaceFootprintTest, FootstepTagsPickTheRowAndTheDepthScaleShapesTheMark )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 변형 층을 두지 않는다" );
    GameObjectManager                        manager;
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* const pSnow = pTable->findType( "Snow" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SurfaceTypeDef                  snow  = SurfaceFootprintTestUtil::makeSilent( *pSnow );
    const SurfaceReactionDef* const pStep = snow.findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pStep );
    const float32      baseDepth = pStep->_footprint._depth;
    const TagID        runTag    = "SurfaceFootprintTest.Run"_tag;
    SurfaceReactionDef running   = *pStep;
    running._listRequiredTag.push_back( runTag );
    running._footprint._depth = baseDepth * 2.0f;
    snow._listReaction.insert( snow._listReaction.begin(), running ); // 태그 줄은 태그 없는 줄 위에 둔다
    TagContainer runTags;
    runTags.addTag( runTag );

    SurfaceFootprintSubsystem& footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( snow, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ), *pTable, 0.0f, nullptr );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( snow, float3{ 0.0f, 0.0f, 2.0f }, 0.0f ), *pTable, 0.0f, nullptr, runTags );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( snow, float3{ 0.0f, 0.0f, 3.0f }, 0.0f ), *pTable, 0.0f, nullptr, TagContainer{}, 0.5f );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( snow, float3{ 0.0f, 0.0f, 4.0f }, 0.0f ), *pTable, 0.0f, nullptr, runTags, 0.0f );

    const vector<SurfaceDeformLayer::Mark> listMark = test::SurfaceDeformSubsystemTestAccess::takeMarks( manager );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listMark.size() );
    SW_EXPECT_NEAR( baseDepth, listMark[0]._amount, 1.0e-6f );
    SW_EXPECT_NEAR( baseDepth * 2.0f, listMark[1]._amount, 1.0e-6f );
    SW_EXPECT_NEAR( baseDepth * 0.5f, listMark[2]._amount, 1.0e-6f );
    SW_EXPECT_EQUAL( 3u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( footprints ) );
    SW_EXPECT_EQUAL( 4u, SurfaceFootprintSubsystemTestAccess::getSceneRecord( footprints ).getCount( hashed_string( "Snow" ) ) );
}

/**
 * @brief [SurfaceFootprintTest] 발걸음은 발자국을 남기는 종류에서만 찍힌다(돌은 세기만 한다)
 */
SW_TEST_CASE( SurfaceFootprintTest, OnlyFootprintRowsStampTheLayer )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 변형 층을 두지 않는다" );
    GameObjectManager                        manager;
    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pSnow  = pTable->findType( "Snow" );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef       silentSnow  = SurfaceFootprintTestUtil::makeSilent( *pSnow );
    const SurfaceTypeDef       silentStone = SurfaceFootprintTestUtil::makeSilent( *pStone );
    SurfaceFootprintSubsystem& footprints  = manager.getSubsystem<SurfaceFootprintSubsystem>();
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 2.0f }, 0.0f ), *pTable, 0.0f, nullptr );
    SW_EXPECT_EQUAL( 0u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( footprints ) );
    SW_EXPECT_TRUE( test::SurfaceDeformSubsystemTestAccess::takeMarks( manager ).empty() );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentSnow, float3{ 0.0f, 0.0f, 2.0f }, 0.0f ), *pTable, 0.0f, nullptr );
    SW_EXPECT_EQUAL( 1u, SurfaceFootprintSubsystemTestAccess::getPlacedCount( footprints ) );
    const SurfaceReactionDef* const pSnowStep = pSnow->findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pSnowStep );
    const vector<SurfaceDeformLayer::Mark> listMark = test::SurfaceDeformSubsystemTestAccess::takeMarks( manager );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listMark.size() );
    SW_EXPECT_NEAR( 2.0f, static_cast<float32>( listMark[0]._centerZ ), 1.0e-5f );
    SW_EXPECT_NEAR( pSnowStep->_footprint._depth, listMark[0]._amount, 1.0e-6f );
    SW_EXPECT_EQUAL( 1u, SurfaceFootprintSubsystemTestAccess::getSceneRecord( footprints ).getCount( hashed_string( "Snow" ) ) );
}

/**
 * @brief [SurfaceFootprintTest] 물을 밟은 발은 그 뒤 마른 땅에 표의 걸음 수만큼 젖은 자국을 남기고(걸음마다 옅게), 자국은 시간이 지나면 마른다 — 젖은 땅(비)에서는 남기지 않는다
 */
SW_TEST_CASE( SurfaceFootprintTest, WetFeetLeaveFadingWetPrintsThatDry )
{
    GameObjectManager                      manager;
    SurfaceFootprintSubsystem&             footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef silentStone = SurfaceFootprintTestUtil::makeSilent( *pStone );
    const SurfaceTypeDef silentWater = SurfaceFootprintTestUtil::makeSilent( pTable->getWaterType() );
    const GameObject* const pPerson = manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
    SW_REQUIRE_NOT_NULL( pPerson );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentWater, float3{ 0.0f, 0.0f, 0.0f }, 1.0f ), *pTable, 0.0f, pPerson );
    if constexpr ( build::kWithClientCode == false )
    {
        // 젖은 자국도 보이는 것뿐이다 — 전용 서버는 층을 두지 않는다.
        footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ), *pTable, 0.0f, pPerson );
        SW_EXPECT_EQUAL( 0u, SurfaceFootprintSubsystemTestAccess::getWetPrintCount( footprints ) );
        return;
    }
    // 젖은 땅(문턱 이상)의 걸음은 자국을 남기지 않지만 젖은 발의 걸음 하나를 쓴다.
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 0.5f }, 1.0f ), *pTable, 0.0f, pPerson );
    SW_EXPECT_EQUAL( 0u, SurfaceFootprintSubsystemTestAccess::getWetPrintCount( footprints ) );
    const uint32 steps = pTable->_wetFeetSteps + 2;
    for ( uint32 step = 0; step < steps; ++step )
    {
        footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 1.0f + static_cast<float32>( step ) }, 0.0f ), *pTable, 0.0f, pPerson );
    }
    SW_EXPECT_EQUAL( pTable->_wetFeetSteps - 1, SurfaceFootprintSubsystemTestAccess::getWetPrintCount( footprints ) );
    // 걸은 오브젝트를 모르면 젖은 발이 없다.
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 3.0f, 0.0f, 0.0f }, 0.0f ), *pTable, 0.0f, nullptr );
    SW_EXPECT_EQUAL( pTable->_wetFeetSteps - 1, SurfaceFootprintSubsystemTestAccess::getWetPrintCount( footprints ) );

    const vector<SurfaceDeformLayer::Mark> listMark = test::SurfaceDeformSubsystemTestAccess::takeMarks( manager );
    SW_REQUIRE_EQUAL( static_cast<size_t>( pTable->_wetFeetSteps - 1 ), listMark.size() );
    float32 lastAmount = 2.0f; // 자국의 진하기는 1 이하다
    for ( size_t index = 0; index < listMark.size(); ++index )
    {
        const SurfaceDeformLayer::Mark& print = listMark[index];
        SW_EXPECT_EQUAL( SW_SURFACE_MARK_WET, print._type );
        SW_EXPECT_NEAR( 1.0f + static_cast<float32>( index ), static_cast<float32>( print._centerZ ), 1.0e-5f );
        SW_EXPECT_TRUE( 0.0f < print._amount && print._amount < lastAmount );
        // 마름: 가장 젖은 자국(≤ 1)도 1 / _wetPrintDrySpeed 초 안에 마른다.
        SW_EXPECT_TRUE( print._expireTime <= 1.0 / static_cast<float64>( pTable->_wetPrintDrySpeed ) );
        lastAmount = print._amount;
    }
}

/**
 * @brief [SurfaceFootprintTest] 놓은 오브젝트의 발걸음 기록은 소멸 처리(`onObjectsDestroyed`)에서 지운다. 살아 있는 오브젝트의 기록은 남는다
 * @details 변이: 소멸 알림을 받지 않으면 군중 · 투사체가 걸을 때마다 기록이 씬을 비울 때까지 늘어 놓은 id 의 단언이 진다.
 */
SW_TEST_CASE( SurfaceFootprintTest, VanishedObjectRecordsAreRemoved )
{
    GameObjectManager                      manager;
    SurfaceFootprintSubsystem&             footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    GameObject* const pAlive = manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
    SW_REQUIRE_NOT_NULL( pAlive );
    const SurfaceTypeDef silentStone = SurfaceFootprintTestUtil::makeSilent( *pStone );
    const SurfaceSample  stoneStep   = SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 0.0f }, 0.0f );

    footprints.addFootstep( stoneStep, *pTable, 0.0f, pAlive );
    GameObject* const pGone = manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
    SW_REQUIRE_NOT_NULL( pGone );
    const uint64 goneID = pGone->getObjectID();
    footprints.addFootstep( stoneStep, *pTable, 0.0f, pGone );
    manager.destroyGameObject( pGone );
    SW_REQUIRE_TRUE( SurfaceFootprintSubsystemTestAccess::hasObjectRecord( footprints, goneID ) ); // 소멸 대기 중에는 아직 찾을 수 있는 오브젝트다
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( SurfaceFootprintSubsystemTestAccess::hasObjectRecord( footprints, goneID ) );
    SW_EXPECT_TRUE( SurfaceFootprintSubsystemTestAccess::hasObjectRecord( footprints, pAlive->getObjectID() ) );
}

/**
 * @brief [SurfaceFootprintTest] 물을 디딘 발은 수면에 물결을 내고(표의 물 종류 발걸음 줄의 `_ripple`) 돌을 디딘 발은 내지 않는다(잦아드는 것은 SurfaceDeformLayerTest 가 본다)
 */
SW_TEST_CASE( SurfaceFootprintTest, OnlyWaterFootstepsRaiseARipple )
{
    GameObjectManager                        manager;
    SurfaceDeformSubsystem&                  deform     = manager.getSubsystem<SurfaceDeformSubsystem>();
    SurfaceFootprintSubsystem&               footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef silentStone = SurfaceFootprintTestUtil::makeSilent( *pStone );
    const SurfaceTypeDef silentWater = SurfaceFootprintTestUtil::makeSilent( pTable->getWaterType() );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentStone, float3{ 3.0f, 0.0f, 0.0f }, 0.0f ), *pTable, 0.0f, nullptr );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformSubsystemTestAccess::getRippleCount( deform ) );
    footprints.addFootstep( SurfaceFootprintTestUtil::makeSample( silentWater, float3{ 0.0f, 0.0f, 0.0f }, 1.0f ), *pTable, 0.0f, nullptr );
    if constexpr ( build::kWithClientCode == false )
    {
        // 물결도 보이는 것뿐이다 — 전용 서버는 층을 두지 않는다.
        SW_EXPECT_EQUAL( 0u, test::SurfaceDeformSubsystemTestAccess::getRippleCount( deform ) );
        return;
    }
    SW_EXPECT_EQUAL( 1u, test::SurfaceDeformSubsystemTestAccess::getRippleCount( deform ) );
}

SW_TEST_FILE_END()
