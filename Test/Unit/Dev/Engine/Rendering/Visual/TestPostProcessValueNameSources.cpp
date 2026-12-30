// PropertyNameSourceTest — 후처리 볼륨의 덮어쓰기 목록이 고르는 출처(`PostProcessValue`): 이름은 값 칸 그대로이고, 리플렉션 검증이 값 칸에 없는 이름을 오류로 적는다.
#include "pch.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPostProcessValueNameSources )

using namespace sw;

/** @brief [PropertyNameSourceTest] PostProcessValue 는 `PostProcessSettings` 의 칸을 모두 내고, 볼륨 검증은 그 밖의 덮어쓰기 이름만 오류로 적는다 */
SW_TEST_CASE( PropertyNameSourceTest, PostProcessOverridesMustNameValues )
{
    vector<hashed_string> listName;
    SW_REQUIRE_TRUE( PropertyNameSource::collectNames( hashed_string( "PostProcessValue" ), listName ) );
    SW_EXPECT_EQUAL( PostProcessSettings::StaticType()->getProperties().size(), listName.size() );

    GameObject                 owner;
    PostProcessVolumeComponent volume{ owner };
    const TypeInfo*            pType    = PostProcessVolumeComponent::StaticType();
    const TypeRegistry&        registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    ValidationContext          context;
    volume.setSettings( PostProcessSettings{}, { SW_PROPERTY_NAME( PostProcessSettings, _saturation ), SW_PROPERTY_NAME( PostProcessSettings, _bloomDirtMask ) } );
    SW_EXPECT_EQUAL( 0u, ReflectionValidation::validateObject( *pType, &volume, context, registry ) );

    volume.setSettings( PostProcessSettings{}, { SW_PROPERTY_NAME( PostProcessSettings, _saturation ), PropertyName::fromData( hashed_string( "_noSuchPostProcessValue" ) ) } );
    SW_EXPECT_EQUAL( 1u, ReflectionValidation::validateObject( *pType, &volume, context, registry ) );
}

SW_TEST_FILE_END()
