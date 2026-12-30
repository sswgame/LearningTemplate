// ReflectionReportTest — 등록 내용을 글로 쓰는 진단(`-gv_dumpReflection`)이 등록된 그대로를 보인다(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Diagnostics/ReflectionReport.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/TypeRegistry.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestReflectionReport )

using namespace sw;

/** @brief [ReflectionReportTest] 부모 사슬 · 실제 자리 · 범위 · 열거자 값을 등록된 그대로 글로 보여 준다 */
SW_TEST_CASE( ReflectionReportTest, ShowsTheRegisteredLayout )
{
    const ReflectionReport report{ engine::EngineScopeUtil::getSubsystem<TypeRegistry>() };

    const string camera = report.describeType( hashed_string( "CameraComponent" ) );
    for ( const utf8* pExpected : { "TYPE sw::CameraComponent", "parents:", "sw::SceneComponent", "[sw::CameraComponent]", "PROPERTY _fovY : Radians",
                                    "@offset", "Min=5.7", "Max=179.9" } )
    {
        StringBuilder<constant::buffer::kMax4096> message;
        message.appendFormat( "missing: %#\n%#", pExpected, camera );
        SW_EXPECT_TRUE_MSG( camera.find( pExpected ) != string::npos, message.c_str() );
    }

    const string light = report.describeType( hashed_string( "sw::DirectionalLightComponent" ) );
    SW_EXPECT_TRUE_MSG( light.find( "(bit field)" ) != string::npos, light.c_str() );

    const string role = report.describeEnum( hashed_string( "CameraRole" ) );
    SW_EXPECT_TRUE_MSG( role.find( "Viewport = 1" ) != string::npos && role.find( "unsigned" ) != string::npos, role.c_str() );

    SW_EXPECT_TRUE( report.describeType( hashed_string( "NoSuchTypeAnywhere" ) ).find( "is not registered" ) != string::npos );
}

/** @brief [ReflectionReportTest] 함수와 이벤트의 인자 이름 · 기본 인자를 보인다 */
SW_TEST_CASE( ReflectionReportTest, ShowsParametersAndEvents )
{
    const string text = ReflectionReport{ engine::EngineScopeUtil::getSubsystem<TypeRegistry>() }.describeType( hashed_string( "sw::InvokeDemoSubject" ) );
    SW_EXPECT_TRUE_MSG( text.find( "FUNCTION heal(int32 amount, float32 multiplier = 1.5f) -> int32" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "EVENT _onHpChanged(int32 newHp, string reason)" ) != string::npos, text.c_str() );
}

SW_TEST_FILE_END()
