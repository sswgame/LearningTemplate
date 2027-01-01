#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedStationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNeedSet )

using namespace sw;

namespace
{
    /** @struct NeedsComponentTestAccess @brief `NeedsComponent` 의 비공개 값을 테스트에 엽니다. */
    struct NeedsComponentTestAccess
    {
        static constexpr const utf8* kActionCountField = "_actionCount";
        static constexpr const utf8* kApplyBodyChannels = "applyBodyChannels";
        static constexpr const utf8* kNeedsField = "_needs";
        static constexpr const utf8* kFindUsableCatalog = "findUsableCatalog";

        static int32 getActionCount( const NeedsComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kActionCountField ); }
        [[nodiscard]] static bool setNeedRatio( NeedsComponent& self, const hashed_string& needID, float32 ratio )
        {
            const NeedCatalog* pCatalog = test::ReflectedMethod<const NeedCatalog *()>::call( self, kFindUsableCatalog );
            const NeedDef*     pDef     = pCatalog != nullptr ? pCatalog->findNeed( needID ) : nullptr;
            if ( pDef == nullptr )
                return false;
            test::ReflectedFieldRead::edit<NeedSet>( self, kNeedsField ).setValue( *pCatalog, needID, pDef->_max * ratio );
            test::ReflectedMethod<void( const NeedCatalog &, TickContext * )>::call( self, kApplyBodyChannels, *pCatalog, nullptr );
            return true;
        }
    };
} // namespace

constexpr float32 kNeedTolerance = MathUtil::kCoarseEpsilon;

constexpr const utf8* kNeedsXML = R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.5" rate="-4" bufferMax="20">
    <Stage id="starving" from="0" to="0.2" effect="fx.starving">
      <Modifier name="moveSpeed" value="0.5"/>
      <Drift need="mood" rate="-6"/>
    </Stage>
  </Need>
  <Need id="warmth" max="100">
    <Stress input="cold" rate="2"/>
  </Need>
  <Need id="mood" max="100" startRatio="0.8" rate="10" recoveryDelayUnits="1">
    <Stress input="noise" rate="5"/>
  </Need>
  <Action id="eat.bread" spoilAfter="24" spoiled="eat.moldy"><Change need="hunger" amount="30" buffer="10"/></Action>
  <Action id="eat.moldy"><Change need="hunger" amount="10"/><Change need="mood" amount="-20"/></Action>
  <Action id="campfire"><Change need="warmth" amount="40"/></Action>
</NeedCatalog>)";

struct NeedSetFixture
{
    NeedCatalog _catalog{};
    NeedSet     _needs{};

    NeedSetFixture()
    {
        SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kNeedsXML, "NeedTest" ) );
        _needs.reset( _catalog );
    }

    float32 get( const utf8* pNeed ) const { return _needs.getValue( hashed_string( pNeed ) ); }
    void    advance( float32 elapsed, float32 cold = 0.0f, float32 noise = 0.0f )
    {
        NeedSet::Environment environment{};
        environment.set( hashed_string( "cold" ), cold );
        environment.set( hashed_string( "noise" ), noise );
        _needs.advance( _catalog, elapsed, environment );
    }
};

SW_TEST_CASE( NeedSetTest, DecayStressAndDelayedRecovery )
{
    NeedSetFixture fixture;
    SW_EXPECT_NEAR( 50.0f, fixture.get( "hunger" ), kNeedTolerance );
    SW_EXPECT_NEAR( 80.0f, fixture.get( "mood" ), kNeedTolerance );

    fixture.advance( 2.0f, 5.0f ); // 허기 -8, 추위 5 x 2 x 2 = -20, 기분은 처음부터 지연이 끝난 상태라 바로 차 최대에 닿는다
    SW_EXPECT_NEAR( 42.0f, fixture.get( "hunger" ), kNeedTolerance );
    SW_EXPECT_NEAR( 80.0f, fixture.get( "warmth" ), kNeedTolerance );
    SW_EXPECT_NEAR( 100.0f, fixture.get( "mood" ), kNeedTolerance );

    fixture.advance( 1.0f, 0.0f, 2.0f ); // 소음 -10
    SW_EXPECT_NEAR( 90.0f, fixture.get( "mood" ), kNeedTolerance );
    fixture.advance( 0.5f ); // 지연 1 안이라 차지 않는다
    SW_EXPECT_NEAR( 90.0f, fixture.get( "mood" ), kNeedTolerance );
    fixture.advance( 1.0f ); // 지연이 끝난 뒤의 0.5 만큼만 찬다
    SW_EXPECT_NEAR( 95.0f, fixture.get( "mood" ), kNeedTolerance );
}

/** @brief [NeedSetTest] 옷 · 차폐복(`reducedBy`)은 환경 압박을 그만큼 줄이고, 남는 쪽이 없어도 압박이 회복으로 뒤집히지 않습니다. */
SW_TEST_CASE( NeedSetTest, StressIsReducedByProtection )
{
    NeedCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<NeedCatalog><Need id="warmth" max="100" startRatio="0.5"><Stress input="cold" rate="10" reducedBy="insulation"/></Need></NeedCatalog>)", "NeedTest" ) );
    NeedSet needs;
    needs.reset( catalog );
    const hashed_string warmth( "warmth" );
    NeedSet::Environment environment{};
    environment.set( hashed_string( "cold" ), 2.0f );
    environment.set( hashed_string( "insulation" ), 1.5f );
    needs.advance( catalog, 1.0f, environment ); // (2 - 1.5) x 10
    SW_EXPECT_NEAR( 45.0f, needs.getValue( warmth ), kNeedTolerance );
    environment.set( hashed_string( "insulation" ), 5.0f );
    needs.advance( catalog, 1.0f, environment );
    SW_EXPECT_NEAR( 45.0f, needs.getValue( warmth ), kNeedTolerance );
}

SW_TEST_CASE( NeedSetTest, BufferStagesDriftAndModifiers )
{
    NeedSetFixture      fixture;
    const hashed_string needID( "hunger" );
    SW_REQUIRE_TRUE( fixture._needs.applyAction( fixture._catalog, hashed_string( "eat.bread" ) ) );
    SW_EXPECT_NEAR( 80.0f, fixture.get( "hunger" ), kNeedTolerance );
    fixture.advance( 1.0f ); // 여분 10 에서 4 를 깎아 값은 그대로다
    SW_EXPECT_NEAR( 80.0f, fixture.get( "hunger" ), kNeedTolerance );
    SW_EXPECT_NEAR( 1.0f, fixture._needs.computeModifier( fixture._catalog, hashed_string( "moveSpeed" ) ), kNeedTolerance );

    fixture._needs.setValue( fixture._catalog, needID, 10.0f );
    const NeedLevelDef* pStage = fixture._needs.findStage( fixture._catalog, needID );
    SW_REQUIRE_TRUE( pStage != nullptr );
    SW_EXPECT_TRUE( pStage->_effect == hashed_string( "fx.starving" ) );
    SW_EXPECT_NEAR( 0.5f, fixture._needs.computeModifier( fixture._catalog, hashed_string( "moveSpeed" ) ), kNeedTolerance );
    fixture._needs.setValue( fixture._catalog, hashed_string( "mood" ), 50.0f );
    fixture.advance( 1.0f ); // 굶는 단계의 Drift -6 과 저절로 차는 10 이 합쳐 +4
    SW_EXPECT_NEAR( 54.0f, fixture.get( "mood" ), kNeedTolerance );
}

/** @brief [NeedSetTest] 단계 `Drift` 는 걸음을 시작할 때의 값으로 정하므로 수치를 적은 순서에 결과가 달라지지 않습니다. */
SW_TEST_CASE( NeedSetTest, DriftDoesNotDependOnNeedOrder )
{
    constexpr const utf8* kArrXML[] = {
        R"(<NeedCatalog><Need id="a" startRatio="0.5" rate="-10"><Stage id="s" from="0" to="0.45"><Drift need="b" rate="-20"/></Stage></Need><Need id="b"/></NeedCatalog>)",
        R"(<NeedCatalog><Need id="b"/><Need id="a" startRatio="0.5" rate="-10"><Stage id="s" from="0" to="0.45"><Drift need="b" rate="-20"/></Stage></Need></NeedCatalog>)",
    };
    for ( const utf8* pXML : kArrXML )
    {
        NeedCatalog catalog;
        SW_REQUIRE_TRUE( catalog.loadFromDetachedText( pXML, "NeedTest" ) );
        NeedSet needs;
        needs.reset( catalog );
        needs.advance( catalog, 1.0f, NeedSet::Environment{} ); // a 50 -> 40. 걸음 시작의 a 는 단계 밖이라 b 는 그대로다
        SW_EXPECT_NEAR( 100.0f, needs.getValue( hashed_string( "b" ) ), kNeedTolerance );
        needs.advance( catalog, 1.0f, NeedSet::Environment{} );
        SW_EXPECT_NEAR( 80.0f, needs.getValue( hashed_string( "b" ) ), kNeedTolerance );
    }
}

SW_TEST_CASE( NeedSetTest, SpoiledFoodAndAutonomy )
{
    NeedSetFixture fixture;
    SW_REQUIRE_TRUE( fixture._needs.applyAction( fixture._catalog, hashed_string( "eat.bread" ), 1.0f, 30.0f ) ); // 24 를 넘겨 상했다
    SW_EXPECT_NEAR( 60.0f, fixture.get( "hunger" ), kNeedTolerance );
    SW_EXPECT_NEAR( 60.0f, fixture.get( "mood" ), kNeedTolerance );
    SW_EXPECT_FALSE( fixture._needs.applyAction( fixture._catalog, hashed_string( "none" ) ) );

    fixture._needs.setValue( fixture._catalog, hashed_string( "warmth" ), 10.0f );
    const NeedActionDef* pHeat = fixture._catalog.findAction( hashed_string( "campfire" ) );
    const NeedActionDef* pSpoiled    = fixture._catalog.findAction( hashed_string( "eat.moldy" ) );
    SW_REQUIRE_TRUE( pHeat != nullptr && pSpoiled != nullptr );
    SW_EXPECT_NEAR( 0.36f, fixture._needs.computeActionScore( fixture._catalog, *pHeat ), kNeedTolerance ); // 40 % 를 채운다 × 부족 0.9
    SW_EXPECT_NEAR( 0.0f, fixture._needs.computeActionScore( fixture._catalog, *pSpoiled ), kNeedTolerance );     // 상한 음식은 고르지 않는다
}

SW_TEST_CASE( NeedSetTest, StateRoundTripAndCatalogMismatch )
{
    NeedSetFixture fixture;
    fixture.advance( 3.0f, 1.0f );
    NeedSet restored;
    SW_EXPECT_TRUE( StateBytesTestUtil::roundTrips( fixture._needs, restored ) );
    SW_EXPECT_TRUE( restored.isMatching( fixture._catalog ) );

    NeedCatalog other;
    SW_REQUIRE_TRUE( other.loadFromDetachedText( R"(<NeedCatalog><Need id="thirst"/></NeedCatalog>)", "NeedTest" ) );
    SW_EXPECT_FALSE( restored.isMatching( other ) );
}

SW_TEST_CASE( NeedSetTest, BodyChannelFollowsTheNeedInSteps )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText(
        R"(<NeedCatalog><Need id="weight" max="100" startRatio="0.5"/><BodyChannel need="weight" channel="Body.Weight" atZero="-1" atOne="1" step="0.25"/></NeedCatalog>)", "NeedTest" ) );
    SW_REQUIRE_TRUE( needs.getBodyChannels().size() == 1 );
    const NeedBodyChannelDef& channel = needs.getBodyChannels().front();
    SW_EXPECT_NEAR( 0.0f, channel.computeValue( 0.5f ), kNeedTolerance );
    SW_EXPECT_NEAR( 0.0f, channel.computeValue( 0.55f ), kNeedTolerance );
    SW_EXPECT_NEAR( 0.5f, channel.computeValue( 0.75f ), kNeedTolerance );
    SW_EXPECT_NEAR( 1.0f, channel.computeValue( 2.0f ), kNeedTolerance );

    GameObjectManager             manager;
    GameObject*                   pObject     = manager.createGameObject( hashed_string( "Villager" ) );
    CharacterAppearanceComponent* pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    NeedsComponent*               pNeeds      = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    SW_EXPECT_FALSE( pAppearance->findRuntimeBodyChannel( "Body.Weight" ).has_value() );
    SW_REQUIRE_TRUE( NeedsComponentTestAccess::setNeedRatio( *pNeeds, hashed_string( "weight" ), 1.0f ) );
    SW_REQUIRE_TRUE( pAppearance->findRuntimeBodyChannel( "Body.Weight" ).has_value() );
    SW_EXPECT_NEAR( 1.0f, *pAppearance->findRuntimeBodyChannel( "Body.Weight" ), kNeedTolerance );
    SW_EXPECT_FALSE( NeedsComponentTestAccess::setNeedRatio( *pNeeds, hashed_string( "nothing" ), 1.0f ) );
}

SW_TEST_CASE( NeedSetTest, CatalogRefusesRepeatedBodyChannel )
{
    SW_EXPECT_LOG( "NeedCatalog.DuplicateBodyChannel" );
    NeedCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<NeedCatalog><Need id="weight"/><BodyChannel need="weight" channel="Body.Weight"/><BodyChannel need="weight" channel="Body.Weight"/></NeedCatalog>)", "NeedTest" ) );
}

SW_TEST_CASE( NeedSetTest, CatalogRefusesBrokenReferences )
{
    SW_EXPECT_LOG( "NeedCatalog.RefusedNeed" );
    SW_EXPECT_LOG( "NeedCatalog.RefusedAction" );
    SW_EXPECT_LOG( "NeedCatalog.UnknownDriftNeed" );
    SW_EXPECT_LOG( "NeedCatalog.UnknownSpoiledAction" );
    NeedCatalog catalog;
    for ( const utf8* pXML :{ R"(<NeedCatalog><Need id="a"/><Need id="a"/></NeedCatalog>)",
                               R"(<NeedCatalog><Need id="a"/><Action id="x"><Change need="b" amount="1"/></Action></NeedCatalog>)",
                               R"(<NeedCatalog><Need id="a"><Stage id="s" from="0" to="1"><Drift need="b" rate="1"/></Stage></Need></NeedCatalog>)",
                               R"(<NeedCatalog><Need id="a"/><Action id="x" spoiled="y"/></NeedCatalog>)" } )
    {
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pXML, "NeedTest" ) );
    }
}

/** @brief [NeedSetTest] 모르는 자식 줄(수치 · 단계 · 행동 아래의 오타)은 조용히 버리지 않고 파일째 거절합니다. */
SW_TEST_CASE( NeedSetTest, CatalogRefusesUnknownChildRows )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    NeedCatalog catalog;
    for ( const utf8* pXML : { R"(<NeedCatalog><Need id="a"><Stgae id="s"/></Need></NeedCatalog>)",
                               R"(<NeedCatalog><Need id="a"><Stage id="s"><Drfit need="a" rate="1"/></Stage></Need></NeedCatalog>)",
                               R"(<NeedCatalog><Need id="a"/><Action id="x"><Chagne need="a" amount="1"/></Action></NeedCatalog>)" } )
    {
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pXML, "NeedTest" ) );
    }
}

SW_TEST_CASE( NeedsComponentTest, StageEffectFollowsTheValue )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( kNeedsXML, "NeedTest" ) );
    AbilityCatalog effects;
    SW_REQUIRE_TRUE( effects.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="fx.starving" durationPolicy="Infinite"/></AbilityCatalog>)", "NeedTest" ) );

    GameObjectManager       manager;
    GameObject*             pObject    = manager.createGameObject( hashed_string( "Villager" ) );
    AbilitySystemComponent* pAbilities = pObject->addComponent<AbilitySystemComponent>();
    NeedsComponent*         pNeeds     = pObject->addComponent<NeedsComponent>();
    pAbilities->setCatalog( &effects );
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );

    TickContext context{ *pObject, GameSeconds{ 480.0f } }; // 기본 60 초가 한 단위라 8 단위다: 허기 50 - 32 = 18
    pNeeds->onTick( context );
    SW_EXPECT_EQUAL( 1u, pAbilities->effects().getCount() );
    pNeeds->onTick( context ); // 겹쳐 걸지 않는다
    SW_EXPECT_EQUAL( 1u, pAbilities->effects().getCount() );

    SW_REQUIRE_TRUE( pNeeds->applyAction( hashed_string( "eat.bread" ) ) );
    TickContext shortTick{ *pObject, GameSeconds{ 1.0f } };
    pNeeds->onTick( shortTick );
    SW_EXPECT_EQUAL( 0u, pAbilities->effects().getCount() );
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
}

/** @brief [NeedsComponentTest] 따라잡기는 데이터가 켠 컴포넌트만 내려가 있던 시간을 흘립니다. */
SW_TEST_CASE( NeedsComponentTest, CatchUpAdvancesOnlyWhenTheDataAsksForIt )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( kNeedsXML, "NeedTest" ) );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Villager" ) );
    NeedsComponent*   pNeeds  = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    const hashed_string needID( "hunger" );

    pNeeds->catchUpTime( GameSeconds{ 480.0f } );
    SW_EXPECT_NEAR( 50.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );

    test::ReflectedFieldRead::write( *pNeeds, "_bCatchUp", uint8{ SW_TRUE } );
    pNeeds->catchUpTime( GameSeconds{ 480.0f } ); // 기본 60 초가 한 단위라 8 단위: 50 - 32
    SW_EXPECT_NEAR( 18.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );
}

/** @brief [NeedsComponentTest] 시간이 걸리는 자율 행동은 그 시간이 지난 뒤에 효과를 내고, 하는 동안 다시 고르지 않습니다. */
SW_TEST_CASE( NeedsComponentTest, AutonomousActionTakesItsDuration )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="cook" timeUnits="2"><Change need="hunger" amount="50"/></Action>
</NeedCatalog>)",
                                                 "NeedTest" ) );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Villager" ) );
    NeedsComponent*   pNeeds  = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
    test::ReflectedFieldRead::write( *pNeeds, "_secondsPerUnit", 1.0f );
    manager.beginPlay();
    const hashed_string needID( "hunger" );

    manager.update( GameSeconds{ 0.5f } ); // 고른다
    manager.update( GameSeconds{ 0.5f } );
    manager.update( GameSeconds{ 0.5f } );
    manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 20.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );
    SW_EXPECT_EQUAL( 0, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
    manager.update( GameSeconds{ 0.5f } ); // 고른 뒤 2 단위
    SW_EXPECT_NEAR( 70.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
}

/** @brief [NeedsComponentTest] 점수 / (1 + 감쇠 × 거리) 가 높은 자리를 차지하고, 차 있는 자리의 행동은 선 자리에서 하지 않으며, 끝나면 슬롯을 비웁니다. */
SW_TEST_CASE( NeedsComponentTest, AutonomyClaimsTheBestStationAndReturnsTheSlot )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="snack"><Change need="hunger" amount="10"/></Action>
  <Action id="meal" timeUnits="2" distanceFalloff="0.1"><Change need="hunger" amount="50"/></Action>
  <Action id="feast" stationRequired="true"><Change need="hunger" amount="70"/></Action>
</NeedCatalog>)",
                                                 "NeedTest" ) );
    GameObjectManager manager;
    const auto        addSeat = [&manager]( const utf8* pName, float32 x ) -> SmartObjectComponent&
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ x, 0.0f, 0.0f } );
        NeedStationComponent* pStation = pObject->addComponent<NeedStationComponent>();
        test::ReflectedFieldRead::edit<vector<NeedStationOffer>>( *pStation, "_listOffer" ).emplace_back()._action = hashed_string( "meal" );
        SmartObjectDef seat;
        seat._id = hashed_string( "Stool" );
        seat._listSlot.emplace_back();
        SmartObjectComponent* pSmartObject = pObject->addComponent<SmartObjectComponent>();
        pSmartObject->setDefinition( seat );
        return *pSmartObject;
    };
    const auto addVillager = [&manager, &needs]( const utf8* pName ) -> NeedsComponent&
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        (void)pObject->addComponent<SceneComponent>();
        NeedsComponent* pNeeds = pObject->addComponent<NeedsComponent>();
        pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
        test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
        test::ReflectedFieldRead::write( *pNeeds, "_secondsPerUnit", 1.0f );
        test::ReflectedFieldRead::write( *pNeeds, "_stationReach", 20.0f ); // 걷지 않는 주민이 두 자리에 모두 닿는다
        return *pNeeds;
    };
    const SmartObjectComponent& nearSeat = addSeat( "NearStool", 2.0f );
    const SmartObjectComponent& farSeat  = addSeat( "FarStool", 8.0f );
    NeedsComponent&             first     = addVillager( "First" );
    NeedsComponent&             second    = addVillager( "Second" );
    NeedsComponent&             third     = addVillager( "Third" );
    manager.beginPlay();

    manager.update( GameSeconds{ 0.5f } ); // 만든 차례로 고른다
    SW_EXPECT_TRUE( nearSeat.findSlotOf( first.getOwner() ).has_value() );
    SW_EXPECT_TRUE( farSeat.findSlotOf( second.getOwner() ).has_value() );
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( third ) ); // 선 자리의 snack(feast 는 자리가 있어야 한다)
    SW_EXPECT_NEAR( 30.0f, third.getNeeds().getValue( hashed_string( "hunger" ) ), kNeedTolerance );
    for ( int32 step = 0; step < 4; ++step )
    {
        manager.update( GameSeconds{ 0.5f } );
    }
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( first ) );
    SW_EXPECT_NEAR( 70.0f, second.getNeeds().getValue( hashed_string( "hunger" ) ), kNeedTolerance );
    SW_EXPECT_FALSE( nearSeat.findSlotOf( first.getOwner() ).has_value() );
    SW_EXPECT_FALSE( farSeat.findSlotOf( second.getOwner() ).has_value() );
}

/** @brief [NeedsComponentTest] 한 자리의 줄은 조건이 맞는 것만 후보입니다. */
SW_TEST_CASE( NeedsComponentTest, StationOffersFollowTheirConditions )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="bread" stationRequired="true"><Change need="hunger" amount="10"/></Action>
  <Action id="soup" stationRequired="true"><Change need="hunger" amount="50"/></Action>
</NeedCatalog>)",
                                                 "NeedTest" ) );
    const TagID       cold = "Feeling.Cold"_tag; // 조건을 읽기 전에 선언한다 — 선언되지 않은 태그를 묻는 조건은 읽기 오류다
    GameObjectManager manager;
    GameObject*       pStation = manager.createGameObject( hashed_string( "Stove" ) );
    (void)pStation->addComponent<SceneComponent>();
    vector<NeedStationOffer>& listOffer = test::ReflectedFieldRead::edit<vector<NeedStationOffer>>( *pStation->addComponent<NeedStationComponent>(), "_listOffer" );
    listOffer.emplace_back()._action = hashed_string( "soup" );
    listOffer.back()._when           = "tag(Feeling.Cold)";
    listOffer.emplace_back()._action = hashed_string( "bread" );

    GameObject* pVillager = manager.createGameObject( hashed_string( "Villager" ) );
    (void)pVillager->addComponent<SceneComponent>();
    NeedsComponent* pNeeds = pVillager->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
    manager.beginPlay();
    const hashed_string needID( "hunger" );

    manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 30.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );
    pVillager->addTag( cold );
    manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 80.0f, pNeeds->getNeeds().getValue( needID ), kNeedTolerance );
}

/** @brief [NeedsComponentTest] 날씨 조건의 줄은 판의 지금 날씨를 따라 열립니다. */
SW_TEST_CASE( NeedsComponentTest, StationOffersFollowTheWeather )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="soup" stationRequired="true"><Change need="hunger" amount="10"/></Action>
</NeedCatalog>)",
                                                 "NeedTest" ) );
    const shared_ptr<WeatherCatalog> pWeathers = make_shared<WeatherCatalog>();
    SW_REQUIRE_TRUE( pWeathers->loadFromDetachedText( R"(<WeatherCatalog>
  <Weather id="Clear" minDuration="100000" maxDuration="100000"/>
  <Weather id="Storm" weight="0" minDuration="100000" maxDuration="100000"/>
</WeatherCatalog>)",
                                                      "NeedTest" ) );
    GameObjectManager   manager;
    GameStateComponent* pState = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    GameStateDesc       settings{};
    settings._pWeatherCatalog = pWeathers;
    SW_REQUIRE_TRUE( pState->initialize( settings ) == GameStateInitResult::Fresh );

    GameObject* pStation = manager.createGameObject( hashed_string( "Stove" ) );
    (void)pStation->addComponent<SceneComponent>();
    NeedStationOffer& offer = test::ReflectedFieldRead::edit<vector<NeedStationOffer>>( *pStation->addComponent<NeedStationComponent>(), "_listOffer" ).emplace_back();
    offer._action           = hashed_string( "soup" );
    offer._when             = "weather(Storm)";

    GameObject* pVillager = manager.createGameObject( hashed_string( "Villager" ) );
    (void)pVillager->addComponent<SceneComponent>();
    NeedsComponent* pNeeds = pVillager->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
    manager.beginPlay();

    manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_EQUAL( 0, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
    pState->getWeather().forceWeather( hashed_string( "Storm" ) );
    manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
}

SW_TEST_FILE_END()
