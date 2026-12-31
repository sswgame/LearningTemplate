/**
 * @file TestStateChangeHistorySubsystem.cpp
 * @brief 상태 변경 이력 테스트 — 겹쳐 세기 · 종류마다의 상한과 켜기 · 첫 지정 제외 · 바꾼 코드 고르기, 그리고 머티리얼 · 파라미터 묶음 · 메시 · 동작이 앞뒤 값을 알리는지(nogpu). 블랙보드는 게임 층이라 `Test/Unit/Dev/Game/Character/AI/TestBlackboardHistory.cpp` 가 본다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Diagnostics/StateChangeHistorySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStateChangeHistorySubsystem )

using namespace sw;

namespace
{
    /** @struct StateChangeHistorySubsystemTestAccess @brief `StateChangeHistorySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StateChangeHistorySubsystemTestAccess
    {
        static constexpr const utf8* kFindCallerLine = "findCallerLine";

        static string_view findCallerLine( string_view stackText ) { return test::ReflectedMethod<string_view( string_view )>::callStatic<StateChangeHistorySubsystem>( kFindCallerLine, stackText ); }
    };

    struct StateChangeHistoryTestUtil
    {
        static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Tracked" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_staticSwitches>
   <item name="Detail" keyword="MATERIAL_DETAIL" keywordOff="MATERIAL_PLAIN" bEnabled="0" bShaderFeature="0"/>
  </_staticSwitches>
 </_permutations>
</MaterialDef>
)";

        static StateChange makeChange( const void* pOwner, string_view previous, string_view current )
        {
            StateChange change{};
            change._pOwner    = pOwner;
            change._ownerName = "Tracked";
            change._name      = hashed_string( "_roughness" );
            change._previous  = previous;
            change._current   = current;
            return change;
        }

        /** @brief 엔진 기록부의 가장 최근 줄입니다. 줄이 없으면 빈 줄입니다. */
        static StateChangeHistorySubsystem::Record takeLatest( StateChangeHistorySubsystem& history )
        {
            vector<StateChangeHistorySubsystem::Record> listRecord;
            history.copyRecords( listRecord );
            history.clear();
            return listRecord.empty() ? StateChangeHistorySubsystem::Record{} : listRecord.front();
        }
    };

    /** @brief 엔진 기록부를 켜고, 범위 끝에서 끄고 비웁니다(다른 케이스의 세터가 스택을 잡지 않게). */
    class ScopedStateRecording
    {
    public:
        explicit ScopedStateRecording( StateChangeHistorySubsystem& history )
            : _history{ history }
        {
            _history.clear();
            _history.setAllRecording( true );
        }
        ~ScopedStateRecording()
        {
            _history.setAllRecording( false );
            _history.clear();
        }
        ScopedStateRecording( const ScopedStateRecording& )            = delete;
        ScopedStateRecording& operator=( const ScopedStateRecording& ) = delete;

    private:
        StateChangeHistorySubsystem& _history;
    };

    ActionResult runHistoryTestAction( ActionContext& /*context*/, const EmptyParams& /*params*/ )
    {
        return ActionResult::Succeeded;
    }

    SW_GAME_ACTION( HistoryTestAction, "test.historyTestAction", EmptyParams, &runHistoryTestAction );
} // namespace

/**
 * @brief [StateChangeHistoryTest] 같은 자리의 되풀이는 한 줄에 겹치고(마지막 앞뒤 값), 다른 객체는 새 줄이다. 처음 지정한 머티리얼은 적지 않는다
 * @details 변이: 겹치지 않으면 애니메이션 하나가 기록 전체를 밀어낸다 — 줄 수 단언이 진다.
 */
SW_TEST_CASE( StateChangeHistoryTest, RepeatedChangesFromOnePlaceShareARecord )
{
    using Util = StateChangeHistoryTestUtil;
    StateChangeHistorySubsystem history;
    const int32                    arrOwner[2]{};
    const utf8* const              arrValue[4]{ "1", "0.75", "0.5", "0.25" };
    // 같은 자리는 반환 주소로 견준다 — 컴파일러가 세 걸음을 펼치면 호출 자리가 셋이 된다. https://clang.llvm.org/docs/LanguageExtensions.html#loop-unrolling
#if defined( SW_COMPILER_CLANG )
    #pragma clang loop unroll( disable )
#endif
    for ( uint32 step = 0; step < 3; ++step )
    {
        history.getStateChangeListener().recordStateChange( Util::makeChange( &arrOwner[0], arrValue[step], arrValue[step + 1] ) );
    }
    history.getStateChangeListener().recordStateChange( Util::makeChange( &arrOwner[1], "1", "0" ) );
    StateChange firstAssignment = Util::makeChange( &arrOwner[0], "", "Tracked" );
    firstAssignment._type          = StateChangeType::Material;
    history.getStateChangeListener().recordStateChange( firstAssignment );

    vector<StateChangeHistorySubsystem::Record> listRecord;
    history.copyRecords( listRecord );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRecord.size() );
    SW_EXPECT_TRUE( listRecord[0]._pOwner == &arrOwner[1] ); // 최근 것이 앞이다
    SW_EXPECT_EQUAL( 3u, listRecord[1]._count );
    SW_EXPECT_EQUAL( string( "0.5" ), listRecord[1]._previous );
    SW_EXPECT_EQUAL( string( "0.25" ), listRecord[1]._current );
}

/**
 * @brief [StateChangeHistoryTest] 블랙보드 · 동작은 일어난 차례로 남는다 — 바로 앞 줄과 똑같은 변경만 겹치고, 사이에 다른 것이 있으면 새 줄이다
 * @details 변이: 머티리얼처럼 자리로 겹치면 `Running` → `Failed` → `Running` 이 두 줄이 되어 순서를 잃는다.
 */
SW_TEST_CASE( StateChangeHistoryTest, OrderedTypesMergeOnlyWithTheirLatestRecord )
{
    using Util = StateChangeHistoryTestUtil;
    StateChangeHistorySubsystem history;
    const int32                 owner{ 0 };
    for ( const utf8* const pResult : { "Running", "Running", "Failed", "Running" } )
    {
        StateChange change = Util::makeChange( &owner, "", pResult );
        change._type       = StateChangeType::Action;
        history.getStateChangeListener().recordStateChange( change );
    }
    vector<StateChangeHistorySubsystem::Record> listRecord;
    history.copyRecords( listRecord );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listRecord.size() );
    SW_EXPECT_EQUAL( string( "Running" ), listRecord[0]._current );
    SW_EXPECT_EQUAL( string( "Failed" ), listRecord[1]._current );
    SW_EXPECT_EQUAL( 2u, listRecord[2]._count );
}

/** @brief [StateChangeHistoryTest] 종류마다 따로 켜고, 켜진 것을 글로 보인다 */
SW_TEST_CASE( StateChangeHistoryTest, TypesAreSwitchedOneByOne )
{
    StateChangeHistorySubsystem history;
    SW_EXPECT_EQUAL( string( "off" ), history.describeRecording() );
    history.setRecording( StateChangeType::Action, true );
    SW_EXPECT_TRUE( history.isRecording( StateChangeType::Action ) );
    SW_EXPECT_FALSE( history.isRecording( StateChangeType::Blackboard ) );
    SW_EXPECT_EQUAL( string( "Action" ), history.describeRecording() );
    history.setAllRecording( true );
    SW_EXPECT_EQUAL( string( "on" ), history.describeRecording() );
    history.setRecording( StateChangeType::Action, false );
    SW_EXPECT_FALSE( history.isRecording( StateChangeType::Action ) );
    SW_EXPECT_TRUE( history.isRecording( StateChangeType::Blackboard ) );
}

/** @brief [StateChangeHistoryTest] 새 게임이 시작할 때 비우고, 끝날 때는 둔다(끝난 뒤에 읽는다) */
SW_TEST_CASE( StateChangeHistoryTest, NewGameClearsTheHistory )
{
    StateChangeHistorySubsystem history;
    const int32                 owner{ 0 };
    history.getStateChangeListener().recordStateChange( StateChangeHistoryTestUtil::makeChange( &owner, "1", "0" ) );
    history.resetGameInstanceState( GameInstanceBoundary::Ended );
    SW_EXPECT_TRUE( history.findGameInstanceStateName() != nullptr );
    history.resetGameInstanceState( GameInstanceBoundary::Starting );
    SW_EXPECT_TRUE( history.findGameInstanceStateName() == nullptr );
}

/** @brief [StateChangeHistoryTest] 상한을 넘으면 가장 오래전에 바뀐 줄이 밀린다. 상한은 종류마다라 다른 종류의 줄은 남는다 */
SW_TEST_CASE( StateChangeHistoryTest, FullHistoryDropsTheOldestRecord )
{
    using Util = StateChangeHistoryTestUtil;
    StateChangeHistorySubsystem history;
    const vector<uint8>         listOwner( StateChangeHistorySubsystem::kCapacity + 1 );
    StateChange                 blackboardChange = Util::makeChange( &listOwner, "1", "0" );
    blackboardChange._type                       = StateChangeType::Blackboard;
    history.getStateChangeListener().recordStateChange( blackboardChange );
    for ( const uint8& owner : listOwner )
    {
        history.getStateChangeListener().recordStateChange( Util::makeChange( &owner, "1", "0" ) );
    }
    vector<StateChangeHistorySubsystem::Record> listRecord;
    history.copyRecords( listRecord );
    SW_REQUIRE_EQUAL( static_cast<size_t>( StateChangeHistorySubsystem::kCapacity ) + 1, listRecord.size() );
    SW_EXPECT_TRUE( listRecord.back()._type == StateChangeType::Blackboard );
    listRecord.pop_back();
    SW_EXPECT_TRUE( listRecord.front()._pOwner == &listOwner.back() );
    SW_EXPECT_TRUE( listRecord.back()._pOwner == &listOwner[1] );
    SW_EXPECT_EQUAL( 1u, listRecord.front()._count );
}

/** @brief [StateChangeHistoryTest] 바꾼 코드는 세터 · 기록 프레임을 지난 첫 프레임이다. 심볼을 풀지 못한 글이면 비었다 */
SW_TEST_CASE( StateChangeHistoryTest, CallerIsTheFirstFrameOutsideTheSetters )
{
    const string_view stackText = "  [0] sw::StateChangeHistorySubsystem::record (StateChangeHistorySubsystem.cpp:60)\n"
                                  "  [1] sw::ScopedStateChange<x>::~ScopedStateChange<x> (IStateChangeListener.h:87)\n"
                                  "  [2] sw::MaterialInstance::setParameter (MaterialInstance.cpp:480)\n"
                                  "  [3] sw::HitFlashComponent::onTick (HitFlashComponent.cpp:41)\n"
                                  "  [4] sw::World::tick (World.cpp:9)\n";
    SW_EXPECT_EQUAL( string( "sw::HitFlashComponent::onTick (HitFlashComponent.cpp:41)" ), string( StateChangeHistorySubsystemTestAccess::findCallerLine( stackText ) ) );
    SW_EXPECT_TRUE( StateChangeHistorySubsystemTestAccess::findCallerLine( "[Empty CallStack]" ).empty() );
    SW_EXPECT_TRUE( StateChangeHistorySubsystemTestAccess::findCallerLine( "  [0] 0x1234 (symbols busy)\n" ).empty() );
}

/**
 * @brief [StateChangeHistoryTest] 머티리얼 · 인스턴스의 값과 스위치, 메시의 머티리얼 교체가 앞 값 · 새 값과 함께 엔진 기록부에 온다
 * @details 같은 값을 다시 쓰면 오지 않고, 꺼져 있으면 아무것도 오지 않는다. 변이: 세터 하나가 `ScopedStateChange` 를 잃으면 그 세터의 줄이 진다.
 */
SW_TEST_CASE( StateChangeHistoryTest, SettersReportPreviousAndNewValue )
{
    using Util                                    = StateChangeHistoryTestUtil;
    StateChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<StateChangeHistorySubsystem>();
    SW_REQUIRE_NOT_NULL( pHistory );
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( Util::kMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    const hashed_string          roughness( "_roughness" );
    const hashed_string          detail( "Detail" );

    const ScopedStateRecording recording{ *pHistory };
    instance->setScalarParameter( roughness, 0.5f );
    StateChangeHistorySubsystem::Record record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == StateChangeType::Parameter );
    SW_EXPECT_EQUAL( string( "Tracked" ), record._ownerName );
    SW_EXPECT_EQUAL( string( "1" ), record._previous ); // 덮기 전에는 부모 값이다
    SW_EXPECT_EQUAL( string( "0.5" ), record._current );
    instance->setScalarParameter( roughness, 0.5f );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count );

    SW_EXPECT_TRUE( instance->setKeywordEnabled( detail, true ) );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == StateChangeType::Permutation );
    SW_EXPECT_EQUAL( string( "off" ), record._previous );
    SW_EXPECT_EQUAL( string( "on" ), record._current );

    SW_EXPECT_TRUE( MaterialTestAccess::setParameter( *material, roughness, "0.25" ) );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_EQUAL( string( "1" ), record._previous );
    SW_EXPECT_EQUAL( string( "0.25" ), record._current );
    SW_EXPECT_TRUE( material->setStaticSwitch( detail, true ) );
    SW_EXPECT_EQUAL( string( "on" ), Util::takeLatest( *pHistory )._current );

    GameObjectManager    manager;
    MeshComponent* const pMesh = manager.createGameObject( hashed_string( "TrackedWall" ) )->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setMaterial( material.get() );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count ); // 처음 지정한 것은 교체가 아니다
    shared_ptr<Material> other = Material::create();
    SW_REQUIRE_TRUE( other->loadFromDetachedText( Util::kMaterial ) );
    pMesh->setMaterial( other.get() );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == StateChangeType::Material );
    SW_EXPECT_EQUAL( string( "TrackedWall" ), record._ownerName );
    SW_EXPECT_TRUE( record._previous != record._current ); // 이름이 같아도 주소로 갈린다

    MaterialParameterCollectionDef      desc;
    MaterialParameterCollectionEntryDef tint;
    tint._name  = "Tint";
    tint._value = float4{ 1.0f, 0.5f, 0.25f, 1.0f };
    desc._listParameter.push_back( tint );
    MaterialParameterCollection collection{ desc };
    SW_EXPECT_TRUE( collection.setValue( hashed_string( "Tint" ), float4{ 0.0f, 0.5f, 0.25f, 1.0f } ) );
    record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == StateChangeType::Parameter );
    SW_EXPECT_TRUE( record._pOwner == &collection );
    SW_EXPECT_EQUAL( string( "1 0.5 0.25 1" ), record._previous );
    SW_EXPECT_EQUAL( string( "0 0.5 0.25 1" ), record._current );

    pHistory->setAllRecording( false );
    instance->setScalarParameter( roughness, 0.125f );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count );
}

/** @brief [StateChangeHistoryTest] `GameActionCall::invoke` 가 시작 표시와 결과를 알리고, 동작 종류가 꺼져 있으면 아무것도 오지 않는다 */
SW_TEST_CASE( StateChangeHistoryTest, ActionCallsAreRecorded )
{
    using Util                                  = StateChangeHistoryTestUtil;
    StateChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<StateChangeHistorySubsystem>();
    SW_REQUIRE_NOT_NULL( pHistory );
    GameActionCall call;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "test.historyTestAction", "test", call ) );
    ActionContext context;

    const ScopedStateRecording recording{ *pHistory };
    SW_EXPECT_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    const StateChangeHistorySubsystem::Record record = Util::takeLatest( *pHistory );
    SW_EXPECT_TRUE( record._type == StateChangeType::Action );
    SW_EXPECT_TRUE( record._name == hashed_string( "test.historyTestAction" ) );
    SW_EXPECT_EQUAL( string( "started" ), record._previous );
    SW_EXPECT_EQUAL( string( "Succeeded" ), record._current );

    pHistory->setRecording( StateChangeType::Action, false );
    SW_EXPECT_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 0u, Util::takeLatest( *pHistory )._count );
}

SW_TEST_FILE_END()
