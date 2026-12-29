#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestComponentInspectorSubsystem )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ComponentInspectorSubsystemTestAccess @brief `ComponentInspectorSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ComponentInspectorSubsystemTestAccess
    {
        static constexpr const utf8* kRegisterDefaults = "registerDefaults";

        static void registerDefaults( ComponentInspectorSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kRegisterDefaults ); }
    };
} // namespace

/** @brief [InspectorComponentSubsystemTest] 확장이 그리는 칸은 `PROPERTY( Inspector = Custom )` 선언에서 온다 — 파생(카메라)은 기반(씬 컴포넌트)의 칸까지 갖고, 확장이 없는 형식은 비어 있다 */
SW_TEST_CASE( InspectorComponentSubsystemTest, DrawnPropertiesComeFromDeclaration )
{
    ComponentInspectorSubsystem subsystem;
    ComponentInspectorSubsystemTestAccess::registerDefaults( subsystem );

    const ComponentInspectorSet sceneSet = subsystem.getOrCreateInspectorsForType( *SceneComponent::StaticType() );
    SW_EXPECT_EQUAL( size_t{ 1 }, sceneSet._listInspector.size() );
    SW_EXPECT_EQUAL( size_t{ 3 }, sceneSet._listDrawnProperty.size() );

    const ComponentInspectorSet cameraSet = subsystem.getOrCreateInspectorsForType( *CameraComponent::StaticType() );
    SW_EXPECT_EQUAL( size_t{ 2 }, cameraSet._listInspector.size() );
    SW_EXPECT_EQUAL( size_t{ 8 }, cameraSet._listDrawnProperty.size() );
    for ( const hashed_string& name : sceneSet._listDrawnProperty )
    {
        SW_EXPECT_TRUE( VectorUtil::contains( cameraSet._listDrawnProperty, name ) );
    }
    SW_EXPECT_FALSE( VectorUtil::contains( cameraSet._listDrawnProperty, hashed_string( "_priority" ) ) ); // 확장이 그리지 않는 칸은 반사로 남는다

    const ComponentInspectorSet baseSet = subsystem.getOrCreateInspectorsForType( *Component::StaticType() );
    SW_EXPECT_TRUE( baseSet._listInspector.empty() );
    SW_EXPECT_TRUE( baseSet._listDrawnProperty.empty() );
}

SW_TEST_FILE_END()
