#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickStateSnapshot.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistryTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickTestUtil.h"

SW_TEST_FILE_BEGIN( TestGimmick )

using namespace sw;

namespace
{
    /** @struct GimmickNodeContextTestAccess @brief `GimmickNodeContext` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickNodeContextTestAccess
    {
        static constexpr const utf8* kWasInput = "wasInput";

        static bool wasInput( const GimmickNodeContext& self, uint32 port ) { return test::ReflectedMethod<bool( uint32 )>::call( self, kWasInput, port ); }
    };

    /** @struct GimmickNodeDefTestAccess @brief `GimmickDef::NodeDef` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickNodeDefTestAccess
    {
        static constexpr const utf8* kSetParam = "setParam";

        static void setParam( GimmickDef::NodeDef& self, const hashed_string& name, string_view text ) { test::ReflectedMethod<void( const hashed_string&, string_view )>::call( self, kSetParam, name, text ); }
    };

    /** @brief 회로 규칙만 보는 작은 종류들입니다. 게임 쪽 종류와 섞이지 않게 테스트 등록표에만 둡니다. */
    struct GimmickTestTypes
    {
        // Trigger: 트리거 값이 문턱 이상이면 켠다. 충격은 상태 0 에 쌓는다.
        static void stepTrigger( GimmickNodeContext& context )
        {
            context._pFloatState[0] += context._triggerImpulse;
            context.setOutput( 0, context._triggerValue >= context.getNumber( 0 ) );
        }
        // And: 두 입력이 모두 켜지면 켠다. 연결이 안 된 입력은 켠 것으로 본다.
        static void stepAnd( GimmickNodeContext& context ) { context.setOutput( 0, context.isInputHigh( 0, true ) && context.isInputHigh( 1, true ) ); }
        // Count: 입력이 오를 때마다 정수 상태를 올린다.
        static void stepCount( GimmickNodeContext& context )
        {
            if ( context.isRising( 0 ) )
                ++context._pIntState[0];
            context._pFloatState[0] = static_cast<float32>( context._pIntState[0] );
        }
        // Delay: 지난 스텝의 입력을 낸다. 고리를 끊는다.
        static void stepDelay( GimmickNodeContext& context ) { context.setOutput( 0, GimmickNodeContextTestAccess::wasInput( context, 0 ) ); }
        static void commitDelay( GimmickNodeContext& context ) { (void)context; }
        // Ranged: 매개변수가 범위 밖이면 초기화에서 거절한다.
        static bool initRanged( GimmickNodeContext& context )
        {
            if ( context.getNumber( 0 ) >= 0.0f )
                return true;
            *context._pError = "amount must not be negative";
            return false;
        }
        static void stepNothing( GimmickNodeContext& context ) { (void)context; }

        static void registerAll( GimmickNodeRegistry& registry )
        {
            GimmickNodeType trigger;
            trigger._name       = hashed_string( "Trigger" );
            trigger._category   = GimmickNodeCategory::Trigger;
            trigger._listOutput = { hashed_string( "Out" ) };
            GimmickParamInfo threshold;
            threshold._name          = hashed_string( "Threshold" );
            threshold._defaultText   = "1";
            trigger._listParam       = { threshold };
            trigger._floatStateCount = 1;
            trigger._pStep           = &stepTrigger;
            SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, trigger ) );

            GimmickNodeType gate;
            gate._name       = hashed_string( "And" );
            gate._listInput  = { hashed_string( "A" ), hashed_string( "B" ) };
            gate._listOutput = { hashed_string( "Out" ) };
            gate._pStep      = &stepAnd;
            SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, gate ) );

            GimmickNodeType count;
            count._name            = hashed_string( "Count" );
            count._category        = GimmickNodeCategory::Actuator;
            count._listInput       = { hashed_string( "In" ) };
            count._floatStateCount = 1;
            count._intStateCount   = 1;
            count._pStep           = &stepCount;
            SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, count ) );

            GimmickNodeType delay;
            delay._name       = hashed_string( "Delay" );
            delay._listInput  = { hashed_string( "In" ) };
            delay._listOutput = { hashed_string( "Out" ) };
            delay._pStep      = &stepDelay;
            delay._pCommit    = &commitDelay;
            SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, delay ) );

            GimmickNodeType ranged;
            ranged._name = hashed_string( "Ranged" );
            GimmickParamInfo amount;
            amount._name        = hashed_string( "Amount" );
            amount._defaultText = "1";
            GimmickParamInfo move;
            move._name        = hashed_string( "Move" );
            move._defaultText = "0 3 0";
            move._type        = GimmickParamType::Vector;
            GimmickParamInfo label;
            label._name         = hashed_string( "Label" );
            label._defaultText  = "door";
            label._type         = GimmickParamType::Text;
            ranged._listParam   = { amount, move, label };
            ranged._pInitialize = &initRanged;
            ranged._pStep       = &stepNothing;
            SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, ranged ) );
        }
    };

    /** @brief 트리거 → And(B 는 비움) → 카운터 회로입니다. */
    struct GimmickFixture
    {
        GimmickNodeRegistry _registry;
        GimmickDef          _def;
        Gimmick             _circuit;
        int32               _trigger{ -1 };
        int32               _gate{ -1 };
        int32               _count{ -1 };

        GimmickFixture()
        {
            GimmickTestTypes::registerAll( _registry );
            (void)_def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
            (void)_def.addNode( hashed_string( "g" ), hashed_string( "And" ) );
            (void)_def.addNode( hashed_string( "c" ), hashed_string( "Count" ) );
            SW_REQUIRE_TRUE( _def.addWire( "s.Out", "g.A" ) );
            SW_REQUIRE_TRUE( _def.addWire( "g.Out", "c.In" ) );
        }

        void populate()
        {
            ValidationContext issues;
            SW_REQUIRE_TRUE( _circuit.populate( _def, _registry, issues ) );
            _trigger = _circuit.findNode( hashed_string( "s" ) ).value();
            _gate    = _circuit.findNode( hashed_string( "g" ) ).value();
            _count   = _circuit.findNode( hashed_string( "c" ) ).value();
        }

        /** @brief 정의가 거절되는지와 오류 글에 @p pExpected 가 있는지 봅니다. */
        void expectRefused( const utf8* pExpected )
        {
            ValidationContext issues;
            SW_EXPECT_FALSE( _circuit.populate( _def, _registry, issues ) );
            SW_EXPECT_FALSE( _circuit.isBuilt() );
            bool bFound = false;
            for ( const ValidationIssue& issue : issues.getIssues() )
            {
                bFound = bFound || issue._message.find( pExpected ) != string::npos;
            }
            SW_EXPECT_TRUE_MSG( bFound, pExpected );
        }
    };

    /** @brief 내장 Sequence 를 버튼(Interaction)으로 누르는 회로입니다. 누름 하나는 충격 + 스텝 + 정리 스텝이다(이벤트 구동 호스트와 같다). */
    struct GimmickSequenceFixture
    {
        GimmickNodeRegistry _registry;
        Gimmick             _circuit;
        int32               _order{ -1 };

        explicit GimmickSequenceFixture( string_view xmlText )
        {
            GimmickNodeRegistry::registerBuiltinTypes( _registry );
            GimmickDef def;
            SW_REQUIRE_TRUE( def.loadFromDetachedText( xmlText, "GimmickSequenceFixture" ) );
            ValidationContext issues;
            SW_REQUIRE_TRUE( _circuit.populate( def, _registry, issues ) );
            _order = _circuit.findNode( hashed_string( "order" ) ).value();
        }

        /** @brief @p pButton 을 누르고 그 스텝의 OnFail 을 돌려줍니다. */
        bool press( const utf8* pButton )
        {
            _circuit.addTriggerImpulse( _circuit.findNode( hashed_string( pButton ) ).value(), 1.0f );
            _circuit.step();
            const bool bFail = test::GimmickTestUtil::isOutputOn( _circuit, _order, hashed_string( "OnFail" ) );
            _circuit.step();
            return bFail;
        }

        int32 getProgress() const { return _circuit.getIntState( _order, 0 ); }
    };

    /** @brief 신호 → 카운터 회로를 단 기믹 컴포넌트입니다. 회로를 직접 걸어 체크포인트 앞뒤 상태를 다르게 만든다. */
    struct GimmickCheckpointFixture
    {
        static constexpr const utf8* kOwnerName = "Puzzle";

        GameObjectManager _manager{};
        GimmickComponent* _pGimmick{ nullptr };

        /** @brief 빈 오브젝트에 회로를 짓습니다. @p bBuild 가 거짓이면 오브젝트만 만든다(상태를 읽어 세울 쪽). */
        explicit GimmickCheckpointFixture( bool bBuild )
        {
            GameObject* pOwner = _manager.createGameObject( hashed_string( kOwnerName ) );
            if ( bBuild == false )
                return;
            pOwner->addComponent<GimmickTriggerComponent>(); // Signal 노드가 읽는 컴포넌트. 없으면 beginPlay 가 TriggerMissing 으로 거절한다
            _pGimmick = pOwner->addComponent<GimmickComponent>();
            _pGimmick->addNode( hashed_string( "signal" ), hashed_string( "Signal" ), "" );
            _pGimmick->addNode( hashed_string( "count" ), hashed_string( "Counter" ), "target=9" );
            _pGimmick->addWire( "signal.Active", "count.Count" );
            SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *_pGimmick ) );
            _manager.beginPlay();
        }

        /** @brief 신호를 한 번 켰다 끕니다(카운터가 하나 오른다). */
        void pulse()
        {
            Gimmick&    circuit = _pGimmick->getCircuit();
            const int32 signal  = circuit.findNode( hashed_string( "signal" ) ).value();
            circuit.setTriggerValue( signal, 1.0f );
            circuit.step();
            circuit.setTriggerValue( signal, 0.0f );
            circuit.step();
        }
    };
} // namespace

// ---------------------------------------------------------------------- 만들기와 거절

SW_TEST_CASE( GimmickTest, SignalsFlowInOneStepInDependencyOrder )
{
    GimmickFixture fixture;
    fixture.populate();
    SW_EXPECT_TRUE( fixture._circuit.isBuilt() );
    SW_EXPECT_EQUAL( 3, fixture._circuit.getNodeCount() );

    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    fixture._circuit.step();
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, fixture._trigger, hashed_string( "Out" ) ) );
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, fixture._gate, hashed_string( "Out" ) ) ); // 같은 스텝에 닿는다
    SW_EXPECT_EQUAL( 1, fixture._circuit.getIntState( fixture._count, 0 ) );
    SW_EXPECT_NEAR( 1.0f, fixture._circuit.getActuatorValue( fixture._count ), 1e-5f );

    fixture._circuit.step(); // 이미 켜져 있어 오르지 않았다
    SW_EXPECT_EQUAL( 1, fixture._circuit.getIntState( fixture._count, 0 ) );
    fixture._circuit.setTriggerValue( fixture._trigger, 0.0f );
    fixture._circuit.step();
    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    fixture._circuit.step();
    SW_EXPECT_EQUAL( 2, fixture._circuit.getIntState( fixture._count, 0 ) );
    SW_EXPECT_EQUAL( 4u, fixture._circuit.getStepIndex() );
}

// 런타임 디버거: 출력이 바뀐 스텝만 고정 용량 고리에 남고, 줄은 포트 이름으로 적힌다.
SW_TEST_CASE( GimmickTest, RecentTransitionsAreRecordedAndCapped )
{
    GimmickFixture fixture;
    fixture.populate();
    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    fixture._circuit.step(); // s · g 가 켜진다
    fixture._circuit.step(); // 바뀐 것 없음
    vector<Gimmick::OutputTransition> listTransition;
    fixture._circuit.collectRecentTransitions( listTransition );
    SW_REQUIRE_TRUE( listTransition.size() >= 2 );
    SW_EXPECT_EQUAL( 0u, listTransition[0]._stepIndex );
    SW_EXPECT_EQUAL( 0u, listTransition[0]._beforeBits );
    SW_EXPECT_EQUAL( 1u, listTransition[0]._afterBits );

    for ( uint32 index = 0; index < Gimmick::kTransitionCapacity * 2; ++index )
    {
        fixture._circuit.setTriggerValue( fixture._trigger, ( index % 2 ) == 0 ? 0.0f : 1.0f );
        fixture._circuit.step();
    }
    fixture._circuit.collectRecentTransitions( listTransition );
    SW_EXPECT_EQUAL( size_t( Gimmick::kTransitionCapacity ), listTransition.size() );
}

// 정의 순서가 평가 순서가 아니다.
SW_TEST_CASE( GimmickTest, DefinitionOrderDoesNotMatter )
{
    GimmickNodeRegistry registry;
    GimmickTestTypes::registerAll( registry );
    GimmickDef def;
    (void)def.addNode( hashed_string( "c" ), hashed_string( "Count" ) );
    (void)def.addNode( hashed_string( "g" ), hashed_string( "And" ) );
    (void)def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
    SW_REQUIRE_TRUE( def.addWire( "s.Out", "g.A" ) );
    SW_REQUIRE_TRUE( def.addWire( "g.Out", "c.In" ) );
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    circuit.setTriggerValue( circuit.findNode( hashed_string( "s" ) ).value(), 1.0f );
    circuit.step();
    SW_EXPECT_EQUAL( 1, circuit.getIntState( circuit.findNode( hashed_string( "c" ) ).value(), 0 ) );
}

// 한 틱의 여러 스텝이 낸 펄스를 모으면 (스텝, 노드) 순서다 — 회로 컴포넌트가 틱 뒤에 한 번에 돌려도 스텝 사이 순서가 노드별로 묶이지 않는다.
SW_TEST_CASE( GimmickTest, RaisedOutputsKeepStepOrderAcrossSteps )
{
    GimmickNodeRegistry registry;
    GimmickTestTypes::registerAll( registry );
    GimmickDef def;
    (void)def.addNode( hashed_string( "a" ), hashed_string( "Trigger" ) );
    (void)def.addNode( hashed_string( "b" ), hashed_string( "Trigger" ) );
    (void)def.addNode( hashed_string( "g" ), hashed_string( "And" ) ); // 펄스 목록에서 무효 값인 노드는 건너뛴다
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    const int32   a = circuit.findNode( hashed_string( "a" ) ).value();
    const int32   b = circuit.findNode( hashed_string( "b" ) ).value();
    vector<int32> listPort( static_cast<size_t>( circuit.getNodeCount() ), constant::InvalidIndex::kInt32 );
    listPort[static_cast<size_t>( a )] = circuit.resolveOutput( a, hashed_string( "Out" ) ).value();
    listPort[static_cast<size_t>( b )] = circuit.resolveOutput( b, hashed_string( "Out" ) ).value();

    vector<int32> listRaised;
    const float32 arrA[] = { 0.0f, 1.0f, 1.0f };
    const float32 arrB[] = { 1.0f, 1.0f, 0.0f };
    for ( size_t stepIndex = 0; stepIndex < 3; ++stepIndex )
    {
        circuit.setTriggerValue( a, arrA[stepIndex] );
        circuit.setTriggerValue( b, arrB[stepIndex] );
        circuit.step();
        circuit.appendRaisedOutputs( listPort, listRaised );
    }
    const vector<int32> listExpected = { b, MathUtil::min( a, b ), MathUtil::max( a, b ), a };
    SW_EXPECT_TRUE( listRaised == listExpected );
}

SW_TEST_CASE( GimmickTest, InvertedWireFlipsTheSignal )
{
    GimmickNodeRegistry registry;
    GimmickTestTypes::registerAll( registry );
    GimmickDef def;
    (void)def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
    (void)def.addNode( hashed_string( "g" ), hashed_string( "And" ) );
    SW_REQUIRE_TRUE( def.addWire( "s.Out", "g.A", true ) );
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    circuit.step();
    SW_EXPECT_TRUE( circuit.getOutput( 1, 0 ) );
    circuit.setTriggerValue( 0, 5.0f );
    circuit.step();
    SW_EXPECT_FALSE( circuit.getOutput( 1, 0 ) );
}

/**
 * @brief [GimmickTest] 32 비트 이름 해시가 같은 두 노드 종류는 등록이 오류를 남기고 뒤의 것을 거절한다 — 회로 상태가 종류를 그 해시로 적는다
 */
SW_TEST_CASE( GimmickTest, NodeTypeNamesSharingAHashAreRefused )
{
    GimmickNodeRegistry registry;
    GimmickNodeType     type;
    type._name  = hashed_string( "ui.key1022789" );
    type._pStep = &GimmickTestTypes::stepNothing;
    SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, type ) );
    type._name = hashed_string( "ui.key1239192" );
    SW_EXPECT_LOG( "Gimmick.NodeTypeHashClash" );
    SW_EXPECT_FALSE( GimmickNodeRegistryTestAccess::registerType( registry, type ) );
    SW_EXPECT_NULL( registry.findType( hashed_string( "ui.key1239192" ) ) );
}

/** @brief [GimmickTest] 회로 데이터가 적는 내장 노드의 이름과 차례다 — 이름이 바뀌거나 등록 줄이 빠지면 회로가 지어지지 않고, 차례는 편집기 메뉴의 차례다 */
SW_TEST_CASE( GimmickTest, BuiltinNodeNamesStayTheSame )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    string names;
    for ( const GimmickNodeType* const pType : registry.getTypes() )
    {
        names += pType->_name.c_str();
        names += ' ';
    }
    SW_EXPECT_EQUAL( string( "Volume PressurePlate Laser Signal Proximity Timer Damage Interaction Constant And Or Xor Not Toggle Latch Counter Delay Pulse Sequence "
                             "Door Mover Elevator Rotator Spawner Hazard Light Sound Enable Flag " ),
                     names );
}

SW_TEST_CASE( GimmickTest, BrokenDefinitionsNameTheProblem )
{
    {
        GimmickFixture fixture;
        (void)fixture._def.addNode( hashed_string( "x" ), hashed_string( "NoSuchType" ) );
        fixture.expectRefused( "unknown node type" );
    }
    {
        GimmickFixture fixture;
        (void)fixture._def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
        fixture.expectRefused( "duplicate node id" );
    }
    {
        // 대소문자 무시 FNV-1a 32 비트가 같은 두 id 다 — 저장 상태가 노드를 그 해시로 짝지으니 만들기가 거절한다.
        GimmickFixture fixture;
        (void)fixture._def.addNode( hashed_string( "ui.key1022789" ), hashed_string( "Trigger" ) );
        (void)fixture._def.addNode( hashed_string( "ui.key1239192" ), hashed_string( "Trigger" ) );
        fixture.expectRefused( "share a 32-bit name hash" );
    }
    {
        GimmickFixture fixture;
        (void)fixture._def.addNode( hashed_string{}, hashed_string( "Trigger" ) );
        fixture.expectRefused( "has no id" );
    }
    {
        GimmickFixture fixture;
        SW_REQUIRE_TRUE( fixture._def.addWire( "nobody.Out", "g.B" ) );
        fixture.expectRefused( "unknown source node" );
    }
    {
        GimmickFixture fixture;
        SW_REQUIRE_TRUE( fixture._def.addWire( "s.Nope", "g.B" ) );
        fixture.expectRefused( "unknown output" );
    }
    {
        GimmickFixture fixture;
        SW_REQUIRE_TRUE( fixture._def.addWire( "s.Out", "g.Nope" ) );
        fixture.expectRefused( "unknown input" );
    }
}

SW_TEST_CASE( GimmickTest, ParametersAreCheckedAgainstTheType )
{
    {
        GimmickFixture  fixture;
        GimmickDef::NodeDef& node = fixture._def.addNode( hashed_string( "r" ), hashed_string( "Ranged" ) );
        GimmickNodeDefTestAccess::setParam( node, hashed_string( "Nope" ), "1" );
        fixture.expectRefused( "unknown parameter" );
    }
    {
        GimmickFixture  fixture;
        GimmickDef::NodeDef& node = fixture._def.addNode( hashed_string( "r" ), hashed_string( "Ranged" ) );
        GimmickNodeDefTestAccess::setParam( node, hashed_string( "Amount" ), "oops" );
        fixture.expectRefused( "is not a number" );
    }
    {
        GimmickFixture  fixture;
        GimmickDef::NodeDef& node = fixture._def.addNode( hashed_string( "r" ), hashed_string( "Ranged" ) );
        GimmickNodeDefTestAccess::setParam( node, hashed_string( "Amount" ), "-1" );
        fixture.expectRefused( "amount must not be negative" ); // 초기화의 이유가 그대로 나온다
    }
}

SW_TEST_CASE( GimmickTest, ParameterValuesAreRead )
{
    GimmickFixture  fixture;
    GimmickDef::NodeDef& node = fixture._def.addNode( hashed_string( "r" ), hashed_string( "Ranged" ) );
    GimmickNodeDefTestAccess::setParam( node, hashed_string( "Amount" ), "2.5" );
    fixture.populate();
    const int32                              ranged = fixture._circuit.findNode( hashed_string( "r" ) ).value();
    const sw::optional<sw::GimmickParamSlot> amount = fixture._circuit.resolveParam( ranged, hashed_string( "Amount" ) );
    const sw::optional<sw::GimmickParamSlot> move   = fixture._circuit.resolveParam( ranged, hashed_string( "Move" ) );
    const sw::optional<sw::GimmickParamSlot> label  = fixture._circuit.resolveParam( ranged, hashed_string( "Label" ) );
    SW_REQUIRE_TRUE( amount.has_value() && move.has_value() && label.has_value() );
    SW_EXPECT_TRUE( amount->isBound() );
    SW_EXPECT_NEAR( 2.5f, fixture._circuit.getParamNumber( *amount ), 1e-5f );
    SW_EXPECT_NEAR( 3.0f, fixture._circuit.getParamVector( *move )._y, 1e-5f ); // 기본값
    SW_EXPECT_TRUE( fixture._circuit.getParamText( *label ) == "door" );
}

// 에셋 매개변수는 정체성 참조를 지금 경로로 푼다. 틀린 참조 · 색인에 없는 참조 · 다른 종류의 에셋이면 회로를 만들지 않고, 글 칸으로는 읽히지 않는다.
SW_TEST_CASE( GimmickTest, AssetParameterResolvesTheReferenceAndItsType )
{
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{
        "test",
        { AssetIndexEntry{ *AssetGUID::tryParse( "0000000000000000000000000000f1e3" ), "game/x/prefabs/barrel.prefab.xml" }, AssetIndexEntry{ *AssetGUID::tryParse( "0000000000000000000000000000f1e4" ), "game/x/sounds/bang.ogg" } }
    } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };
    GimmickNodeRegistry          registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    // 노드 하나짜리 회로를 만들어 매개변수 @p pParam 이 가리키는 에셋을 돌려준다. 거절되면 비어 있다.
    const auto readAsset = [&registry]( const utf8* pType, const utf8* pParam, const utf8* pText ) -> sw::optional<string>
    {
        GimmickDef def;
        GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "n" ), hashed_string( pType ) ), hashed_string( pParam ), pText );
        Gimmick           circuit;
        ValidationContext issues;
        if ( circuit.populate( def, registry, issues ) == false )
            return sw::nullopt;
        const sw::optional<sw::GimmickParamSlot> slot = circuit.resolveParam( 0, hashed_string( pParam ) );
        SW_EXPECT_TRUE( slot.has_value() );
        if ( slot.has_value() == false )
            return sw::nullopt;
        SW_EXPECT_TRUE( circuit.getParamText( *slot ).empty() );
        return string( circuit.getParamAsset( *slot ).str() );
    };
    SW_EXPECT_TRUE( readAsset( "Spawner", "prefab", "guid:0000000000000000000000000000f1e3" ) == string( "game/x/prefabs/barrel.prefab.xml" ) );
    SW_EXPECT_TRUE( readAsset( "Spawner", "prefab", "game/x/prefabs/barrel.prefab.xml" ) == string( "game/x/prefabs/barrel.prefab.xml" ) );
    SW_EXPECT_TRUE( readAsset( "Sound", "sound", "guid:0000000000000000000000000000f1e4" ) == string( "game/x/sounds/bang.ogg" ) );
    SW_EXPECT_TRUE( readAsset( "Spawner", "prefab", "" ) == string() ); // 비우면 가리키지 않음이다
    SW_EXPECT_FALSE( readAsset( "Spawner", "prefab", "guid:NOPE" ).has_value() );
    SW_EXPECT_FALSE( readAsset( "Spawner", "prefab", "guid:0000000000000000000000000000dead" ).has_value() );
    SW_EXPECT_FALSE( readAsset( "Spawner", "prefab", "guid:0000000000000000000000000000f1e4" ).has_value() ); // 소리는 프리팹이 아니다
}

// 대상 종류를 선언하지 않은 에셋 매개변수와, 에셋이 아닌데 대상 종류를 단 매개변수는 등록되지 않는다.
SW_TEST_CASE( GimmickTest, AssetParameterWithoutATypeIsNotRegistered )
{
    GimmickNodeRegistry registry;
    GimmickNodeType     type;
    type._name  = hashed_string( "Untyped" );
    type._pStep = &GimmickTestTypes::stepNothing;
    GimmickParamInfo paramInfo;
    paramInfo._name = hashed_string( "model" );
    paramInfo._type = GimmickParamType::Asset;
    type._listParam = { paramInfo };
    SW_EXPECT_FALSE( GimmickNodeRegistryTestAccess::registerType( registry, type ) );

    paramInfo._type       = GimmickParamType::Text;
    paramInfo._pAssetType = &PrefabAssetType::kAssetType;
    type._listParam       = { paramInfo };
    SW_EXPECT_FALSE( GimmickNodeRegistryTestAccess::registerType( registry, type ) );

    paramInfo._type = GimmickParamType::Asset; // 짝이 맞으면 등록된다 — 위 둘을 막은 것은 이 조건이다
    type._listParam = { paramInfo };
    SW_EXPECT_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, type ) );
}

// 종류가 선언하지 않은 이름은 칸이 되지 않는다. 읽는 쪽이 기본값을 대신 쓸 길이 없다.
SW_TEST_CASE( GimmickTest, UndeclaredParameterHasNoSlot )
{
    GimmickFixture fixture;
    (void)fixture._def.addNode( hashed_string( "r" ), hashed_string( "Ranged" ) );
    fixture.populate();
    const int32 ranged = fixture._circuit.findNode( hashed_string( "r" ) ).value();
    SW_EXPECT_FALSE( fixture._circuit.resolveParam( ranged, hashed_string( "Nope" ) ).has_value() );
    SW_EXPECT_FALSE( fixture._circuit.resolveParam( ranged, hashed_string( "Amout" ) ).has_value() ); // 오타
    SW_EXPECT_FALSE( sw::GimmickParamSlot{}.isBound() );
}

// 지연 없는 고리는 값이 정해지지 않는다.
SW_TEST_CASE( GimmickTest, LoopWithoutADelayIsRefusedWithItsNodes )
{
    GimmickFixture fixture;
    (void)fixture._def.addNode( hashed_string( "h" ), hashed_string( "And" ) );
    SW_REQUIRE_TRUE( fixture._def.addWire( "g.Out", "h.A" ) );
    SW_REQUIRE_TRUE( fixture._def.addWire( "h.Out", "g.B" ) );
    fixture.expectRefused( "signal loop without a Delay" );
}

// 지연이 고리를 끊고, 신호는 한 바퀴에 한 스텝씩 돈다.
SW_TEST_CASE( GimmickTest, DelayBreaksTheLoopAndHoldsAStep )
{
    GimmickFixture fixture;
    (void)fixture._def.addNode( hashed_string( "d" ), hashed_string( "Delay" ) );
    SW_REQUIRE_TRUE( fixture._def.addWire( "g.Out", "d.In" ) );
    SW_REQUIRE_TRUE( fixture._def.addWire( "d.Out", "g.B", true ) ); // 지연된 자기 부정 — 켰다 껐다 한다
    fixture.populate();
    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    vector<uint8> listGate;
    for ( int32 index = 0; index < 6; ++index )
    {
        fixture._circuit.step();
        listGate.push_back( fixture._circuit.getOutput( fixture._gate, 0 ) ? 1 : 0 );
    }
    SW_EXPECT_EQUAL( 1, static_cast<int32>( listGate[0] ) );
    int32 transitionCount = 0;
    for ( size_t index = 1; index < listGate.size(); ++index )
    {
        transitionCount += listGate[index] != listGate[index - 1] ? 1 : 0;
    }
    SW_EXPECT_TRUE( transitionCount >= 2 );
}

// ---------------------------------------------------------------------- 시간과 입력

SW_TEST_CASE( GimmickTest, ImpulsesLastOneStep )
{
    GimmickFixture fixture;
    fixture.populate();
    fixture._circuit.addTriggerImpulse( fixture._trigger, 2.0f );
    fixture._circuit.addTriggerImpulse( fixture._trigger, 3.0f );
    fixture._circuit.step();
    SW_EXPECT_NEAR( 5.0f, fixture._circuit.getActuatorValue( fixture._trigger ), 1e-5f );
    fixture._circuit.step();
    SW_EXPECT_NEAR( 5.0f, fixture._circuit.getActuatorValue( fixture._trigger ), 1e-5f );
    SW_EXPECT_EQUAL( 0, fixture._circuit.getIntState( fixture._trigger, 9 ) ); // 없는 칸
    SW_EXPECT_EQUAL( 0, fixture._circuit.getIntState( fixture._trigger, 0 ) );
}

SW_TEST_CASE( GimmickTest, UpdateConsumesFixedSteps )
{
    GimmickFixture fixture;
    fixture.populate();
    const float32 stepTime = fixture._circuit.getStepTime();
    SW_EXPECT_EQUAL( 0, fixture._circuit.update( GameSeconds{ stepTime * 0.5f } ) );
    SW_EXPECT_EQUAL( 1, fixture._circuit.update( GameSeconds{ stepTime * 0.6f } ) );
    SW_EXPECT_EQUAL( 2, fixture._circuit.update( GameSeconds{ stepTime * 2.0f } ) );
    SW_EXPECT_EQUAL( 3u, fixture._circuit.getStepIndex() );
}

SW_TEST_CASE( GimmickTest, UnbuiltCircuitDoesNothing )
{
    Gimmick circuit;
    SW_EXPECT_FALSE( circuit.isBuilt() );
    SW_EXPECT_EQUAL( 0, circuit.update( GameSeconds{ 10.0f } ) );
    SW_EXPECT_EQUAL( 0, circuit.consumeTime( GameSeconds{ 10.0f } ) );
    circuit.resetToInitial();
    circuit.setTriggerValue( 0, 1.0f );
    circuit.addTriggerImpulse( 0, 1.0f );
    circuit.setPathLength( 5, 1.0f );
    SW_EXPECT_FALSE( circuit.findNode( hashed_string( "x" ) ).has_value() );
}

SW_TEST_CASE( GimmickTest, ResetReturnsToTheInitialState )
{
    GimmickFixture fixture;
    fixture.populate();
    const uint64 initialHash = fixture._circuit.computeStateHash();
    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    fixture._circuit.step();
    SW_EXPECT_NOT_EQUAL( initialHash, fixture._circuit.computeStateHash() );
    fixture._circuit.resetToInitial();
    SW_EXPECT_EQUAL( 0u, fixture._circuit.getStepIndex() );
    SW_EXPECT_EQUAL( 0, fixture._circuit.getIntState( fixture._count, 0 ) );
    SW_EXPECT_EQUAL( initialHash, fixture._circuit.computeStateHash() );
}

// 같은 입력은 같은 상태다 — 재접속 · 저장 복원의 근거다.
SW_TEST_CASE( GimmickTest, SameInputsSameHash )
{
    GimmickFixture first;
    GimmickFixture second;
    first.populate();
    second.populate();
    for ( int32 step = 0; step < 8; ++step )
    {
        const float32 value = step % 3 == 0 ? 1.0f : 0.0f;
        first._circuit.setTriggerValue( first._trigger, value );
        second._circuit.setTriggerValue( second._trigger, value );
        first._circuit.step();
        second._circuit.step();
        SW_EXPECT_EQUAL( first._circuit.computeStateHash(), second._circuit.computeStateHash() );
    }
}

// ---------------------------------------------------------------------- 상태 저장

SW_TEST_CASE( GimmickTest, SavedStateRestoresExactly )
{
    GimmickFixture fixture;
    fixture.populate();
    fixture._circuit.setTriggerValue( fixture._trigger, 1.0f );
    fixture._circuit.step();
    GimmickState saved;
    fixture._circuit.saveState( saved );
    const uint64 savedHash = fixture._circuit.computeStateHash();

    fixture._circuit.setTriggerValue( fixture._trigger, 0.0f );
    fixture._circuit.step();
    fixture._circuit.step();
    const Gimmick::StateLoad result = fixture._circuit.loadState( saved, GimmickStateMatch::Exact );
    SW_EXPECT_TRUE( result._bApplied );
    SW_EXPECT_TRUE( result._match == GimmickStateMatch::Exact );
    SW_EXPECT_EQUAL( savedHash, fixture._circuit.computeStateHash() );
    SW_EXPECT_EQUAL( 1u, fixture._circuit.getStepIndex() );
}

// Spawner 의 maxCount 는 1..256 이다. 0 을 "무제한" 으로 받으면 타이머에 묶인 스포너가 오브젝트를 끝없이 늘린다. 변이: 초기화 검사를 빼면 0 · 257 이 만들어져 진다.
SW_TEST_CASE( GimmickTest, SpawnerNeedsABoundedMaxCount )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    for ( const utf8* pMaxCount : { "0", "257" } )
    {
        GimmickDef def;
        GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "s" ), hashed_string( "Spawner" ) ), hashed_string( "maxCount" ), pMaxCount );
        Gimmick           circuit;
        ValidationContext issues;
        SW_EXPECT_FALSE( circuit.populate( def, registry, issues ) );
    }
    GimmickDef def;
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "s" ), hashed_string( "Spawner" ) ), hashed_string( "maxCount" ), "3" );
    Gimmick           circuit;
    ValidationContext issues;
    SW_EXPECT_TRUE( circuit.populate( def, registry, issues ) );
}

// 대기 노드(Timer · Pulse · Delay)의 남은 스텝은 노드 상태 칸에 있다. 노드는 상태 없는 함수라 다시 세울 객체가 없고, 칸을 옮기면 다음 스텝부터 같다.
SW_TEST_CASE( GimmickTest, StateBytesContinueWaitingNodes )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    GimmickDef def;
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "t" ), hashed_string( "Timer" ) ), hashed_string( "interval" ), "0.1" );
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "p" ), hashed_string( "Pulse" ) ), hashed_string( "seconds" ), "0.2" );
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "d" ), hashed_string( "Delay" ) ), hashed_string( "seconds" ), "0.05" );
    SW_REQUIRE_TRUE( def.addWire( "t.OnTick", "p.In" ) );
    SW_REQUIRE_TRUE( def.addWire( "t.OnTick", "d.In" ) );
    Gimmick           source;
    Gimmick           target;
    ValidationContext issues;
    SW_REQUIRE_TRUE( source.populate( def, registry, issues ) );
    SW_REQUIRE_TRUE( target.populate( def, registry, issues ) );
    for ( int32 step = 0; step < 20; ++step )
    {
        source.step(); // 펄스 · 지연이 도는 도중에 뜬다
    }

    Archive written;
    {
        StateIO io( written );
        source.serializeState( io );
    }
    Archive reading( written.getData(), written.getSize() );
    StateIO io( reading );
    target.serializeState( io );
    io.end();
    SW_REQUIRE_TRUE( io.isOk() );

    const int32 pulse = source.findNode( hashed_string( "p" ) ).value();
    const int32 delay = source.findNode( hashed_string( "d" ) ).value();
    for ( int32 step = 0; step < 40; ++step )
    {
        source.step();
        target.step();
        SW_EXPECT_EQUAL( source.computeStateHash(), target.computeStateHash() );
        SW_EXPECT_EQUAL( source.getOutputBits( pulse ), target.getOutputBits( pulse ) );
        SW_EXPECT_EQUAL( source.getOutputBits( delay ), target.getOutputBits( delay ) );
    }
}

// 노드를 더한 판으로 옛 저장을 읽으면, 허락할 때만 짝 맞는 노드를 옮기고 새 노드는 처음 상태다.
SW_TEST_CASE( GimmickTest, AddedNodeNeedsPermissionToLoad )
{
    GimmickFixture older;
    older.populate();
    older._circuit.setTriggerValue( older._trigger, 1.0f );
    older._circuit.step();
    GimmickState saved;
    older._circuit.saveState( saved );

    GimmickFixture newer;
    (void)newer._def.addNode( hashed_string( "extra" ), hashed_string( "Count" ) );
    newer.populate();
    const Gimmick::StateLoad refused = newer._circuit.loadState( saved, GimmickStateMatch::Exact );
    SW_EXPECT_TRUE( refused._match == GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_FALSE( refused._bApplied );
    SW_EXPECT_EQUAL( 0, newer._circuit.getIntState( newer._count, 0 ) ); // 그대로다

    const Gimmick::StateLoad applied = newer._circuit.loadState( saved, GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_TRUE( applied._bApplied );
    SW_EXPECT_EQUAL( 1, newer._circuit.getIntState( newer._count, 0 ) );
    SW_EXPECT_EQUAL( 0, newer._circuit.getIntState( newer._circuit.findNode( hashed_string( "extra" ) ).value(), 0 ) );
}

// 같은 id 인데 종류가 다르면 어떤 허락으로도 옮기지 않고 그 노드를 알려 준다.
SW_TEST_CASE( GimmickTest, ChangedNodeTypeIsAMismatch )
{
    GimmickFixture older;
    older.populate();
    GimmickState saved;
    older._circuit.saveState( saved );

    GimmickNodeRegistry registry;
    GimmickTestTypes::registerAll( registry );
    GimmickDef def;
    (void)def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
    (void)def.addNode( hashed_string( "g" ), hashed_string( "Trigger" ) ); // 종류를 바꿨다
    (void)def.addNode( hashed_string( "c" ), hashed_string( "Count" ) );
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    const Gimmick::StateLoad result = circuit.loadState( saved, GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_TRUE( result._match == GimmickStateMatch::Mismatch );
    SW_EXPECT_FALSE( result._bApplied );
    SW_EXPECT_TRUE( result._changedNode == circuit.findNode( hashed_string( "g" ) ) );
}

SW_TEST_CASE( GimmickTest, DuplicateSavedIDIsAMismatch )
{
    GimmickFixture fixture;
    fixture.populate();
    GimmickState saved;
    fixture._circuit.saveState( saved );
    saved._listNode.push_back( saved._listNode[0] );
    const Gimmick::StateLoad result = fixture._circuit.loadState( saved, GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_TRUE( result._match == GimmickStateMatch::Mismatch );
    SW_EXPECT_FALSE( result._changedNode.has_value() );
    SW_EXPECT_FALSE( result._bApplied );
}

// ---------------------------------------------------------------------- 등록표 · 정의

SW_TEST_CASE( GimmickTest, ValidateBuildsNothing )
{
    GimmickFixture    fixture;
    ValidationContext issues;
    SW_EXPECT_TRUE( Gimmick::validate( fixture._def, fixture._registry, issues ) );
    SW_EXPECT_TRUE( issues.getIssues().empty() );
    SW_EXPECT_FALSE( fixture._circuit.isBuilt() );
}

SW_TEST_CASE( GimmickDefTest, WiresAreNodeDotPort )
{
    GimmickDef def;
    SW_EXPECT_TRUE( def.addWire( "a.Out", "b.In" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, def.getWires().size() );
    SW_EXPECT_TRUE( def.getWires()[0]._fromPort == hashed_string( "Out" ) );
    SW_EXPECT_FALSE( def.addWire( "noPort", "b.In" ) );
    SW_EXPECT_FALSE( def.addWire( "a.Out", "noPort" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, def.getWires().size() );
}

SW_TEST_CASE( GimmickDefTest, SetParamReplacesAndFindReads )
{
    GimmickDef::NodeDef node;
    GimmickNodeDefTestAccess::setParam( node, hashed_string( "A" ), "1" );
    GimmickNodeDefTestAccess::setParam( node, hashed_string( "A" ), "2" );
    SW_EXPECT_EQUAL( size_t{ 1 }, node._listParam.size() );
    SW_EXPECT_TRUE( *node.findParam( hashed_string( "A" ) ) == "2" );
    SW_EXPECT_TRUE( node.findParam( hashed_string( "B" ) ) == nullptr );
}

/** @brief [GimmickTest] 내장 Mover 의 mode 는 열거자 이름(`LoopMode`, 철자 그대로)만 받는다 */
SW_TEST_CASE( GimmickTest, BuiltinMoverModeReadsEnumeratorNames )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    for ( const utf8* pMode : { "Once", "Loop", "PingPong" } )
    {
        GimmickDef def;
        GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "m" ), hashed_string( "Mover" ) ), hashed_string( "mode" ), pMode );
        Gimmick           circuit;
        ValidationContext issues;
        SW_EXPECT_TRUE_MSG( circuit.populate( def, registry, issues ), pMode );
    }
    GimmickDef def;
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "m" ), hashed_string( "Mover" ) ), hashed_string( "mode" ), "pingpong" );
    Gimmick           circuit;
    ValidationContext issues;
    SW_EXPECT_FALSE( circuit.populate( def, registry, issues ) );
    SW_REQUIRE_FALSE( issues.getIssues().empty() );
    SW_EXPECT_TRUE( issues.getIssues()[0]._message.find( "mode must be" ) != string::npos );
    SW_EXPECT_EQUAL( static_cast<uint64>( hashed_string( "m" ).getHash() ), issues.getIssues()[0]._sourceID ); // 노드의 문제는 그 노드 id 가 출처다
}

/** @brief [GimmickTest] 결함: 한 스텝에 오른 입력을 번호 순으로 모두 셌다. 두 걸음에 배선한 버튼 하나를 누르면 두 칸을 갔다 — 한 스텝은 한 걸음만 본다 */
SW_TEST_CASE( GimmickTest, BuiltinSequenceTakesOneStepPerPress )
{
    GimmickSequenceFixture fixture( R"(<Gimmick><Node id="low" type="Interaction"/><Node id="high" type="Interaction"/><Node id="order" type="Sequence" count="3"/>
  <Wire from="low.OnUsed" to="order.In0"/><Wire from="low.OnUsed" to="order.In1"/><Wire from="high.OnUsed" to="order.In2"/></Gimmick>)" );
    SW_EXPECT_FALSE( fixture.press( "low" ) );
    SW_EXPECT_EQUAL( 1, fixture.getProgress() );
    SW_EXPECT_FALSE( fixture.press( "low" ) ); // 같은 버튼을 다시 눌러도 오름으로 잡힌다(정리 스텝)
    SW_EXPECT_EQUAL( 2, fixture.getProgress() );
    SW_EXPECT_FALSE( fixture.press( "high" ) );
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, fixture._order, hashed_string( "Done" ) ) );
}

/** @brief [GimmickTest] wrongCountsAsFirst 가 1(기본)이면 틀린 In0 을 첫 걸음으로 세고, 0 이면 틀리면 0 부터다 */
SW_TEST_CASE( GimmickTest, BuiltinSequenceWrongInputRestart )
{
    for ( const bool bCountsAsFirst : { true, false } )
    {
        GimmickSequenceFixture fixture( bCountsAsFirst ? R"(<Gimmick><Node id="a" type="Interaction"/><Node id="b" type="Interaction"/><Node id="order" type="Sequence" count="2"/>
  <Wire from="a.OnUsed" to="order.In0"/><Wire from="b.OnUsed" to="order.In1"/></Gimmick>)"
                                                       : R"(<Gimmick><Node id="a" type="Interaction"/><Node id="b" type="Interaction"/><Node id="order" type="Sequence" count="2" wrongCountsAsFirst="0"/>
  <Wire from="a.OnUsed" to="order.In0"/><Wire from="b.OnUsed" to="order.In1"/></Gimmick>)" );
        SW_EXPECT_FALSE( fixture.press( "a" ) );
        SW_EXPECT_TRUE( fixture.press( "a" ) ); // b 를 기다리는데 a 다
        SW_EXPECT_EQUAL( bCountsAsFirst ? 1 : 0, fixture.getProgress() );
    }
}

/** @brief [GimmickTest] 결함: 저장 상태의 진행 단계를 그대로 `1u << progress` 의 포트 번호로 썼다. 세이브 · 스냅숏의 범위 밖 값은 옮기지 않고 그 노드를 알린다 */
SW_TEST_CASE( GimmickTest, OutOfRangeSlotValueIsAMismatch )
{
    GimmickSequenceFixture fixture( R"(<Gimmick><Node id="a" type="Interaction"/><Node id="order" type="Sequence" count="2"/><Wire from="a.OnUsed" to="order.In0"/></Gimmick>)" );
    GimmickState           saved;
    fixture._circuit.saveState( saved );
    for ( GimmickNodeState& node : saved._listNode )
    {
        if ( node._id == hashed_string( "order" ).getHash() )
            node._listIntState[0] = 40;
    }
    const Gimmick::StateLoad result = fixture._circuit.loadState( saved, GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_TRUE( result._match == GimmickStateMatch::Mismatch );
    SW_EXPECT_FALSE( result._bApplied );
    SW_EXPECT_TRUE( result._changedNode == optional<int32>( fixture._order ) );
    SW_EXPECT_EQUAL( 0, fixture.getProgress() );
}

/** @brief [GimmickTest] 결함: 사건 트리거(Interaction · Damage)가 저장 상태의 쌓인 사건 수에 그대로 더해 int32 가 넘쳤다. 상한 밖 값은 옮기지 않는다 */
SW_TEST_CASE( GimmickTest, PendingEventCountOutOfRangeIsAMismatch )
{
    GimmickSequenceFixture fixture( R"(<Gimmick><Node id="a" type="Interaction"/><Node id="order" type="Sequence" count="2"/><Wire from="a.OnUsed" to="order.In0"/></Gimmick>)" );
    GimmickState           saved;
    fixture._circuit.saveState( saved );
    for ( GimmickNodeState& node : saved._listNode )
    {
        if ( node._id == hashed_string( "a" ).getHash() )
            node._listIntState[1] = MathUtil::kMaxInt32;
    }
    const Gimmick::StateLoad result = fixture._circuit.loadState( saved, GimmickStateMatch::NodeSetChanged );
    SW_EXPECT_TRUE( result._match == GimmickStateMatch::Mismatch );
    SW_EXPECT_FALSE( result._bApplied );
}

/** @brief [GimmickTest] Flag 노드 바인딩은 플래그를 On 출력에 맞추고, 바꾼 때만 true 다 */
SW_TEST_CASE( GimmickTest, FlagBindingFollowsTheOutput )
{
    const FlagName                             opened = sw::test::TestRunner::declareTestFlag( "opened" ); // 회로를 읽을 때 대조하므로 먼저 선언한다
    GimmickSequenceFixture                     fixture( R"(<Gimmick><Node id="go" type="Interaction"/><Node id="order" type="Sequence" count="1"/><Node id="done" type="Flag" flag="opened"/>
  <Wire from="go.OnUsed" to="order.In0"/><Wire from="order.Done" to="done.In"/></Gimmick>)" );
    ValidationContext                          context( "collect" );
    const optional<vector<GimmickFlagBinding>> collected = GimmickFlagBinding::collect( fixture._circuit, context );
    SW_REQUIRE_TRUE( collected.has_value() );
    SW_EXPECT_TRUE( context.getIssues().empty() );
    const vector<GimmickFlagBinding>& listBinding = *collected;
    SW_REQUIRE_EQUAL( size_t{ 1 }, listBinding.size() );
    SW_EXPECT_TRUE( listBinding[0]._flag == opened );
    GameFlags flags;
    SW_EXPECT_FALSE( listBinding[0].apply( fixture._circuit, flags ) ); // 꺼져 있고 플래그도 없다
    (void)fixture.press( "go" );
    SW_EXPECT_TRUE( listBinding[0].apply( fixture._circuit, flags ) );
    SW_EXPECT_TRUE( flags.hasFlag( opened ) );
    SW_EXPECT_FALSE( listBinding[0].apply( fixture._circuit, flags ) );
    fixture._circuit.resetToInitial();
    SW_EXPECT_TRUE( listBinding[0].apply( fixture._circuit, flags ) ); // 회로가 주인이라 꺼지면 지운다
    SW_EXPECT_FALSE( flags.hasFlag( opened ) );
}

/** @brief [GimmickTest] 결함: Flag 노드의 플래그를 회로를 묶을 때야 대조해 카탈로그 읽기는 오타를 받았다. 선언되지 않은 플래그는 회로 읽기 오류이고 그 노드가 출처다 */
SW_TEST_CASE( GimmickTest, FlagNodeNeedsDeclaredFlagWhenRead )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    GimmickDef def;
    GimmickNodeDefTestAccess::setParam( def.addNode( hashed_string( "done" ), hashed_string( "Flag" ) ), hashed_string( "flag" ), "gimmickTest.undeclaredOpened" );
    ValidationContext issues;
    SW_EXPECT_FALSE( Gimmick::validate( def, registry, issues ) );
    SW_REQUIRE_FALSE( issues.getIssues().empty() );
    SW_EXPECT_TRUE( issues.getIssues()[0]._message.find( "not a flag declared" ) != string::npos );
    SW_EXPECT_EQUAL( static_cast<uint64>( hashed_string( "done" ).getHash() ), issues.getIssues()[0]._sourceID );

    (void)sw::test::TestRunner::declareTestFlag( "gimmickTest.undeclaredOpened" );
    ValidationContext declaredIssues;
    SW_EXPECT_TRUE( Gimmick::validate( def, registry, declaredIssues ) );
}

/** @brief [GimmickTest] 결함: 연속 두 스텝에 Interaction 을 쓰면 OnUsed 가 켜진 채라 오름이 하나였다. 사용마다 오름 하나를 내고, 남은 사용은 내림 스텝 뒤에 낸다 */
SW_TEST_CASE( GimmickTest, InteractionRisesOncePerUse )
{
    GimmickSequenceFixture fixture( R"(<Gimmick><Node id="use" type="Interaction"/><Node id="order" type="Counter" target="9"/>
  <Wire from="use.OnUsed" to="order.Count"/></Gimmick>)" );
    const int32            use = fixture._circuit.findNode( hashed_string( "use" ) ).value();
    fixture._circuit.addTriggerImpulse( use, 1.0f );
    fixture._circuit.step();
    fixture._circuit.addTriggerImpulse( use, 1.0f ); // 바로 다음 스텝
    fixture._circuit.step();
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( fixture._circuit, use, hashed_string( "OnUsed" ) ) ); // 내림 스텝을 끼운다
    fixture._circuit.step();
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, use, hashed_string( "OnUsed" ) ) );
    fixture._circuit.addTriggerImpulse( use, 2.0f ); // 한 스텝에 둘
    for ( int32 index = 0; index < 6; ++index )
    {
        fixture._circuit.step();
    }
    SW_EXPECT_EQUAL( 4, fixture.getProgress() );
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( fixture._circuit, use, hashed_string( "Toggled" ) ) ); // 넷을 썼다 — 짝수 번 뒤집힘
}

/** @brief [GimmickTest] 결함: 연속 두 스텝에 맞으면 OnDamaged 가 켜진 채라 오름이 하나였다. 한 스텝의 여러 피해는 오름 하나, 연속 스텝의 피해는 내림 스텝을 끼워 오름 하나씩이다 */
SW_TEST_CASE( GimmickTest, DamageRisesOncePerDamagedStep )
{
    GimmickSequenceFixture fixture( R"(<Gimmick><Node id="hit" type="Damage" health="30"/><Node id="order" type="Counter" target="9"/>
  <Wire from="hit.OnDamaged" to="order.Count"/></Gimmick>)" );
    const int32            hit = fixture._circuit.findNode( hashed_string( "hit" ) ).value();
    fixture._circuit.addTriggerImpulse( hit, 5.0f ); // 한 스텝에 세 번
    fixture._circuit.addTriggerImpulse( hit, 5.0f );
    fixture._circuit.addTriggerImpulse( hit, 5.0f );
    fixture._circuit.step();
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, hit, hashed_string( "OnDamaged" ) ) );
    fixture._circuit.addTriggerImpulse( hit, 10.0f ); // 바로 다음 스텝
    fixture._circuit.step();
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( fixture._circuit, hit, hashed_string( "OnDamaged" ) ) ); // 내림 스텝을 끼운다
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( fixture._circuit, hit, hashed_string( "Broken" ) ) );    // 누적 25 < 30
    fixture._circuit.addTriggerImpulse( hit, 10.0f );
    fixture._circuit.step();
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, hit, hashed_string( "OnDamaged" ) ) );
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( fixture._circuit, hit, hashed_string( "Broken" ) ) ); // 누적은 맞은 스텝에 바로 반영한다
    for ( int32 index = 0; index < 4; ++index )
    {
        fixture._circuit.step();
    }
    SW_EXPECT_EQUAL( 3, fixture.getProgress() ); // 피해 스텝 셋 = 오름 셋
}

/**
 * @brief [GimmickTest] 체크포인트를 잡은 뒤 뜬 오브젝트 상태(스냅샷)와 상태 바이트를 다시 세우면 `restoreCheckpoint` 가 처음 상태가 아니라 기록과 같은 체크포인트로 돌아간다
 * @details 기믹은 상태 바이트 뿌리라 RuntimeState 칸(체크포인트)은 상태 바이트만 싣는다. 스냅샷 경로(`GameStateSnapshot`)처럼 둘을 함께 뜬다.
 */
SW_TEST_CASE( GimmickTest, CheckpointTravelsWithTheObjectState )
{
    GimmickCheckpointFixture record( true );
    record.pulse();
    record.pulse();
    record._pGimmick->captureCheckpoint();
    const uint64 checkpointHash = record._pGimmick->getCircuit().computeStateHash();
    record.pulse();
    SW_REQUIRE_TRUE( record._pGimmick->getCircuit().computeStateHash() != checkpointHash );
    GameObject&            owner = record._pGimmick->getOwner();
    const expected<string> state = ObjectStateSerializer::save( &owner, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
    SW_REQUIRE_TRUE( state.has_value() );
    vector<uint8> componentState;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( owner, componentState ) );
    SW_REQUIRE_TRUE( componentState.empty() == false );

    GimmickCheckpointFixture restored( false );
    GameObject*              pRestoredOwner = restored._manager.findGameObjectByName( hashed_string( GimmickCheckpointFixture::kOwnerName ) );
    SW_REQUIRE_NOT_NULL( pRestoredOwner );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestoredOwner, *state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Snapshot } ) );
    ComponentStateCodec::restoreObject( *pRestoredOwner, componentState ); // 시작 전이라 기믹이 들고 있다가 시작할 때 연다
    restored._manager.beginPlay();
    GimmickComponent* pRestored = pRestoredOwner->getComponent<GimmickComponent>();
    SW_REQUIRE_TRUE( pRestored != nullptr && pRestored->getCircuit().isBuilt() );

    record._pGimmick->restoreCheckpoint();
    pRestored->restoreCheckpoint();
    SW_EXPECT_EQUAL( checkpointHash, record._pGimmick->getCircuit().computeStateHash() );
    SW_EXPECT_EQUAL( checkpointHash, pRestored->getCircuit().computeStateHash() );
}

/**
 * @brief [GimmickTest] 작동기가 읽는 출력 포트 번호는 다시 지을 때마다 새로 푼다 — 같은 노드 자리에 출력 표가 다른 종류가 오면 새 종류의 포트를 읽는다
 * @details 처음 회로의 0 번 노드는 Hazard(펄스 출력 OnDamageTick 이 포트 2), 다시 지은 회로의 0 번 노드는 Enable(Enabled 가 포트 0)이다. 옛 번호를 쥐고 있으면 꺼진 포트 2 를 읽어 문을 켜지 못한다.
 */
SW_TEST_CASE( GimmickTest, ActuatorOutputPortRelinksAfterRebuild )
{
    GameObjectManager manager;
    GameObject*       pOwner = manager.createGameObject( hashed_string( "Panel" ) );
    GameObject*       pDoor  = manager.createGameObject( hashed_string( "Door" ) );
    pDoor->setActive( false );
    pOwner->addComponent<GimmickTriggerComponent>();
    // Hazard 노드는 대상의 겹친 것을 읽어 감지 트리거를 요구한다(`OccupantIndex::requireOverlapSensor`).
    RigidBodyComponent* pSensor = test::PhysicsTestBodies::addBox( *pOwner, float3{}, float3{ 0.5f, 0.5f, 0.5f }, PhysicsBodyType::Static );
    SW_REQUIRE_NOT_NULL( pSensor );
    pSensor->setTrigger( true );
    GimmickComponent* pGimmick = pOwner->addComponent<GimmickComponent>();
    pGimmick->addNode( hashed_string( "hazard" ), hashed_string( "Hazard" ), "" );
    SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *pGimmick ) );

    pGimmick->clearCircuit();
    pGimmick->addNode( hashed_string( "enable" ), hashed_string( "Enable" ), "startEnabled=1", pDoor->getHandle() );
    SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *pGimmick ) );
    manager.beginPlay(); // 시작이 작동기를 한 번 적용한다
    SW_EXPECT_TRUE( pDoor->isActiveSelf() );
}

/** @brief [GimmickTest] 롤백 · 넷 묶음(`GimmickStateSnapshot`)도 체크포인트를 실어, 바이트로 옮겨 적용한 회로의 `restoreCheckpoint` 가 기록과 같은 자리로 간다 */
SW_TEST_CASE( GimmickTest, CheckpointTravelsWithTheStateSnapshot )
{
    GimmickCheckpointFixture record( true );
    record.pulse();
    record._pGimmick->captureCheckpoint();
    const uint64 checkpointHash = record._pGimmick->getCircuit().computeStateHash();
    record.pulse();
    record.pulse();
    GimmickStateSnapshot snapshot;
    snapshot.collect( record._manager );
    SW_REQUIRE_EQUAL( size_t{ 1 }, snapshot._listEntry.size() );
    SW_EXPECT_FALSE( snapshot._listEntry[0]._checkpoint.isEmpty() );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( snapshot.write( bytes ) );

    GimmickCheckpointFixture other( true ); // 같은 회로, 체크포인트를 잡지 않았다
    GimmickStateSnapshot     received;
    SW_REQUIRE_TRUE( received.read( bytes ) == LayoutReadResult::Ok );
    SW_REQUIRE_EQUAL( 1u, received.apply( other._manager ) );
    other._pGimmick->restoreCheckpoint();
    SW_EXPECT_EQUAL( checkpointHash, other._pGimmick->getCircuit().computeStateHash() );
}

/** @brief [GimmickTest] `gimmick.checkpoint` · `restore` · `reset` 동작은 대상 칸의 활성자가 아니라 이름으로 고른 회로를 되돌린다 */
SW_TEST_CASE( GimmickTest, CircuitActionsPickTheGimmickByName )
{
    GimmickCheckpointFixture fixture( true );
    const uint64             initialHash = fixture._pGimmick->getCircuit().computeStateHash();
    ActionContext            context;
    GameplayAuthorityInfo::setActionTarget( context._world, fixture._manager.createGameObject( hashed_string( "Visitor" ) ) );
    const auto run = [&context]( string_view text )
    {
        GameActionCall call;
        SW_EXPECT_TRUE( GameActionCall::compileText( text, "TestGimmick", call ) );
        SW_EXPECT_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    };

    fixture.pulse();
    run( "gimmick.checkpoint(Puzzle)" );
    const uint64 checkpointHash = fixture._pGimmick->getCircuit().computeStateHash();
    fixture.pulse();
    run( "gimmick.restore(Puzzle)" );
    SW_EXPECT_EQUAL( checkpointHash, fixture._pGimmick->getCircuit().computeStateHash() );
    run( "gimmick.reset(Puzzle)" );
    SW_EXPECT_EQUAL( initialHash, fixture._pGimmick->getCircuit().computeStateHash() );
}

/** @brief [GimmickTest] 회로가 아직 읽지 않은 트리거의 피해와 사용 수는 상태에 실려 되살아난다 */
SW_TEST_CASE( GimmickTest, TriggerCarriesUnreadDamageAndUses )
{
    GameObjectManager manager;
    GameObject*       pSource = manager.createGameObject( hashed_string( "Source" ) );
    GameObject*       pTarget = manager.createGameObject( hashed_string( "Target" ) );
    pSource->addComponent<InteractableComponent>();
    pTarget->addComponent<InteractableComponent>();
    GimmickTriggerComponent* pWritten  = pSource->addComponent<GimmickTriggerComponent>();
    GimmickTriggerComponent* pRestored = pTarget->addComponent<GimmickTriggerComponent>();
    pWritten->applyDamage( 3.0f );
    GimmickTriggerImpulse seen;
    seen._completedCount = static_cast<uint32>( -2 ); // 완료 수 0 가운데 둘이 아직 읽히지 않았다
    pWritten->acknowledgeUses( seen );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSource, bytes ) );
    ComponentStateCodec::restoreObject( *pTarget, bytes );

    SW_EXPECT_NEAR( 3.0f, pRestored->peekDamage()._amount, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, pRestored->peekUses()._amount, 1.0e-4f );
}

/**
 * @brief [GimmickTest] 결함: Spawner 는 Reset 사이의 누계만 세어, Reset 을 타이머에 이은 회로가 오브젝트를 끝없이 늘렸다.
 *        살아 있는 수(바깥이 넣는 트리거 값)가 maxAlive 에 닿은 동안은 내지 않고 누계에도 세지 않으며, 자리가 나면 다시 낸다
 * @details 변이: 스텝이 살아 있는 수를 보지 않으면 둘째 누름에서 낸다. 막힌 누름을 누계에 세면 둘째 누름 뒤에 Exhausted 가 켜진다. maxAlive 범위 검사를 빼면 0 · 257 이 만들어진다.
 */
SW_TEST_CASE( GimmickTest, SpawnerHoldsWhileItsLiveCountIsFull )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    for ( const utf8* pRefusedXML : { R"(<Gimmick><Node id="s" type="Spawner" maxAlive="0"/></Gimmick>)", R"(<Gimmick><Node id="s" type="Spawner" maxAlive="257"/></Gimmick>)" } )
    {
        GimmickDef refused;
        SW_REQUIRE_TRUE( refused.loadFromDetachedText( pRefusedXML, "SpawnerMaxAlive" ) );
        Gimmick           refusedCircuit;
        ValidationContext refusedIssues;
        SW_EXPECT_FALSE( refusedCircuit.populate( refused, registry, refusedIssues ) );
    }
    GimmickDef def;
    SW_REQUIRE_TRUE( def.loadFromDetachedText( R"(<Gimmick><Node id="sig" type="Signal"/><Node id="s" type="Spawner" maxCount="2" maxAlive="1"/>
  <Wire from="sig.Active" to="s.Spawn"/></Gimmick>)",
                                               "SpawnerMaxAlive" ) );
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    const int32 signal  = circuit.findNode( hashed_string( "sig" ) ).value();
    const int32 spawner = circuit.findNode( hashed_string( "s" ) ).value();
    // 살아 있는 수가 @p aliveCount 일 때 신호를 켰다 끄고, 켠 스텝에 냈는지를 돌려준다.
    const auto press = [&circuit, signal, spawner]( float32 aliveCount )
    {
        circuit.setTriggerValue( spawner, aliveCount );
        circuit.setTriggerValue( signal, 1.0f );
        circuit.step();
        const bool bSpawned = test::GimmickTestUtil::isOutputOn( circuit, spawner, hashed_string( "OnSpawn" ) );
        circuit.setTriggerValue( signal, 0.0f );
        circuit.step();
        return bSpawned;
    };
    SW_EXPECT_TRUE( press( 0.0f ) );
    SW_EXPECT_FALSE( press( 1.0f ) );                                                                       // 하나가 살아 있다
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( circuit, spawner, hashed_string( "Exhausted" ) ) ); // 막힌 누름은 누계에 세지 않았다
    SW_EXPECT_TRUE( press( 0.0f ) );                                                                        // 그것이 사라지면 다시 낸다
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( circuit, spawner, hashed_string( "Exhausted" ) ) );  // 누계 2 = maxCount
}

/**
 * @brief [GimmickTest] 기믹은 제 Spawner 가 세워 살아 있는 오브젝트를 표지(`GimmickSpawnedComponent`)로 센다 — 다른 노드의 것은 세지 않고, 사라지면 빠지며,
 *        뜬 오브젝트 상태(리플레이 키 · 되감기가 싣는 스냅샷)로 되살아난 오브젝트는 다시 센다
 * @details 연결을 기믹의 상태 칸(핸들 목록)에 두면 상태 바이트가 싣지 못해 저장하는 순간 멈췄다(6bf3acc413 을 되돌린 까닭) — 그래서 세운 오브젝트 쪽에 둔다.
 *          프리팹을 비워 실제로 세우지는 않고, 세운 오브젝트는 표지를 단 오브젝트로 대신한다. 변이: 표지 칸을 NoSave 로 두면 되살린 오브젝트를 세지 못해 마지막 누름에서 낸다.
 */
SW_TEST_CASE( GimmickTest, SpawnerCountsLiveSpawnsByTheirMark )
{
    GameObjectManager        manager;
    GameObject*              pOwner   = manager.createGameObject( hashed_string( "Dispenser" ) );
    GimmickTriggerComponent* pTrigger = pOwner->addComponent<GimmickTriggerComponent>();
    GimmickComponent*        pGimmick = pOwner->addComponent<GimmickComponent>();
    pGimmick->addNode( hashed_string( "signal" ), hashed_string( "Signal" ), "" );
    pGimmick->addNode( hashed_string( "spawn" ), hashed_string( "Spawner" ), "maxCount=9; maxAlive=1" );
    pGimmick->addWire( "signal.Active", "spawn.Spawn" );
    SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *pGimmick ) );
    manager.beginPlay();
    const int32 spawner = GimmickComponentTestAccess::findNode( *pGimmick, hashed_string( "spawn" ) ).value();
    // 신호를 켰다 끄고, 켠 스텝에 Spawner 가 냈는지를 돌려준다.
    const auto press = [pGimmick, pTrigger, spawner]()
    {
        pTrigger->setSignal( 1.0f );
        pGimmick->stepOnce();
        const bool bSpawned = test::GimmickTestUtil::isOutputOn( pGimmick->getCircuit(), spawner, hashed_string( "OnSpawn" ) );
        pTrigger->setSignal( 0.0f );
        pGimmick->stepOnce();
        return bSpawned;
    };
    SW_EXPECT_TRUE( press() ); // 살아 있는 것이 없다
    GameObject* pOtherSpawn = manager.createGameObject( hashed_string( "OtherSpawn" ) );
    GimmickSpawnedComponent::mark( *pOtherSpawn, pOwner->getHandle(), hashed_string( "elsewhere" ) );
    SW_EXPECT_TRUE( press() ); // 다른 노드가 세운 것은 세지 않는다
    GameObject* pSpawned = manager.createGameObject( hashed_string( "Spawned" ) );
    GimmickSpawnedComponent::mark( *pSpawned, pOwner->getHandle(), hashed_string( "spawn" ) );
    SW_EXPECT_FALSE( press() ); // 제 노드가 세운 하나가 살아 있다

    const expected<string> state = ObjectStateSerializer::save( pSpawned, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
    SW_REQUIRE_TRUE( state.has_value() );
    manager.destroyGameObject( pSpawned );
    SW_EXPECT_TRUE( press() ); // 사라졌다 — 다시 낸다
    GameObject* pRevived = manager.createGameObject( hashed_string( "Revived" ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRevived, *state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Snapshot } ) );
    SW_REQUIRE_NOT_NULL( pRevived->getComponent<GimmickSpawnedComponent>() );
    SW_EXPECT_FALSE( press() ); // 되살아난 오브젝트의 표지가 같은 기믹 · 노드를 가리킨다
}

SW_TEST_FILE_END()
