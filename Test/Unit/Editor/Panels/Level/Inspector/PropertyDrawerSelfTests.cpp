/**
 * @file PropertyDrawerSelfTests.cpp
 * @brief 인스펙터 프로퍼티 그리기 확장 등록(`EditorPropertyDrawerRegistration`)의 에디터 자체 테스트입니다.
 */
#include "pch.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( PropertyDrawerSelfTests )

    namespace
    {
        struct PropertyDrawerSelfTestsInternal
        {
            /** @brief 그리기 확장 등록 항목의 예제입니다. 테스트 전용 타입 이름에 연결되며 그 타입의 프로퍼티는 없습니다. */
            class SelfTestPropertyDrawer final : public IPropertyDrawer
            {
            public:
                bool draw( const PropertyValueRow& /*row*/, PropertyGridViewModel& /*model*/ ) override { return true; }
            };

            /** @brief 그리기 확장 등록 항목이 프로퍼티 매니저에 등록되고 내장 위젯은 그대로 남습니다. */
            static test::TestStep runPropertyDrawerRegistered( test::TestStepContext& context )
            {
                editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().syncWithRegistry();
                context.expect( editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().find( "SelfTestDrawerType" ) != nullptr, "the registered property drawer is not in the manager" );
                context.expect( editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().find( "float32" ) != nullptr, "the built-in float32 widget is gone" );
                // 선언된 이름 선택기(`DeclaredNamePropertyDrawer`)가 없으면 FlagName 칸은 "No inspector" 로만 보인다(내장 형식이 아니다).
                context.expect( editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().find( "FlagName" ) != nullptr, "the FlagName picker is not registered" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorPropertyDrawerRegistration, SelfTestDrawerType, { "SelfTestDrawerType", 0 },
                        &EditorExtensionRegistration::makeExtension<PropertyDrawerSelfTestsInternal::SelfTestPropertyDrawer> );
    SW_EDITOR_SELF_TEST( inspector, propertyDrawerRegistered, &PropertyDrawerSelfTestsInternal::runPropertyDrawerRegistered )

    SW_TEST_FILE_END()
} // namespace sw::editor
