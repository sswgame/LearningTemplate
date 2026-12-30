// GimmickDebugLinesTest — 기믹 디버거 줄: 스텝 머리 줄, 노드마다 켜진 포트 이름, 최근 출력 전이(nogpu).
#include "pch.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Game/Gameplay/Gimmick/GimmickDebugLines.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistryTestAccess.h"

SW_TEST_FILE_BEGIN( TestGimmickDebugLines )

using namespace sw;

namespace
{
    // Trigger: 값이 문턱(매개변수 0) 이상이면 출력을 켠다.
    void stepTrigger( GimmickNodeContext& context ) { context.setOutput( 0, context._triggerValue >= context.getNumber( 0 ) ); }
} // namespace

/** @brief [GimmickDebugLinesTest] 머리 줄은 스텝 수, 노드 줄은 `노드 (종류)` 와 켜진 포트 이름, 그 아래 최근 전이가 `전 -> 후` 로 적힌다 */
SW_TEST_CASE( GimmickDebugLinesTest, LinesNamePortsAndTransitions )
{
    GimmickNodeRegistry registry;
    GimmickNodeType     trigger;
    trigger._name       = hashed_string( "Trigger" );
    trigger._category   = GimmickNodeCategory::Trigger;
    trigger._listOutput = { hashed_string( "Out" ) };
    GimmickParamInfo threshold;
    threshold._name        = hashed_string( "Threshold" );
    threshold._defaultText = "1";
    trigger._listParam     = { threshold };
    trigger._pStep         = &stepTrigger;
    SW_REQUIRE_TRUE( GimmickNodeRegistryTestAccess::registerType( registry, trigger ) );

    GimmickDef def;
    (void)def.addNode( hashed_string( "s" ), hashed_string( "Trigger" ) );
    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    circuit.setTriggerValue( circuit.findNode( hashed_string( "s" ) ).value(), 1.0f );
    circuit.step();

    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    GimmickDebugLines::write( writer, circuit, 64 );
    SW_REQUIRE_EQUAL( uint32( 3 ), writer.getLineCount() );
    SW_EXPECT_EQUAL( string( "step" ), string( writer.getLineAt( 0 )._label ) );
    SW_EXPECT_EQUAL( string( "1" ), string( writer.getLineAt( 0 )._value ) );
    SW_EXPECT_EQUAL( string( "s (Trigger)" ), string( writer.getLineAt( 1 )._label ) );
    SW_EXPECT_EQUAL( size_t( 0 ), string( writer.getLineAt( 1 )._value ).find( "out Out  in -" ) );
    SW_EXPECT_EQUAL( string( "step 0" ), string( writer.getLineAt( 2 )._label ) );
    SW_EXPECT_EQUAL( string( "s - -> Out" ), string( writer.getLineAt( 2 )._value ) );

    DebugHUDSectionWriter capped{ SceneIterationTestAccess::getKey() };
    GimmickDebugLines::write( capped, circuit, 1 );
    SW_REQUIRE_EQUAL( uint32( 3 ), capped.getLineCount() ); // 머리 줄은 상한에 들지 않고, 넘친 바뀜 한 줄은 남은 수로 적는다
    SW_EXPECT_EQUAL( string( "..." ), string( capped.getLineAt( 2 )._label ) );
    SW_EXPECT_EQUAL( string( "1 more" ), string( capped.getLineAt( 2 )._value ) );
}

SW_TEST_FILE_END()
