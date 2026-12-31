#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/IZoneBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/RemoveStacksOnJumpComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/TagPostProcessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneCompiledBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneContactComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneOccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneTracker.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

#include "shared/effects/vfx_module_math.hlsli"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestZone )

using namespace sw;

namespace
{
    /** @struct ZoneSystemTestAccess @brief `ZoneSystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ZoneSystemTestAccess
    {
        static constexpr const utf8* kRunFramePass = "runFramePass";

        static void runFramePass( ZoneSystem& self, GameObjectManager& manager, GameSeconds deltaTime ) { test::ReflectedMethod<void( GameObjectManager&, GameSeconds )>::call( self, kRunFramePass, manager, deltaTime ); }
    };

    /** @struct ZoneTrackerTestAccess @brief `ZoneTracker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ZoneTrackerTestAccess
    {
        static constexpr const utf8* kListLogField = "_listLog";

        static void collectEventLog( const ZoneTracker& self, vector<ZoneLogEntry>& outListEntry )
        {
            for ( const ZoneLogEntry& entry : test::ReflectedFieldRead::readReference<RingBuffer<ZoneLogEntry, ZoneTracker::kLogCapacity>>( self, kListLogField ) )
            {
                outListEntry.push_back( entry );
            }
        }
    };

    /** @struct RemoveStacksOnJumpComponentTestAccess @brief `RemoveStacksOnJumpComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RemoveStacksOnJumpComponentTestAccess
    {
        static constexpr const utf8* kEscapeCountField = "_escapeCount";

        static uint32 getStackRemovalCount( const RemoveStacksOnJumpComponent& self ) { return test::ReflectedFieldRead::read<uint32>( self, kEscapeCountField ); }
    };
} // namespace

// ZoneTest — 지역 효과의 처리 길(진입 · 체류 · 이탈 · 조건 전환 · 경우 목록 · 식 값 · 출처), 읽기 검사(모르는 종류 · 매개변수 · 참조), 배치 덮어쓰기(nogpu, 물리 없음).

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kStreamingHeldField = "_bStreamingHeld";
    constexpr const utf8* kVolumeReadyField   = "_bReady";

    /** @brief 어빌리티 컴포넌트를 가진 대상 하나와 시험 카탈로그입니다. */
    struct ZoneFixture
    {
        GameObjectManager       _manager;
        AbilityCatalog          _catalog;
        AbilitySystemComponent* _pHero{ nullptr };

        static inline const hashed_string kHealth{ "Health" };
        static inline const hashed_string kBurn{ "Burn" };
        static inline const hashed_string kFireResist{ "FireResist" };

        ZoneFixture()
            : _pHero{ _manager.createGameObject( hashed_string( "Hero" ) )->addComponent<AbilitySystemComponent>() }
        {
            unique_ptr<AttributeSet> pSet = make_unique<AttributeSet>();
            pSet->defineAttribute( kHealth, 100.0f );
            pSet->defineAttribute( hashed_string( "MaxHealth" ), 100.0f );
            pSet->defineAttribute( kBurn, 0.0f );
            pSet->defineAttribute( kFireResist, 0.25f );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *_pHero, std::move( pSet ) );
            _pHero->setHealthAttributes( kHealth, hashed_string( "MaxHealth" ) );
            _pHero->setCatalog( &_catalog );

            AbilityEffectDef root;
            root._id             = hashed_string( "GE_Test_Root" );
            root._durationPolicy = EffectDurationPolicy::Infinite;
            root._grantedTags.addTag( "State.MoveBlocked.Rooted"_tag );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, root );

            AbilityEffectDef burn;
            burn._id             = hashed_string( "GE_Test_Burn" );
            burn._durationPolicy = EffectDurationPolicy::Instant;
            AbilityEffectModifier modifier;
            modifier._attribute       = kBurn;
            modifier._op              = AttributeModOp::Add;
            modifier._magnitudeSource = EffectMagnitudeSource::SetByCaller;
            modifier._setByCallerName = hashed_string( "Data.Damage" );
            burn._listModifier.push_back( modifier );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, burn );

            // 식이 읽는 속성은 카탈로그의 세트가 선언한다(어트리뷰트 선언 표). 대상의 세트는 위에서 코드로 붙였다.
            AbilitySetAttributeEntry fireResist;
            fireResist._attribute = kFireResist;
            AbilitySetAttributeSetEntry attributeSet;
            attributeSet._className = hashed_string( "Generic" );
            attributeSet._listAttribute.push_back( fireResist );
            AbilitySetDef heroSet;
            heroSet._id = hashed_string( "AS_Test_Hero" );
            heroSet._listAttributeSet.push_back( attributeSet );
            (void)AbilityCatalogTestAccess::addAbilitySet( _catalog, heroSet );
        }

        GameObject& hero() const { return _pHero->getOwner(); }

        static ZoneBehaviorDef makeModule( const utf8* pName, const utf8* pType, std::initializer_list<pair<const utf8*, const utf8*>> listParam, const utf8* pCondition = "" )
        {
            ZoneBehaviorDef module;
            module._name      = hashed_string( pName );
            module._type      = hashed_string( pType );
            module._condition = pCondition;
            for ( const pair<const utf8*, const utf8*>& param : listParam )
            {
                ZoneParamDef def;
                def._name  = hashed_string( param.first );
                def._value = param.second;
                module._listParam.push_back( def );
            }
            return module;
        }

        static ZoneCaseDef makeCase( const utf8* pName, const utf8* pCondition, const utf8* pDo )
        {
            ZoneCaseDef caseDef;
            caseDef._name      = hashed_string( pName );
            caseDef._condition = pCondition;
            caseDef._do        = pDo;
            return caseDef;
        }

        /** @brief 대상을 한 프레임 안에 두고(위치 값 @p depth01) 처리합니다. */
        void runInside( ZoneTracker& tracker, const ZoneCompiledProfile& profile, const utf8* pSource, float32 depth01, float32 deltaTime )
        {
            ZoneSample sample;
            sample._zoneDepth01 = depth01;
            tracker.beginFrame();
            tracker.touch( hero(), sample );
            tracker.dispatchOverlapEvents( _manager, profile, ActionSource{ hashed_string( pSource ), GameObjectHandle{} }, deltaTime );
        }

        void leave( ZoneTracker& tracker, const ZoneCompiledProfile& profile, const utf8* pSource )
        {
            tracker.beginFrame();
            tracker.dispatchOverlapEvents( _manager, profile, ActionSource{ hashed_string( pSource ), GameObjectHandle{} }, 0.1f );
        }
    };

    /** @brief 지역 데이터의 동작 목록 칸(`ZoneCaseDef _do` · 이름이 `do` 인 매개변수)을 모두 컴파일해 보고 그 호출 수를 셉니다. */
    void compileZoneActions( const XMLNode& node, const string& path, uint32& outCallCount )
    {
        string_view actions;
        if ( node.isNamed( "ZoneCaseDef" ) )
            actions = node.getAttributeText( "_do" );
        else if ( node.isNamed( "ZoneParamDef" ) && node.getAttributeText( "_name" ) == "do" )
            actions = node.getAttributeText( "_value" );
        for ( const string_view token : GameActionCall::splitCallList( actions ) )
        {
            ++outCallCount;
            GameActionCall call;
            SW_EXPECT_TRUE( GameActionCall::compileText( token, path, call ) ); // 틀리면 로그가 파일 · 호출 · 까닭을 적는다
        }
        for ( const XMLNode child : node.children() )
        {
            compileZoneActions( child, path, outCallCount );
        }
    }
} // namespace

/** @brief [ZoneTest] 저장소의 지역 데이터에 적힌 동작이 모두 읽힌다(모르는 동작 · 틀린 칸 이름은 게임이 그 지역을 읽을 때까지 드러나지 않는다) */
SW_TEST_CASE( ZoneTest, ShippedZoneDataActionsCompile )
{
    uint32 callCount = 0;
    for ( const utf8* pFolder : { "common/zones", "game/zones/hub", "dev/common/zones", "dev/editor/zones", "dev/game/zones" } )
    {
        vector<AssetID> listZone;
        SW_REQUIRE_TRUE( AssetIO::collectAssets( AssetID{ pFolder }, ".xml", listZone ) == ReadResult::Read );
        SW_EXPECT_FALSE( listZone.empty() );
        for ( const AssetID& zoneID : listZone )
        {
            const string path( zoneID.view() );
            string       text;
            SW_REQUIRE_TRUE( AssetIO::readTextAsset( zoneID, text ) );
            XMLDocument document;
            SW_REQUIRE_TRUE( document.parse( text, path ) );
            compileZoneActions( document.getRoot(), path, callCount );
        }
    }
    SW_EXPECT_TRUE( callCount > 0 );
}

/** @brief [ZoneTest] 진입 할 일이 이펙트를 걸고(출처 volume:<이름>), 이탈 할 일이 그 출처의 것만 지운다 — 겹친 다른 영역의 효과는 남는다 */
SW_TEST_CASE( ZoneTest, EnterAndExitActionsKeepTheirSource )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "root", "Action", {
                                                                               {"on",                                    "Enter"},
                                                                               {"do", "ability.applyEffect(effect=GE_Test_Root)"}
    } ) );
    profile._listModule.push_back( ZoneFixture::makeModule( "release", "Action", {
                                                                                  {"on",                   "Exit"},
                                                                                  {"do", "ability.removeEffect()"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    ZoneTracker swamp;
    ZoneTracker bog;
    fixture.runInside( swamp, compiled, "volume:Swamp", 1.0f, 0.1f );
    fixture.runInside( bog, compiled, "volume:Bog", 1.0f, 0.1f );
    SW_EXPECT_TRUE( MovementConstraint::read( fixture.hero() )._bMoveBlocked == SW_TRUE );
    vector<AbilitySystemComponent::EffectLog::Entry> listLog;
    fixture._pHero->effectLog().collect( listLog );
    SW_REQUIRE_TRUE( listLog.empty() == false );
    SW_EXPECT_TRUE( listLog[0]._sourceName == hashed_string( "volume:Swamp" ) );

    fixture.runInside( swamp, compiled, "volume:Swamp", 1.0f, 0.1f ); // 남아 있으면 다시 걸지 않는다(진입은 한 번)
    SW_EXPECT_EQUAL( 2u, fixture._pHero->effects().getCount() );
    fixture.leave( swamp, compiled, "volume:Swamp" );
    SW_EXPECT_TRUE( MovementConstraint::read( fixture.hero() )._bMoveBlocked == SW_TRUE ); // 늪(Bog) 것은 남는다
    SW_EXPECT_TRUE( swamp.findOccupancy( fixture.hero().getHandle() ) == nullptr );
    fixture.leave( bog, compiled, "volume:Bog" );
    SW_EXPECT_FALSE( MovementConstraint::read( fixture.hero() )._bMoveBlocked == SW_TRUE );
}

/** @brief [ZoneTest] 탑승자 역할은 안에서 타고 내림을 따른다 — 안에서 탄 탑승자에게 진입, 안에서 내린 탑승자에게 이탈이 온다(탈것이 나갈 때 다시 푼 탑승자에게만 주면 내린 사람에게 건 것이 남는다) */
SW_TEST_CASE( ZoneTest, RiderRoleFollowsMountingInside )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "root", "Action", {
                                                                               {"on",                                    "Enter"},
                                                                               {"do", "ability.applyEffect(effect=GE_Test_Root)"}
    } ) );
    profile._listModule.push_back( ZoneFixture::makeModule( "release", "Action", {
                                                                                  {"on",                   "Exit"},
                                                                                  {"do", "ability.removeEffect()"}
    } ) );
    for ( ZoneBehaviorDef& module : profile._listModule )
    {
        module._target = ZoneTargetRole::Riders;
    }
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    (void)fixture.hero().addComponent<SceneComponent>();
    PawnComponent* pRider = fixture.hero().addComponent<PawnComponent>();
    GameObject*    pCart  = fixture._manager.createGameObject( hashed_string( "Cart" ) );
    (void)pCart->addComponent<SceneComponent>();
    VehicleSeatComponent* pSeat = pCart->addComponent<VehicleSeatComponent>();
    pSeat->setDriverSeat( false );

    ZoneTracker        tracker;
    const ActionSource source{ hashed_string( "volume:Swamp" ), GameObjectHandle{} };
    const auto         runCart = [&]()
    {
        tracker.beginFrame();
        tracker.touch( *pCart, ZoneSample{} );
        tracker.dispatchOverlapEvents( fixture._manager, compiled, source, 0.1f );
    };
    runCart(); // 빈 수레가 먼저 들어왔다
    SW_EXPECT_EQUAL( 0u, fixture._pHero->effects().getCount() );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *pRider, *pSeat ) == MountResult::Mounted );
    runCart();
    runCart();
    SW_EXPECT_EQUAL( 1u, fixture._pHero->effects().getCount() ); // 안에서 탄 탑승자에게 진입 한 번
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *pRider, true ) );
    runCart();
    SW_EXPECT_EQUAL( 0u, fixture._pHero->effects().getCount() ); // 안에서 내린 탑승자에게 이탈

    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *pRider, *pSeat ) == MountResult::Mounted );
    runCart();
    SW_EXPECT_EQUAL( 1u, fixture._pHero->effects().getCount() );
    fixture.leave( tracker, compiled, "volume:Swamp" ); // 탄 채 나간다
    SW_EXPECT_EQUAL( 0u, fixture._pHero->effects().getCount() );
}

/** @brief [ZoneTest] 트리거 계약: 안에서 생긴 대상은 첫 갱신에 진입 한 번(체류는 이어서), 안에서 지운 대상은 이탈 한 번 기록되고 처리기는 부르지 않는다(대상이 없다) */
SW_TEST_CASE( ZoneTest, SpawnInsideEntersOnceAndDestroyedExitsOnce )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "root", "Action", {
                                                                               {"on",                                    "Enter"},
                                                                               {"do", "ability.applyEffect(effect=GE_Test_Root)"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    ZoneTracker tracker;
    fixture.runInside( tracker, compiled, "volume:Swamp", 1.0f, 0.1f ); // 첫 갱신
    fixture.runInside( tracker, compiled, "volume:Swamp", 1.0f, 0.1f );
    vector<ZoneLogEntry> listLog;
    ZoneTrackerTestAccess::collectEventLog( tracker, listLog );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listLog.size() ) );
    SW_EXPECT_TRUE( listLog[0]._event == ZoneEvent::Enter );
    SW_EXPECT_EQUAL( 1u, fixture._pHero->effects().getCount() ); // 진입 할 일은 한 번

    fixture._manager.destroyGameObject( &fixture.hero() ); // 로그아웃 · 죽음
    fixture.leave( tracker, compiled, "volume:Swamp" );
    fixture.leave( tracker, compiled, "volume:Swamp" );
    listLog.clear();
    ZoneTrackerTestAccess::collectEventLog( tracker, listLog );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listLog.size() ) );
    SW_EXPECT_TRUE( listLog[1]._event == ZoneEvent::Exit );
    SW_EXPECT_TRUE( tracker.getOccupants().empty() );
}

/** @brief [ZoneTest] 조건 전환 — 안쪽으로 넘는 순간(지연 뒤) 한 번, 다시 나오거나 나가는 순간 한 번. 체류 주기는 간격마다 */
SW_TEST_CASE( ZoneTest, ConditionTransitionsFireOnceWithDelay )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "engulf", "Action", {
                                                                                 {   "on",                                   "Became"},
                                                                                 {"delay",                                        "1"},
                                                                                 {   "do", "ability.applyEffect(effect=GE_Test_Root)"}
    },
                                                         "zoneDepth01 >= 0.5" ) );
    profile._listModule.push_back( ZoneFixture::makeModule( "free", "Action", {
                                                                               {"on",                                      "Lost"},
                                                                               {"do", "ability.removeEffect(effect=GE_Test_Root)"}
    },
                                                         "zoneDepth01 >= 0.5" ) );
    profile._listModule.push_back( ZoneFixture::makeModule( "tick", "Action", {
                                                                               {      "on",                                                                            "Stay"},
                                                                               {"interval",                                                                             "0.5"},
                                                                               {  "damage",                                                                               "1"},
                                                                               {      "do", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );
    ZoneTracker dune;
    const auto  rooted = [&fixture]()
    { return MovementConstraint::read( fixture.hero() )._bMoveBlocked == SW_TRUE; };

    fixture.runInside( dune, compiled, "volume:Dune", 0.2f, 0.25f ); // 바깥: 체류 첫 프레임에 한 번
    SW_EXPECT_FALSE( rooted() );
    SW_EXPECT_NEAR( 1.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );
    fixture.runInside( dune, compiled, "volume:Dune", 0.8f, 0.5f ); // 안쪽 0.5 초 — 지연 1 초 전
    SW_EXPECT_FALSE( rooted() );
    fixture.runInside( dune, compiled, "volume:Dune", 0.8f, 0.5f ); // 1 초 — 한 번
    SW_EXPECT_TRUE( rooted() );
    fixture.runInside( dune, compiled, "volume:Dune", 0.2f, 0.5f ); // 다시 나오는 순간 해제
    SW_EXPECT_FALSE( rooted() );
    fixture.runInside( dune, compiled, "volume:Dune", 0.9f, 1.5f ); // 다시 넘고 지연을 채움
    SW_EXPECT_TRUE( rooted() );
    fixture.leave( dune, compiled, "volume:Dune" ); // 나가는 순간도 해제
    SW_EXPECT_FALSE( rooted() );
    // 체류 주기: 0.25 + 0.5 + 0.5 + 0.5 + 1.5 초를 0.5 초 간격으로 — 프레임마다 많아야 한 번(밀린 주기는 따라잡지 않는다).
    SW_EXPECT_NEAR( 5.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );
}

/**
 * @brief [ZoneTest] 앞 모듈이 지운 대상은 되감기가 꺼 둔 채 남겨도 뒤 모듈이 부르지 않고, 이미 들어와 있던 모듈의 이탈은 한 번 온다(들어온 대상 · 근처 역할)
 * @details 변이: `updateModuleTargets` 의 부서진 대상 거름을 지우면 근처 역할의 이탈이 오지 않아 화상이 0 이고, 진입 반복의 `isDestroyed` 검사까지 지우면 셋째 모듈이 불러 10 이 된다.
 */
SW_TEST_CASE( ZoneTest, ModulesSkipATargetDestroyedByAnEarlierModule )
{
    for ( const ZoneTargetRole role : { ZoneTargetRole::Occupant, ZoneTargetRole::Nearby } )
    {
        ZoneFixture fixture;
        ZoneProfile profile;
        profile._listModule.push_back( ZoneFixture::makeModule( "farewell", "Action", {
                                                                                       {    "on",                                                                            "Exit"},
                                                                                       {"damage",                                                                               "1"},
                                                                                       {    "do", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)"}
        } ) );
        profile._listModule.push_back( ZoneFixture::makeModule( "crush", "Action", {
                                                                                    {"on",            "Enter"},
                                                                                    {"do", "object.destroy()"}
        } ) );
        profile._listModule.push_back( ZoneFixture::makeModule( "scorch", "Action", {
                                                                                     {    "on",                                                                           "Enter"},
                                                                                     {"damage",                                                                              "10"},
                                                                                     {    "do", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)"}
        } ) );
        for ( ZoneBehaviorDef& module : profile._listModule )
        {
            module._target = role;
        }
        ZoneCompiledProfile compiled;
        SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

        // 지워질 대상은 움직이는 강체다(근처 역할이 물리 층에서 찾는다). 들어온 대상 역할이면 그것이 들어오고, 근처 역할이면 영웅 옆에 있다.
        GameObject* const pVictim = fixture._manager.createGameObject( hashed_string( "Victim" ) );
        SW_REQUIRE_NOT_NULL( pVictim );
        RigidBodyComponent* const pBody = pVictim->addComponent<RigidBodyComponent>();
        SW_REQUIRE_NOT_NULL( pBody );
        PhysicsShapeDesc3D box;
        box._halfExtents = float3{ 0.25f, 0.25f, 0.25f };
        pBody->setShape( box );
        pBody->setBodyType( PhysicsBodyType::Dynamic );
        pBody->setMass( 1.0f );
        pBody->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
        AbilitySystemComponent* const pAbility = pVictim->addComponent<AbilitySystemComponent>();
        SW_REQUIRE_NOT_NULL( pAbility );
        unique_ptr<AttributeSet> pSet = make_unique<AttributeSet>();
        pSet->defineAttribute( ZoneFixture::kBurn, 0.0f );
        (void)AbilitySystemComponentTestAccess::addAttributeSet( *pAbility, std::move( pSet ) );
        pAbility->setCatalog( &fixture._catalog );
        RewindComponent* const pRewind = pVictim->addComponent<RewindComponent>();
        SW_REQUIRE_NOT_NULL( pRewind );
        pRewind->setUndoLifetime( true, false );
        SW_REQUIRE_NOT_NULL( fixture.hero().addComponent<SceneComponent>() );

        ZoneOccupantIndex::addLayerReader( fixture._manager );
        fixture._manager.beginPlay();
        fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );

        GameObject& occupant = role == ZoneTargetRole::Occupant ? *pVictim : fixture.hero();
        ZoneTracker tracker;
        const auto  step = [&]( bool bInside )
        {
            tracker.beginFrame();
            if ( bInside )
                tracker.touch( occupant, ZoneSample{} );
            tracker.dispatchOverlapEvents( fixture._manager, compiled, ActionSource{ hashed_string( "volume:Press" ), GameObjectHandle{} }, 0.1f );
        };
        const auto readBurn = [pAbility]()
        { return pAbility->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ); };

        step( true );
        SW_REQUIRE_TRUE( pVictim->isDestroyed() );       // 둘째 모듈이 지웠고
        SW_REQUIRE_FALSE( pVictim->isPendingDestroy() ); // 되감기가 맡아 핸들은 산다
        SW_EXPECT_NEAR( 0.0f, readBurn(), 1.0e-4f );     // 셋째 모듈은 부르지 않는다

        const bool bStillInside = role == ZoneTargetRole::Nearby; // 근처 역할은 영웅이 안에 남아 있어도 이탈이 온다
        step( bStillInside );
        SW_EXPECT_NEAR( 1.0f, readBurn(), 1.0e-4f );
        step( bStillInside );
        SW_EXPECT_NEAR( 1.0f, readBurn(), 1.0e-4f );
        ZoneOccupantIndex::removeLayerReader( fixture._manager );
    }
}

/** @brief [ZoneTest] 처리기는 칸을 표 번호로 읽는다 — 글의 칸 순서가 표와 다르고 표 밖 값이 앞에 와도, 같은 프로필을 다른 값으로 다시 컴파일해도 그 칸의 값을 읽는다 */
SW_TEST_CASE( ZoneTest, ProcessorReadsParamSlotsAfterRecompile )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "tick", "Action", {
                                                                               {  "damage",                                                                               "2"},
                                                                               {      "do", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)"},
                                                                               {"interval",                                                                               "1"},
                                                                               {      "on",                                                                            "Stay"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );
    ZoneTracker first;
    fixture.runInside( first, compiled, "volume:Tick", 1.0f, 0.25f ); // 첫 프레임에 한 번(2)
    fixture.runInside( first, compiled, "volume:Tick", 1.0f, 0.25f ); // 간격 1 초 전
    SW_EXPECT_NEAR( 2.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );
    fixture.leave( first, compiled, "volume:Tick" );

    profile._listModule[0] = ZoneFixture::makeModule( "tick", "Action", {
                                                                         {      "on",                                                                            "Stay"},
                                                                         {"interval",                                                                               "0"},
                                                                         {  "damage",                                                                               "3"},
                                                                         {      "do", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)"}
    } );
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );
    ZoneTracker second;
    fixture.runInside( second, compiled, "volume:Tick", 1.0f, 0.25f ); // 간격 0 — 매 프레임(3 씩)
    fixture.runInside( second, compiled, "volume:Tick", 1.0f, 0.25f );
    SW_EXPECT_NEAR( 8.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );
}

/** @brief [ZoneTest] 물리 필드는 이펙트 · 천이 읽을 힘장을 낸다 — 방향 종류, 깊이 0 · 0.5 · 1 의 세기 표본, 중력 배율, 저항(반중력 · 회오리 프로필의 꼴) */
SW_TEST_CASE( ZoneTest, PhysicsFieldPublishesForceFieldSamples )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "lift", "PhysicsField", {
                                                                                     {   "direction", "Uniform"},
                                                                                     {        "axis",   "0,2,0"},
                                                                                     {    "strength",       "3"},
                                                                                     {"gravityScale",       "0"},
                                                                                     {        "drag",     "0.8"}
    } ) );
    profile._listModule.push_back( ZoneFixture::makeModule( "swirl", "PhysicsField", {
                                                                                      {"direction",               "Swirl"},
                                                                                      { "strength", "6 + 6 * zoneDepth01"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    shadermath::VFXForceField volume{};
    volume._halfExtents = float3{ 2.0f, 2.0f, 2.0f };
    vector<shadermath::VFXForceField> listForce;
    for ( const ZoneCompiledBehavior& module : compiled.getModules() )
    {
        module._pProcessor->appendForceField( module, volume, listForce );
    }
    SW_REQUIRE_TRUE( listForce.size() == 2 );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_VFX_FIELD_DIRECTION_UNIFORM ), listForce[0]._direction );
    SW_EXPECT_NEAR( 1.0f, listForce[0]._axis._y, 1.0e-6f );
    SW_EXPECT_NEAR( 3.0f, listForce[0]._strength._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, listForce[0]._gravityScale, 1.0e-6f );
    SW_EXPECT_NEAR( 0.8f, listForce[0]._drag, 1.0e-6f );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_VFX_FIELD_DIRECTION_SWIRL ), listForce[1]._direction );
    SW_EXPECT_NEAR( 6.0f, listForce[1]._strength._x, 1.0e-6f );
    SW_EXPECT_NEAR( 9.0f, listForce[1]._strength._y, 1.0e-6f );
    SW_EXPECT_NEAR( 12.0f, listForce[1]._strength._z, 1.0e-6f );
}

/** @brief [ZoneTest] 경우 목록은 처음 맞는 하나만 하고, 수치 칸의 식은 대상 속성을 읽는다(저항 0.25 → 20 × 0.75 = 15) */
SW_TEST_CASE( ZoneTest, FirstMatchingCaseAndExpressionValues )
{
    ZoneFixture     fixture;
    ZoneProfile     profile;
    ZoneBehaviorDef burn = ZoneFixture::makeModule( "burn", "Action", {
                                                                          {    "on",                                        "Enter"},
                                                                          {"damage", "20 * (1 - zoneAttribute(Target, FireResist))"}
    } );
    burn._listCase.push_back( ZoneFixture::makeCase( "immune", "tag(State.Fireproof)", "" ) );
    burn._listCase.push_back( ZoneFixture::makeCase( "burn", "", "ability.applyEffect(effect=GE_Test_Burn, setByCaller=Data.Damage, value=damage)" ) );
    profile._listModule.push_back( burn );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    ZoneTracker lava;
    fixture.runInside( lava, compiled, "surface:Lava", 1.0f, 0.1f );
    SW_EXPECT_NEAR( 15.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );

    fixture.leave( lava, compiled, "surface:Lava" );
    fixture._pHero->getOwnedTagCounts().updateCount( "State.Fireproof"_tag, 1 );
    fixture.runInside( lava, compiled, "surface:Lava", 1.0f, 0.1f ); // 화염 면역 — 첫 경우가 맞아 아무것도 하지 않는다
    SW_EXPECT_NEAR( 15.0f, fixture._pHero->getAttributeValue( ZoneFixture::kBurn ).value_or( -1.0f ), 1.0e-4f );
}

/**
 * @brief [ZoneTest] 속성 읽기는 범위 · 속성을 읽을 때 정한다 — 그냥 이름(옛 `target.FireResist` · 오타 `targt.fire`), 모르는 범위, 어느 세트도 선언하지 않은 속성은 로드 실패다
 * @details 예전에는 이름 머리 `target.` 를 평가 때마다 글자로 갈라, 오타가 값 없음(NaN)이 되어 효과가 소리 없이 꺼졌다.
 *          속성 이름은 인자 칸(`AttributeName`)이 어트리뷰트 선언 표와 대조한다. 표는 카탈로그가 세트를 더할 때 채운다(`AbilityCatalog::addAbilitySet`).
 *          변이: `compileExpr` 의 그냥 이름 거절(nullptr)을 기본(`flag`)으로 돌리면 첫 두 단언이 진다. 칸을 `hashed_string` 으로 돌리면 `FireResit` 단언이 진다.
 */
SW_TEST_CASE( ZoneTest, AttributeReadsAreResolvedWhenLoading )
{
    ZoneFixture         fixture;
    ZoneCompiledProfile compiled;
    const auto          compileDamage = [&]( const utf8* pDamage )
    {
        ZoneProfile profile;
        profile._listModule.push_back( ZoneFixture::makeModule( "burn", "Action", {
                                                                                   { "damage", pDamage }
        } ) );
        return compiled.compile( profile, "test", &fixture._catalog );
    };

    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_FALSE( compileDamage( "20 * (1 - targt.fire)" ) );
    SW_EXPECT_FALSE( compileDamage( "20 * (1 - target.FireResist)" ) );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_FALSE( compileDamage( "zoneAttribute(Targt, FireResist)" ) );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_FALSE( compileDamage( "zoneAttribute(Target, FireResit)" ) );
    SW_EXPECT_TRUE( compiled.isEmpty() );

    SW_REQUIRE_TRUE( compileDamage( "zoneAttribute(Target, FireResist)" ) );
    const ZoneCompiledBehavior::Param* pDamage = compiled.getModules()[0].findParam( hashed_string( "damage" ) );
    SW_REQUIRE_NOT_NULL( pDamage );
    ZoneSample      sample;
    GameplayContext context;
    sample._pTarget = &fixture.hero();
    context.set<ZoneSampleContextKey>( &sample );
    SW_EXPECT_NEAR( 0.25f, ZoneCompiledBehavior::evaluateNumber( *pDamage, context ), 1.0e-5f );
}

/**
 * @brief [ZoneTest] 수치 칸의 식이 값을 내지 못하면 0 대신 그 칸의 기본값이다. 대상 없이 평가하는 칸(NavArea 비용)에 대상을 읽는 식을 적으면 로드 실패다
 * @details 중력 배율의 기본값은 1 이라 0 으로 접으면 속성이 없는 대상이 무중력이 된다.
 */
SW_TEST_CASE( ZoneTest, MissingValueUsesParamDefault )
{
    ZoneFixture         fixture;
    ZoneCompiledProfile compiled;
    ZoneProfile         field;
    field._listModule.push_back( ZoneFixture::makeModule( "water", "PhysicsField", {
                                                                                    { "gravityScale", "zoneAttribute(Target, FireResist)" }
    } ) );
    SW_REQUIRE_TRUE( compiled.compile( field, "test", &fixture._catalog ) );
    const ZoneCompiledBehavior::Param* pGravity = compiled.getModules()[0].findParam( hashed_string( "gravityScale" ) );
    SW_REQUIRE_NOT_NULL( pGravity );
    GameplayContext noTarget;
    SW_EXPECT_NEAR( 1.0f, ZoneCompiledBehavior::evaluateNumber( *pGravity, noTarget ), 1.0e-6f );

    ZoneProfile nav;
    nav._listModule.push_back( ZoneFixture::makeModule( "mud", "NavArea", {
                                                                           {"area",                               "Mud"},
                                                                           {"cost", "zoneAttribute(Target, FireResist)"}
    } ) );
    SW_EXPECT_LOG( "Zone.NavAreaReadsTarget" );
    SW_EXPECT_FALSE( compiled.compile( nav, "test", &fixture._catalog ) );
}

/** @brief [ZoneTest] 즉사는 무적을 존중하고(기본), 칸으로 넘을 수 있다 */
SW_TEST_CASE( ZoneTest, KillRespectsInvulnerabilityUnlessTold )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "kill", "Action", {
                                                                               {"on",         "Enter"},
                                                                               {"do", "health.kill()"}
    } ) );
    ZoneCompiledProfile respectful;
    SW_REQUIRE_TRUE( respectful.compile( profile, "test", &fixture._catalog ) );
    profile._listModule[0] = ZoneFixture::makeModule( "kill", "Action", {
                                                                         {"on",                                "Enter"},
                                                                         {"do", "health.kill(ignoreInvulnerable=true)"}
    } );
    ZoneCompiledProfile ruthless;
    SW_REQUIRE_TRUE( ruthless.compile( profile, "test", &fixture._catalog ) );

    fixture._pHero->getOwnedTagCounts().updateCount( AbilitySystemComponentTestAccess::getInvulnerableTag(), 1 );
    ZoneTracker pit;
    fixture.runInside( pit, respectful, "volume:Pit", 1.0f, 0.1f );
    SW_EXPECT_NEAR( 100.0f, fixture._pHero->getAttributeValue( ZoneFixture::kHealth ).value_or( -1.0f ), 1.0e-4f );
    ZoneTracker abyss;
    fixture.runInside( abyss, ruthless, "volume:Abyss", 1.0f, 0.1f );
    SW_EXPECT_NEAR( 0.0f, fixture._pHero->getAttributeValue( ZoneFixture::kHealth ).value_or( -1.0f ), 1.0e-4f );
    SW_EXPECT_TRUE( fixture._pHero->getHealthReading()._bDead == SW_TRUE );
}

/** @brief [ZoneTest] 읽기 검사 — 모르는 종류 · 매개변수 · 고르기 값 · 식, 카탈로그에 없는 이펙트는 로드 실패이고 프로필은 비어 있다 */
SW_TEST_CASE( ZoneTest, LoadRejectsWhatItCannotRun )
{
    ZoneFixture         fixture;
    ZoneCompiledProfile compiled;
    const auto          compileOne = [&]( const ZoneBehaviorDef& module )
    {
        ZoneProfile profile;
        profile._listModule.push_back( module );
        return compiled.compile( profile, "test", &fixture._catalog );
    };

    SW_EXPECT_LOG( "Zone.ModuleTypeUnknown" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "a", "NoSuchType", {} ) ) );
    SW_EXPECT_LOG( "Zone.ParamUnknown" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "b", "PhysicsField", {
                                                                                   { "strenght", "1" }
    } ) ) );
    SW_EXPECT_LOG( "Zone.ChoiceInvalid" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "c", "PhysicsField", {
                                                                                   { "direction", "Sideways" }
    } ) ) );
    SW_EXPECT_LOG( "Zone.ChoiceInvalid" ); // 열거자 철자 그대로 — 대소문자만 다른 이름도 거절하고 고칠 철자를 알린다
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "c2", "PhysicsField", {
                                                                                    { "direction", "toCenter" }
    } ) ) );
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "d", "PhysicsField", {
                                                                                   { "strength", "4 *" }
    } ) ) );
    SW_EXPECT_LOG( "AbilityActions.UnknownEffect" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "e", "Action", {
                                                                             { "do", "ability.applyEffect(effect=GE_Missing)" }
    } ) ) );
    SW_EXPECT_LOG( "AbilityActions.SetByCallerWithoutValue" ); // SetByCaller 이름만 적고 값 이름을 빠뜨렸다
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "e2", "Action", {
                                                                              { "do", "ability.applyEffect(effect=GE_Missing, setByCaller=Data.Damage)" }
    } ) ) );
    SW_EXPECT_LOG( "Zone.ParamMissing" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "f", "Blackboard", {} ) ) );
    SW_EXPECT_TRUE( compiled.isEmpty() );

    SW_EXPECT_TRUE( compileOne( ZoneFixture::makeModule( "g", "PhysicsField", {
                                                                                  {   "direction",        "ToCenter"},
                                                                                  {    "strength", "6 * zoneDepth01"},
                                                                                  {"gravityScale",               "0"}
    } ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), compiled.getModules().size() );
}

/** @brief [ZoneTest] 표면 도장 모듈: 도장 칸(크기 · 깊이 · 메워지는 속도)이 빠지거나 규칙에 어긋나면(메워지지 않음 · 테두리 반쪽 · 모르는 모양 · 자리) 로드 실패, 식 깊이는 받는다 */
SW_TEST_CASE( ZoneTest, SurfaceStampModuleChecksTheStamp )
{
    ZoneFixture         fixture;
    ZoneCompiledProfile compiled;
    const auto          compileOne = [&]( const ZoneBehaviorDef& module )
    {
        ZoneProfile profile;
        profile._listModule.push_back( module );
        return compiled.compile( profile, "test", &fixture._catalog );
    };

    SW_EXPECT_LOG( "Zone.ParamMissing" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "a", "SurfaceStamp", {
                                                                                   { "size", "1,1,0"},
                                                                                   {"depth",  "0.06"}
    } ) ) );
    SW_EXPECT_LOG( "Surface.StampFillMissing" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "b", "SurfaceStamp", {
                                                                                   {     "size", "1,1,0"},
                                                                                   {    "depth",  "0.06"},
                                                                                   {"fillSpeed",     "0"}
    } ) ) );
    SW_EXPECT_LOG( "Surface.StampRimHalf" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "c", "SurfaceStamp", {
                                                                                   {     "size", "1,1,0"},
                                                                                   {    "depth",  "0.06"},
                                                                                   {"fillSpeed",  "0.02"},
                                                                                   {"rimHeight",  "0.03"}
    } ) ) );
    SW_EXPECT_LOG( "Zone.ChoiceInvalid" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "d", "SurfaceStamp", {
                                                                                   {    "shape", "Square"},
                                                                                   {     "size",  "1,1,0"},
                                                                                   {    "depth",   "0.06"},
                                                                                   {"fillSpeed",   "0.02"}
    } ) ) );
    SW_EXPECT_LOG( "Zone.ChoiceInvalid" );
    SW_EXPECT_FALSE( compileOne( ZoneFixture::makeModule( "e", "SurfaceStamp", {
                                                                                   {       "at",  "Feet"},
                                                                                   {     "size", "1,1,0"},
                                                                                   {    "depth",  "0.06"},
                                                                                   {"fillSpeed",  "0.02"}
    } ) ) );

    // 안쪽일수록 깊은 깔때기 — 깊이는 위치 값의 식이다(위치 값을 읽는 칸이라 규칙은 찍을 때 본다).
    SW_EXPECT_TRUE( compileOne( ZoneFixture::makeModule( "funnel", "SurfaceStamp", {
                                                                                       {    "shape",             "Funnel"},
                                                                                       {       "at",             "Center"},
                                                                                       {     "size",              "2,0,0"},
                                                                                       {    "depth", "0.12 * zoneDepth01"},
                                                                                       {"fillSpeed",               "0.05"},
                                                                                       {"spinSpeed",                "1.5"},
                                                                                       { "armCount",                  "3"}
    } ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), compiled.getModules().size() );
}

/** @brief [ZoneTest] 배치 덮어쓰기 — 이름으로 칸 하나만 고치고, 빼고, 더한다. 없는 이름을 빼면 오류다 */
SW_TEST_CASE( ZoneTest, PlacementOverridesModulesByName )
{
    test::TestRunner::declareTestFlags( { "sunk" } );
    ZoneProfile preset;
    preset._listModule.push_back( ZoneFixture::makeModule( "sink", "Action", {
                                                                              {      "on",                "Stay"},
                                                                              {"interval",                "0.25"},
                                                                              {      "do", "flag.add(flag=sunk)"}
    } ) );
    preset._listModule.push_back( ZoneFixture::makeModule( "npcAvoid", "Blackboard", {
                                                                                      { "key", "InDanger" }
    } ) );

    vector<ZoneBehaviorDef> listOverride;
    listOverride.push_back( ZoneFixture::makeModule( "sink", "", {
                                                                  { "interval", "1" }
    } ) ); // 느린 사구: 칸 하나만
    ZoneBehaviorDef removeAvoid;
    removeAvoid._name = hashed_string( "npcAvoid" );
    removeAvoid._op   = ZoneOverrideOp::Remove;
    listOverride.push_back( removeAvoid );
    listOverride.push_back( ZoneFixture::makeModule( "wet", "SurfaceChannel", {
                                                                               {"channel", "Wet"},
                                                                               {   "rate", "0.5"}
    } ) );

    ZoneProfile placed = preset;
    SW_REQUIRE_TRUE( placed.applyOverrides( listOverride, "test" ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), placed._listModule.size() );
    const ZoneBehaviorDef* pSink = VectorUtil::findBy<&ZoneBehaviorDef::_name>( placed._listModule, hashed_string( "sink" ) );
    SW_REQUIRE_TRUE( pSink != nullptr );
    SW_EXPECT_TRUE( pSink->_type == hashed_string( "Action" ) );                               // 적지 않은 칸은 물려받는다
    SW_EXPECT_EQUAL( string( "1" ), pSink->findParam( hashed_string( "interval" ) )->_value ); // 적은 칸만 바뀐다
    SW_EXPECT_EQUAL( string( "Stay" ), pSink->findParam( hashed_string( "on" ) )->_value );
    SW_EXPECT_FALSE( VectorUtil::containsBy<&ZoneBehaviorDef::_name>( placed._listModule, hashed_string( "npcAvoid" ) ) );
    SW_EXPECT_TRUE( VectorUtil::containsBy<&ZoneBehaviorDef::_name>( placed._listModule, hashed_string( "wet" ) ) );

    ZoneProfile             broken = preset;
    vector<ZoneBehaviorDef> listBad{ removeAvoid, removeAvoid };
    SW_EXPECT_LOG( "Zone.OverrideModuleMissing" );
    SW_EXPECT_FALSE( broken.applyOverrides( listBad, "test" ) ); // 두 번째 빼기는 없는 이름이다
}

/** @brief [ZoneTest] 볼륨은 씬을 돌지 않고 씬 공간 색인의 물리 층을 읽는다 — 첫 볼륨이 층의 사용자가 되면 층을 맞추고, 마지막 볼륨이 떠나면 놓는다 */
SW_TEST_CASE( ZoneTest, OccupantIndexReadsSceneSpatialGrid )
{
    GameObjectManager          manager;
    SceneSpatialGridSubsystem& grid   = manager.getSubsystem<SceneSpatialGridSubsystem>();
    GameObject*                pSwamp = manager.createGameObject( hashed_string( "Swamp" ) );
    (void)pSwamp->addComponent<SceneComponent>();
    pSwamp->addComponent<ZoneVolumeComponent>()->configure( "", ZoneVolumeShape::Box, float3{ 2.0f, 1.0f, 3.0f } );
    GameObject* pGas = manager.createGameObject( hashed_string( "Gas" ) );
    (void)pGas->addComponent<SceneComponent>();
    ZoneVolumeComponent* pGasVolume = pGas->addComponent<ZoneVolumeComponent>();
    pGasVolume->configure( "", ZoneVolumeShape::Sphere, float3{ 5.0f, 1.0f, 1.0f } );
    SW_EXPECT_NEAR( 5.0f, pGasVolume->getHorizontalReach(), 1.0e-5f ); // 구는 반지름 x 다 — z 반 크기(1)를 쓰지 않는다

    vector<Component*>            listKey;
    vector<ZoneOccupantCandidate> listCandidate;
    ZoneOccupantIndex::queryCandidates( manager, 6.0f, -2.0f, -3.0f, 2.0f, 3.0f, listKey, listCandidate );
    SW_EXPECT_TRUE( listCandidate.empty() ); // 물리 개체가 없는 씬
    SW_EXPECT_TRUE( grid.isActive( PhysicsComponent::getCharacterSpatialLayer() ) && grid.isActive( PhysicsComponent::getBodySpatialLayer() ) );

    manager.destroyGameObject( pSwamp );
    manager.destroyGameObject( pGas );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 지운 볼륨이 해제되며 사용자를 뺀다
    SW_EXPECT_FALSE( grid.isActive( PhysicsComponent::getCharacterSpatialLayer() ) );
}

/** @brief [ZoneTest] 지역 컴포넌트는 틱하지 않는다 — 첫 지역 컴포넌트가 지역 프레임 시스템을 붙이고, 시스템이 켜진 것을 등록 순서로 한 번에 돈다 */
SW_TEST_CASE( ZoneTest, ZoneSystemRunsRegisteredZoneComponents )
{
    GameObjectManager manager;
    SW_EXPECT_TRUE( ZoneSystem::find( manager ) == nullptr );
    GameObject*                  pWalker = manager.createGameObject( hashed_string( "Walker" ) );
    RemoveStacksOnJumpComponent* pEscape = pWalker->addComponent<RemoveStacksOnJumpComponent>();
    SW_REQUIRE_TRUE( pEscape != nullptr );
    SW_EXPECT_FALSE( pEscape->canEverTick() ); // 프레임 일은 시스템이 한다
    ZoneSystem* pSystem = ZoneSystem::find( manager );
    SW_REQUIRE_TRUE( pSystem != nullptr );                                                // 첫 지역 컴포넌트가 등록될 때 붙는다
    ZoneSystemTestAccess::runFramePass( *pSystem, manager, GameSeconds{ 1.0f / 60.0f } ); // 컨트롤러 · 어빌리티가 없는 몸 — 할 일 없이 지난다
    SW_EXPECT_EQUAL( 0u, RemoveStacksOnJumpComponentTestAccess::getStackRemovalCount( *pEscape ) );
}

/** @brief [ZoneTest] 물살: 흐르는 강에 잠긴 캐릭터는 액체의 지역 프로필이 없어도 흐름 쪽으로 떠밀린다 */
SW_TEST_CASE( ZoneTest, RiverCurrentSweepsASubmergedCharacter )
{
    GameObjectManager manager;
    GameObject*       pRiverObject = manager.createGameObject( hashed_string( "River" ) );
    GameObject*       pWalker      = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pRiverObject );
    SW_REQUIRE_NOT_NULL( pWalker );
    WaterBodyComponent* pRiver = pRiverObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pRiver );
    pRiver->setShape( WaterBodyShape::River );
    pRiver->setRiverPath( {
                              float3{ 0.0f, 4.0f, 0.0f},
                              float3{40.0f, 4.0f, 0.0f}
    },
                          6.0f );
    pRiver->setFlow( 2.0f, 0.0f );
    pRiver->setWaves( {} );
    pRiver->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pRiver );
    CharacterControllerComponent* pController = pWalker->addComponent<CharacterControllerComponent>();
    SW_REQUIRE_NOT_NULL( pController );
    pController->setLocalPosition( float3{ 2.0f, 2.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pWalker->addComponent<ZoneContactComponent>() );

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( pController->getWorldPosition()._x > 3.5f );
}

/** @brief [ZoneTest] 화면 반응: 태그(State.Poisoned)가 있으면 페이드 인 시간(0.5 초) 동안 가중치가 1 로 오르고, 태그가 사라지면 페이드 아웃(1 초) 동안 0 으로 내린다. 시간이 0 이면 그대로다 */
SW_TEST_CASE( ZoneTest, TagPostProcessFadesWithTag )
{
    ZoneFixture              fixture;
    GameObject&              owner   = fixture._pHero->getOwner();
    TagPostProcessComponent* pScreen = owner.addComponent<TagPostProcessComponent>();
    SW_REQUIRE_TRUE( pScreen != nullptr );
    pScreen->setTag( "State.Poisoned"_tag ); // 태그는 데이터가 적는 칸이다(기본값 없음)
    ZoneSystem* pSystem = ZoneSystem::find( fixture._manager );
    SW_REQUIRE_TRUE( pSystem != nullptr ); // 화면 반응도 지역 프레임 시스템을 붙인다
    const GameSeconds step{ 0.1f };
    const float32&    weight = test::ReflectedFieldRead::readReference<float32>( *pScreen, "_weight" ); // 화면 가중치(0..1)

    ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    SW_EXPECT_NEAR( 0.0f, weight, 1.0e-6f ); // 태그 없음

    fixture._pHero->getOwnedTagCounts().updateCount( "State.Poisoned"_tag, 1 );
    ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    SW_EXPECT_NEAR( 0.2f, weight, 1.0e-5f ); // 0.1 / 0.5
    ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, GameSeconds{ 0.0f } );
    SW_EXPECT_NEAR( 0.2f, weight, 1.0e-5f ); // 일시정지 — 옮기지 않는다
    for ( int32 index = 0; index < 10; ++index )
    {
        ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    }
    SW_EXPECT_NEAR( 1.0f, weight, 1.0e-6f );

    fixture._pHero->getOwnedTagCounts().updateCount( "State.Poisoned"_tag, -1 );
    ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    SW_EXPECT_NEAR( 0.9f, weight, 1.0e-5f ); // 0.1 / 1
    for ( int32 index = 0; index < 20; ++index )
    {
        ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    }
    SW_EXPECT_NEAR( 0.0f, weight, 1.0e-6f );

    // 피격 한 번(태그 없음) — 유지 시간(0.5 초) 동안 오르고 끝나면 내린다
    pScreen->pulse();
    for ( int32 index = 0; index < 5; ++index )
    {
        ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    }
    SW_EXPECT_NEAR( 1.0f, weight, 1.0e-5f );
    for ( int32 index = 0; index < 20; ++index )
    {
        ZoneSystemTestAccess::runFramePass( *pSystem, fixture._manager, step );
    }
    SW_EXPECT_NEAR( 0.0f, weight, 1.0e-6f );
}

// 인스펙터의 매개변수 덮어쓰기 · 되돌리기 — 물려받은 값을 고치면 합치기 항목이 생기고, 그 매개변수를 되돌려 항목이 비면 항목째 사라진다(빈 "바꿈" 줄을 남기지 않는다).
SW_TEST_CASE( ZoneOverrideTest, ParamOverrideAndRevertLeaveNoEmptyEntry )
{
    sw::vector<sw::ZoneBehaviorDef> listOverride;
    const sw::hashed_string         kModule{ "Burn" };
    const sw::hashed_string         kDamage{ "damage" };
    SW_REQUIRE_TRUE( sw::ZoneBehaviorDef::setOverrideParam( listOverride, kModule, kDamage, "12" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listOverride.size() );
    SW_EXPECT_TRUE( listOverride[0]._op == sw::ZoneOverrideOp::Merge );
    SW_REQUIRE_NOT_NULL( listOverride[0].findParam( kDamage ) );
    SW_EXPECT_EQUAL( sw::string( "12" ), listOverride[0].findParam( kDamage )->_value );

    SW_REQUIRE_TRUE( sw::ZoneBehaviorDef::setOverrideParam( listOverride, kModule, kDamage, "20 * immersion" ) ); // 같은 매개변수는 고친다
    SW_EXPECT_EQUAL( size_t( 1 ), listOverride[0]._listParam.size() );

    SW_EXPECT_TRUE( sw::ZoneBehaviorDef::revertOverrideParam( listOverride, kModule, kDamage ) );
    SW_EXPECT_TRUE( listOverride.empty() );
    SW_EXPECT_FALSE( sw::ZoneBehaviorDef::revertOverrideParam( listOverride, kModule, kDamage ) ); // 지울 것이 없다
}

// 매개변수를 되돌려도 다른 칸(조건)을 적은 항목은 남고, 통째로 바꾸기 항목에는 매개변수 하나를 얹지 않는다.
SW_TEST_CASE( ZoneOverrideTest, RevertKeepsOtherPropertiesAndSkipsReplace )
{
    sw::vector<sw::ZoneBehaviorDef> listOverride;
    const sw::hashed_string         kModule{ "Sink" };
    SW_REQUIRE_TRUE( sw::ZoneBehaviorDef::setOverrideParam( listOverride, kModule, sw::hashed_string( "speed" ), "0.5" ) );
    listOverride[0]._condition = "timeInside > 2";
    SW_EXPECT_TRUE( sw::ZoneBehaviorDef::revertOverrideParam( listOverride, kModule, sw::hashed_string( "speed" ) ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listOverride.size() ); // 조건이 남아 항목은 산다

    listOverride[0]._op = sw::ZoneOverrideOp::Replace;
    SW_EXPECT_FALSE( sw::ZoneBehaviorDef::setOverrideParam( listOverride, kModule, sw::hashed_string( "speed" ), "1" ) );
    SW_EXPECT_TRUE( sw::ZoneBehaviorDef::revertOverrideModule( listOverride, kModule ) );
    SW_EXPECT_TRUE( listOverride.empty() );
}

/**
 * @brief [ZoneTest] 프로필 글은 `ReflectedXMLFile::loadAsset` 한 길로 읽는다. 맞는 프로필은 모듈을 그대로 갖고, 부모 없는 `_op` 는 읽은 뒤 단계(`postLoad`)가 거절해 앞 프로필을 그대로 둔다
 */
SW_TEST_CASE( ZoneTest, ProfileTextLoadsAndRejectsOpWithoutBase )
{
    ZoneProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<ZoneProfile><_listModule><ZoneBehaviorDef _name="burn" _type="Action"/></_listModule></ZoneProfile>)", "ZoneTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), profile._listModule.size() );
    SW_EXPECT_TRUE( profile._listModule[0]._type == hashed_string( "Action" ) );

    SW_EXPECT_LOG( "Zone.OpWithoutBase" );
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<ZoneProfile><_listModule><ZoneBehaviorDef _name="burn" _type="Action" _op="Remove"/></_listModule></ZoneProfile>)", "ZoneTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), profile._listModule.size() );
    SW_EXPECT_TRUE( profile._listModule[0]._op == ZoneBehaviorDef{}._op ); // 진 읽기의 `_op` 가 남지 않는다
}

/**
 * @brief [ZoneTest] 모듈 에셋은 `_type` 를 가져야 하고 다른 모듈 에셋을 가리키지 못한다(`ZoneBehaviorDef::validate`). 틀리면 앞 모듈이 그대로 남는다
 */
SW_TEST_CASE( ZoneTest, ModuleAssetTextNeedsTypeAndNoModulePath )
{
    ZoneBehaviorDef module;
    SW_REQUIRE_TRUE( module.loadFromDetachedText( R"(<ZoneBehaviorDef _name="burn" _type="Action"/>)", "ZoneTest" ) );
    SW_EXPECT_TRUE( module._type == hashed_string( "Action" ) );

    SW_EXPECT_LOG( "Zone.ModuleAssetInvalid" );
    SW_EXPECT_FALSE( module.loadFromDetachedText( R"(<ZoneBehaviorDef _name="burn"/>)", "ZoneTest" ) );
    SW_EXPECT_TRUE( module._type == hashed_string( "Action" ) );
}

/**
 * @brief [ZoneTest] 볼륨 모양은 오너 회전을 따른다 — 요 90° 로 돌린 긴 상자는 월드 z 로 길다
 * @details 예전에는 회전을 보지 않고 축 정렬로 재 돌린 상자가 놓인 자리와 다르게 맞았다. 변이: `trySampleInWorld` 의 역행렬 대신 자리 빼기로 되돌리면 첫 두 단언이 진다.
 */
SW_TEST_CASE( ZoneTest, VolumeShapeFollowsOwnerRotation )
{
    GameObjectManager manager;
    GameObject*       pSwamp = manager.createGameObject( hashed_string( "Swamp" ) );
    SceneComponent*   pScene = pSwamp->addComponent<SceneComponent>();
    pScene->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    pScene->setLocalRotation( float3{ 0.0f, MathUtil::kHalfPi, 0.0f } );
    ZoneVolumeComponent* pVolume = pSwamp->addComponent<ZoneVolumeComponent>();
    pVolume->configure( "", ZoneVolumeShape::Box, float3{ 2.0f, 1.0f, 0.5f } ); // 로컬 x 로 긴 상자

    ZoneSample sample;
    SW_EXPECT_TRUE( pVolume->trySampleAt( float3{ 10.0f, 0.0f, 1.5f }, 1.0f, sample ) );  // 돌린 긴 축(월드 z) 안
    SW_EXPECT_FALSE( pVolume->trySampleAt( float3{ 11.5f, 0.0f, 0.0f }, 1.0f, sample ) ); // 돌린 짧은 축(월드 x) 밖
    SW_EXPECT_TRUE( pVolume->trySampleAt( float3{ 10.0f, 0.0f, 0.0f }, 1.0f, sample ) );
    SW_EXPECT_NEAR( 10.0f, sample._center._x, 1.0e-4f );            // 당김 중심(오프셋 0)은 오너 자리다
    SW_EXPECT_NEAR( 2.0f, pVolume->getHorizontalReach(), 1.0e-4f ); // 월드 경계 상자도 돌았다(x 0.5 · z 2)
}

/** @brief [ZoneTest] 코드로 반 크기 0 을 준 볼륨은 시작에서 거절된다(깊이 계산이 반 크기로 나눈다 — 칸 하한은 데이터만 본다) */
SW_TEST_CASE( ZoneTest, VolumeWithEmptyShapeDoesNotRun )
{
    GameObjectManager manager;
    GameObject*       pSwamp = manager.createGameObject( hashed_string( "Swamp" ) );
    (void)pSwamp->addComponent<SceneComponent>();
    ZoneVolumeComponent* pVolume = pSwamp->addComponent<ZoneVolumeComponent>();
    pVolume->configure( "", ZoneVolumeShape::Box, float3{ 0.0f, 1.0f, 1.0f } );
    SW_EXPECT_LOG( "Zone.VolumeShapeEmpty" );
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 프로필 없이 코드로 만든 볼륨이다
    manager.beginPlay();
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pVolume, kVolumeReadyField ) );
    manager.endPlay();
}

/**
 * @brief [ZoneTest] 도장의 규칙 칸이 문맥을 읽으면 읽을 때 거절하지 않고 찍을 때 그 대상의 값으로 본다 — 수만 든 칸은 그대로 읽을 때 거절한다
 * @details 예전에는 대상 없는 문맥으로 평가해 `fillSpeed="0.02 * zoneDepth01"` 가 0 으로 보여 읽을 때 틀렸다. 변이: `needsStampTimeCheck` 를 늘 거짓으로 두면 첫 단언이 진다.
 */
SW_TEST_CASE( ZoneTest, SurfaceStampChecksContextParamsWhenStamping )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "sink", "SurfaceStamp", {
                                                                                     {     "size",              "1,1,0"},
                                                                                     {    "depth",               "0.06"},
                                                                                     {"fillSpeed", "0.02 * zoneDepth01"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    // 가장자리(깊이 0)에서는 메워지는 속도가 0 이다 — 찍지 않고 오류를 남긴다(영영 남는 도장을 찍지 않는다).
    SW_EXPECT_LOG( "Surface.StampFillMissing" );
    ZoneTracker tracker;
    fixture.runInside( tracker, compiled, "volume:test", 0.0f, 0.1f );
    fixture.runInside( tracker, compiled, "volume:test", 0.0f, 0.1f ); // 같은 체류 — 거절을 기억해 다시 평가하지 않는다
    fixture.leave( tracker, compiled, "volume:test" );
}

/**
 * @brief [ZoneTest] 나타남 Ignore: 볼륨이 설 때 이미 안에 있던 대상은 창이 지나도 안에 있는 동안 대상이 아니고(진입 · 할 일 없음), 나갔다 다시 들어오면 진입한다
 * @details 판정은 활성자 볼륨과 같은 `TriggerSpawnInterval` 다. 변이: `touch` 의 빠짐 검사를 지우면 첫 단언이 진다.
 */
SW_TEST_CASE( ZoneTest, SpawnInsideIgnoreWaitsForTheWalkIn )
{
    ZoneFixture fixture;
    ZoneProfile profile;
    profile._listModule.push_back( ZoneFixture::makeModule( "root", "Action", {
                                                                               {"on",                                    "Enter"},
                                                                               {"do", "ability.applyEffect(effect=GE_Test_Root)"}
    } ) );
    ZoneCompiledProfile compiled;
    SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

    ZoneTracker tracker;
    tracker.setIgnoreSpawnInside( true );
    tracker.markAppeared( fixture._manager ); // 볼륨이 막 섰다(시작 · 셀 올라옴 · 다시 켜짐) — 대상은 이미 안이다
    for ( uint32 frame = 0; frame < 2 * static_cast<uint32>( TriggerSpawnInterval::kFrames ); ++frame )
    {
        fixture.runInside( tracker, compiled, "volume:Arrival", 1.0f, 1.0f / 60.0f );
        fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( tracker.findOccupancy( fixture.hero().getHandle() ) == nullptr );
    SW_EXPECT_EQUAL( 0u, fixture._pHero->effects().getCount() );

    fixture.leave( tracker, compiled, "volume:Arrival" );
    fixture.runInside( tracker, compiled, "volume:Arrival", 1.0f, 1.0f / 60.0f ); // 걸어 들어왔다
    SW_EXPECT_TRUE( tracker.findOccupancy( fixture.hero().getHandle() ) != nullptr );
    SW_EXPECT_EQUAL( 1u, fixture._pHero->effects().getCount() );
    vector<ZoneLogEntry> listLog;
    ZoneTrackerTestAccess::collectEventLog( tracker, listLog );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listLog.size() ) );
    SW_EXPECT_TRUE( listLog[0]._event == ZoneEvent::Enter );
}

/** @brief [ZoneTest] 나타남 Ignore: 창이 지난 뒤 걸어 들어온 대상은 진입하고, 안에서 태어난 오브젝트(스폰 · 부활)는 대상이 아니다. 기본(Activate)은 태어난 것도 진입한다 */
SW_TEST_CASE( ZoneTest, SpawnInsideIgnoreSkipsABodyBornInside )
{
    ZoneFixture         fixture;
    ZoneCompiledProfile compiled; // 빈 프로필 — 대상 기록만 본다
    ZoneTracker         ignoreTracker;
    ZoneTracker         activateTracker;
    ignoreTracker.setIgnoreSpawnInside( true );
    ignoreTracker.markAppeared( fixture._manager );
    activateTracker.markAppeared( fixture._manager );
    for ( uint32 frame = 0; frame <= static_cast<uint32>( TriggerSpawnInterval::kFrames ) + 1; ++frame )
    {
        fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
        fixture.leave( ignoreTracker, compiled, "volume:Arrival" ); // 밖에 있는 동안 창이 지난다
    }
    GameObject* pBorn = fixture._manager.createGameObject( hashed_string( "Born" ) );
    for ( ZoneTracker* pTracker : { &ignoreTracker, &activateTracker } )
    {
        ZoneSample sample;
        pTracker->beginFrame();
        pTracker->touch( fixture.hero(), sample ); // 걸어 들어왔다(창 전에 있던 오브젝트)
        pTracker->touch( *pBorn, sample );         // 안에서 태어났다
        pTracker->dispatchOverlapEvents( fixture._manager, compiled, ActionSource{ hashed_string( "volume:Arrival" ), GameObjectHandle{} }, 1.0f / 60.0f );
    }
    SW_EXPECT_TRUE( ignoreTracker.findOccupancy( fixture.hero().getHandle() ) != nullptr );
    SW_EXPECT_TRUE( ignoreTracker.findOccupancy( pBorn->getHandle() ) == nullptr );
    SW_EXPECT_TRUE( activateTracker.findOccupancy( pBorn->getHandle() ) != nullptr );
}

/**
 * @brief [ZoneTest] 판정 자리: 넷 월드마다 대상은 같이 기록하지만 Server 모듈(할 일 — 이펙트)은 서버 월드만 부른다. 종류마다의 판정 자리를 고정한다
 * @details 변이: `ZoneTracker::dispatch` 의 판정 자리 거름을 지우면 클라이언트 월드의 이펙트 수 단언이 진다.
 */
SW_TEST_CASE( ZoneTest, ServerModulesRunOnlyOnTheServerWorld )
{
    const pair<const utf8*, GameplayAuthority> arrType[] = {
        {        "Action", GameplayAuthority::Server},
        {    "Blackboard", GameplayAuthority::Server},
        {       "NavArea", GameplayAuthority::Server},
        {  "PhysicsField",  GameplayAuthority::Local},
        {"SurfaceChannel",  GameplayAuthority::Local},
        {  "SurfaceStamp",  GameplayAuthority::Local},
    };
    for ( const pair<const utf8*, GameplayAuthority>& type : arrType )
    {
        const IZoneBehavior* pProcessor = ZoneBehaviorRegistry::find( type.first );
        SW_REQUIRE_NOT_NULL( pProcessor );
        SW_EXPECT_TRUE_MSG( pProcessor->getAuthority() == type.second, type.first );
    }

    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        ZoneFixture             fixture;
        SceneNetLinkTestBinding link( fixture._manager, role ); // 매니저보다 먼저 사라진다
        ZoneProfile             profile;
        profile._listModule.push_back( ZoneFixture::makeModule( "root", "Action", {
                                                                                   {"on",                                    "Enter"},
                                                                                   {"do", "ability.applyEffect(effect=GE_Test_Root)"}
        } ) );
        ZoneCompiledProfile compiled;
        SW_REQUIRE_TRUE( compiled.compile( profile, "test", &fixture._catalog ) );

        ZoneTracker tracker;
        fixture.runInside( tracker, compiled, "volume:Swamp", 1.0f, 0.1f );
        SW_EXPECT_TRUE( tracker.findOccupancy( fixture.hero().getHandle() ) != nullptr ); // 겹침 · 대상 기록은 양쪽
        SW_EXPECT_EQUAL( role == NetPeerRole::Server ? 1u : 0u, fixture._pHero->effects().getCount() );
    }
}

/**
 * @brief [ZoneTest] 바닥 셀이 내려가 물리가 쥔 몸(`PhysicsComponent::_bStreamingHeld`)은 지역 후보가 아니다 — 물리 트리거가 바디를 놓아 이탈을 내는 것과 같은 규칙이고, 셀이 올라 풀리면 다시 후보다
 * @details 변이: `ZoneOccupantIndex` 의 거름을 `isPendingDestroy` 로 되돌리면 쥔 동안에도 후보로 남아 지역과 물리 트리거가 엇갈린다.
 */
SW_TEST_CASE( ZoneTest, StreamingHeldBodyIsNotAnOccupant )
{
    // 셀 (0,0)(한 변 10 m, 반경 6 m)에 표시 엔티티 하나 — 그 셀에 문서의 조각이 있어 내려가 있으면 바닥이 없다.
    SceneDocument doc{};
    doc._name                                        = "ZoneHold";
    doc._sceneSettings._bStreaming                   = true;
    doc._sceneSettings._cellGrid._cellSize           = 10.0f;
    doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
    doc._sceneSettings._unloadMargin                 = 0.0f;
    doc._sceneSettings._maxCellLoadsPerFrame         = 4;
    doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
    doc._bValid                                      = true;
    SceneDocument::StreamingCell cell{};
    cell._cell = StreamingCellCoord{ 0, 0 };
    cell._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Marker", "2,0,2" ) );
    doc._listStreamingCell.push_back( std::move( cell ) );

    Scene scene{ "ZoneHold" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    const auto               setSource = [&streaming]( const float3& position )
    {
        const StreamingSource source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
        SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
    };
    setSource( float3{ 500.0f, 0.0f, 500.0f } ); // 셀 (0,0) 은 반경 밖이다

    GameObject* pObject = objects.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    pObject->setAlwaysLoaded( true );
    RigidBodyComponent* pCrate = pObject->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pCrate );
    PhysicsShapeDesc3D box;
    box._halfExtents = float3{ 0.25f, 0.25f, 0.25f };
    pCrate->setShape( box );
    pCrate->setBodyType( PhysicsBodyType::Dynamic );
    pCrate->setMass( 1.0f );
    pCrate->setLocalPosition( float3{ 5.0f, 5.0f, 5.0f } ); // 받쳐 줄 것이 없다
    ZoneOccupantIndex::addLayerReader( objects );           // 볼륨 하나가 읽는 자리
    objects.beginPlay();
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        objects.update( GameSeconds{ 1.0f / 60.0f } );
    }

    vector<Component*>            listKey;
    vector<ZoneOccupantCandidate> listCandidate;
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::read<bool>( *pCrate, kStreamingHeldField ) );
    ZoneOccupantIndex::queryCandidates( objects, 4.0f, 4.0f, 4.0f, 6.0f, 6.0f, listKey, listCandidate );
    SW_EXPECT_TRUE( listCandidate.empty() );

    setSource( float3{ 5.0f, 0.0f, 5.0f } ); // 셀이 올라 풀린다
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        objects.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_REQUIRE_FALSE( test::ReflectedFieldRead::read<bool>( *pCrate, kStreamingHeldField ) );
    ZoneOccupantIndex::queryCandidates( objects, 4.0f, 4.0f, 4.0f, 6.0f, 6.0f, listKey, listCandidate );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listCandidate.size() );
    SW_EXPECT_TRUE( listCandidate[0]._pBody == pCrate );
    ZoneOccupantIndex::removeLayerReader( objects );
}

/** @brief [ZoneTest] 미리 읽기: 프로필의 모듈 매개변수 · 경우 동작이 가리키는 프리팹을 낸다 */
SW_TEST_CASE( ZoneTest, ProfileListsSpawnedPrefabs )
{
    ZoneProfile     profile;
    ZoneBehaviorDef module;
    ZoneCaseDef     caseDef;
    caseDef._do = "object.replace(prefab=game/test/a.prefab.xml)";
    module._listCase.push_back( caseDef );
    ZoneParamDef param;
    param._name  = hashed_string( "do" );
    param._value = "object.spawn(prefab=game/test/b.prefab.xml)";
    module._listParam.push_back( param );
    profile._listModule.push_back( module );
    vector<string> listPath;
    profile.collectReferencedAssetPaths( listPath );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ "game/test/b.prefab.xml", "game/test/a.prefab.xml" } ) );
}

SW_TEST_FILE_END()
