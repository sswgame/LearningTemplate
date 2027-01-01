// PrefabRequiredPropertiesTest — 프리팹 기반 + override 를 합친 상태에서 필수 칸(Required)을 본다. 필수 칸을 가진 컴포넌트(애니메이션 단)를 쓰므로
// 월드 단(Object/Prefab) 테스트가 아니라 여기에 둔다 — 아래 층 부분은 위 층 헤더를 include 하지 못한다(EngineLayers.toml).
#include "pch.h"

#include "Engine/Animation/Component/LocomotionWarpingComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPrefabRequiredParams )

using namespace sw;

namespace
{
    string makeOverrides( string_view instance, string_view base )
    {
        string overrides;
        SW_EXPECT_TRUE( PrefabOverrides::computeOverrides( instance, base, overrides ).has_value() );
        return overrides;
    }
} // namespace

/**
 * @brief [PrefabRequiredPropertiesTest] 필수 칸(`PROPERTY( Required )`)은 합친 상태에서 본다 — override 가 다른 칸만 적어도 기반에 있으면 읽고,
 *        기반에도 없으면 오류 id 를 남기고 읽지 않는다(초기값이 데이터를 대신하지 않는다)
 */
SW_TEST_CASE( PrefabRequiredPropertiesTest, RequiredPropertiesAreCheckedOnTheMergedState )
{
    static constexpr const utf8* kWritten = R"(<GameObject _schemaVersion="0" _name="Walker" _bActive="true"><_listComponent>)"
                                            R"(<LocomotionWarpingComponent _componentName="LocomotionWarpingComponent" _bStrideWarping="true" _speedCurve="Speed"/>)"
                                            R"(</_listComponent></GameObject>)";
    static constexpr const utf8* kMissing = R"(<GameObject _schemaVersion="0" _name="Walker" _bActive="true"><_listComponent>)"
                                            R"(<LocomotionWarpingComponent _componentName="LocomotionWarpingComponent" _bStrideWarping="true"/>)"
                                            R"(</_listComponent></GameObject>)";
    string                       instance = kWritten;
    instance.replace( instance.find( "_bStrideWarping=\"true\"" ), 22, "_bStrideWarping=\"false\"" );
    const string overrides = makeOverrides( instance, kWritten );
    SW_REQUIRE_TRUE( overrides.find( "_speedCurve" ) == string::npos ); // override 는 바꾼 칸만 적는다

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    string merged;
    SW_REQUIRE_TRUE( PrefabOverrides::tryMakeInstanceState( kWritten, overrides, "Walker", merged ) );
    SW_EXPECT_TRUE( ObjectStateSerializer::load( pObject, merged, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    SW_EXPECT_NOT_NULL( pObject->getComponent<LocomotionWarpingComponent>() );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_REQUIRE_TRUE( PrefabOverrides::tryMakeInstanceState( kMissing, overrides, "Walker", merged ) );
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, merged, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );

    // 적혀 있어도 빈 이름은 빠진 것이다(에디터가 빈 칸을 속성으로 적는 길) — XML · JSON 이 같은 판정을 지난다.
    string empty = kWritten;
    empty.replace( empty.find( "_speedCurve=\"Speed\"" ), 19, "_speedCurve=\"\"" );
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, empty, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, R"({"_schemaVersion":0,"_name":"Walker","_listComponent":[{"LocomotionWarpingComponent":{"_speedCurve":""}}]})", SerializeFormat::JSON,
                                                  ObjectLoadContext{ SerializePurpose::Authoring } ) );
}

/** @brief [PrefabRequiredPropertiesTest] 필수 칸이 빈 상태는 에셋 읽기(`ObjectStateSerializer::load`)가 거절하고, 떠 둔 상태의 복원(`ObjectStateSerializer::restore`)은 읽는다(되돌리기 · 인스턴스 갱신 · 떠 둔 셀) */
SW_TEST_CASE( PrefabRequiredPropertiesTest, RestorePathReadsEmptyRequiredAssetPathRefuses )
{
    static constexpr const utf8* kEmpty = R"(<GameObject _schemaVersion="0" _name="Walker" _bActive="true"><_listComponent>)"
                                          R"(<LocomotionWarpingComponent _componentName="LocomotionWarpingComponent" _bStrideWarping="false" _speedCurve=""/>)"
                                          R"(</_listComponent></GameObject>)";
    GameObjectManager            manager;
    GameObject*                  pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    SW_EXPECT_LOG( "ObjectValidation.Issue" ); // 복원은 읽되 읽은 뒤 검증이 빈 필수 칸을 경고한다(다음 에셋 읽기가 거절한다)
    SW_REQUIRE_TRUE( ObjectStateSerializer::restore( pObject, kEmpty, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    SW_EXPECT_NOT_NULL( pObject->getComponent<LocomotionWarpingComponent>() );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, kEmpty, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
}

/** @brief [PrefabRequiredPropertiesTest] 컴포넌트 칸의 `Min` · `Max` 밖 값은 XML · JSON 에셋 읽기가 거절한다 — 결함이면 XML 만 조용히 읽혀 쿠킹본(바이너리)에서야 진다 */
SW_TEST_CASE( PrefabRequiredPropertiesTest, ComponentValueOutOfRangeIsRejected )
{
    static constexpr const utf8* kOutOfRange = R"(<GameObject _schemaVersion="0" _name="Walker" _bActive="true"><_listComponent>)"
                                               R"(<LocomotionWarpingComponent _componentName="LocomotionWarpingComponent" _speedCurve="Speed" _minPlayRate="9"/>)"
                                               R"(</_listComponent></GameObject>)";
    GameObjectManager            manager;
    GameObject*                  pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, kOutOfRange, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    SW_EXPECT_NULL( pObject->getComponent<LocomotionWarpingComponent>() ); // 거절한 컴포넌트를 남기지 않는다

    SW_EXPECT_LOG( "ObjectReadSession.OwnedPointerListCould" ); // JSON 은 원소를 읽다 거절해 목록 칸째 진다
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, R"({"_schemaVersion":0,"_name":"Walker","_listComponent":[{"LocomotionWarpingComponent":{"_speedCurve":"Speed","_minPlayRate":9}}]})",
                                                  SerializeFormat::JSON, ObjectLoadContext{ SerializePurpose::Authoring } ) );
}

/** @brief [PrefabRequiredPropertiesTest] 코드로 붙인 컴포넌트는 플레이를 시작할 때 빈 필수 칸을 오류로 알린다 — 로드의 필수 칸 검사를 지나지 않아 반만 채운 채 돌던 것이다. 채우면 알리지 않는다 */
SW_TEST_CASE( PrefabRequiredPropertiesTest, BeginPlayReportsEmptyRequiredNames )
{
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" );
    GameObjectManager           manager;
    LocomotionWarpingComponent* pWarping = manager.createGameObject( hashed_string( "Walker" ) )->addComponent<LocomotionWarpingComponent>();
    SW_REQUIRE_NOT_NULL( pWarping );
    SW_EXPECT_EQUAL( 1u, ObjectValidation::reportEmptyRequired( *pWarping ) );
    const PropertyInfo* pCurve = LocomotionWarpingComponent::StaticType()->findProperty( hashed_string( "_speedCurve" ) );
    SW_REQUIRE_NOT_NULL( pCurve );
    *pCurve->getValuePointer<hashed_string>( static_cast<void*>( pWarping ) ) = hashed_string( "Speed" );
    SW_EXPECT_EQUAL( 0u, ObjectValidation::reportEmptyRequired( *pWarping ) );
}

SW_TEST_FILE_END()
