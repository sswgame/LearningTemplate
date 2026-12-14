// 직렬화 글 칸 — 글(`string`)은 끝 공백을 값으로 지키고 이름(`hashed_string`)은 자르며, 저작 로드는 모르는 칸 · 모양 틀린 원소를 거절하고 복원은 그 원소만 버린다(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSerializationText )

/**
 * @brief [SerializationTextTest] 글 칸(`string`)은 끝 공백을 값으로 지키고, 이름 칸(`hashed_string`)은 자른다
 * @details 맡아 둔 원문(`MissingComponent::_originalText`)처럼 줄바꿈으로 끝나는 글이 왕복에서 바뀌지 않아야 한다.
 */
SW_TEST_CASE( SerializationTextTest, StringKeepsTrailingWhitespaceButNamesAreTrimmed )
{
    const sw::SerializeContext context = sw::SerializeContext::deriveFromDefault( sw::SerializePurpose::Authoring );

    const sw::SerializeContext::TextReadFn* pReadString = context.findTextReader( sw::hashed_string( sw::PredefinedNameType::NameType_string ) );
    SW_REQUIRE_NOT_NULL( pReadString );
    sw::string text;
    SW_EXPECT_TRUE( ( *pReadString )( &text, "  <A/>\n" ) );
    SW_EXPECT_EQUAL( sw::string( "  <A/>\n" ), text );
    SW_EXPECT_TRUE( ( *pReadString )( &text, "\"quoted\"" ) );
    SW_EXPECT_EQUAL( sw::string( "quoted" ), text );

    const sw::SerializeContext::TextReadFn* pReadName = context.findTextReader( sw::hashed_string( sw::PredefinedNameType::NameType_hashed_string ) );
    SW_REQUIRE_NOT_NULL( pReadName );
    sw::hashed_string name;
    SW_EXPECT_TRUE( ( *pReadName )( &name, "  Muzzle\n" ) );
    SW_EXPECT_EQUAL( sw::string( "Muzzle" ), sw::string( name.c_str() ) );
}

/**
 * @brief [SerializationTextTest] JSON 컴포넌트 목록의 모양 틀린 원소는 저작 로드가 거절하고, 떠 둔 상태의 복원은 그 원소만 버리고 나머지 컴포넌트를 읽는다
 * @details `{ "타입이름": {...} }` 꼴이 아닌 원소(`42`)를 목록 앞에 끼워 넣는다. 그 원소는 orphan 이 된다. 저작 로드(`load`)는 엄격 읽기라 실패하고 읽기 전 상태로 돌아간다.
 */
SW_TEST_CASE( SerializationTextTest, MalformedOwnedPointerElementDropsOnlyThatElement )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "MalformedElementHost" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    pObject->addComponent<sw::SceneComponent>();

    const sw::expected<sw::string> saved = sw::ObjectStateSerializer::save( pObject, sw::SerializeFormat::JSON, sw::ObjectSaveParams{ sw::SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( saved.has_value() );
    sw::string state    = *saved;
    size_t     position = state.find( "\"SceneComponent\"" );
    SW_REQUIRE_TRUE( position != sw::string::npos );
    const auto isBlank = []( sw::string::value_type character )
    { return character == ' ' || character == '\n' || character == '\r' || character == '\t'; };
    while ( position > 0 && isBlank( state[position - 1] ) )
    {
        --position;
    }
    SW_REQUIRE_TRUE( position > 0 && state[position - 1] == '{' );
    state.insert( position - 1, "42," );

    SW_EXPECT_LOG( "Serialization.MalformedOwnedPointerElement" );
    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_LOG( "ObjectStateSerializer.StateCouldNotRead" );
    SW_EXPECT_FALSE( sw::ObjectStateSerializer::load( pObject, state, sw::SerializeFormat::JSON, sw::ObjectLoadContext{ sw::SerializePurpose::Authoring } ) );
    SW_EXPECT_NOT_NULL( pObject->getComponent<sw::SceneComponent>() ); // 읽기 전 상태로 돌아갔다

    SW_EXPECT_LOG( "Schema.FieldsDropped" ); // 복원은 버린 원소를 로드 끝에 버린 칸 보고로 알린다
    SW_REQUIRE_TRUE( sw::ObjectStateSerializer::restore( pObject, state, sw::SerializeFormat::JSON, sw::ObjectLoadContext{ sw::SerializePurpose::Authoring } ) );
    SW_EXPECT_NOT_NULL( pObject->getComponent<sw::SceneComponent>() );
}

/**
 * @brief [SerializationTextTest] 씬 · 프리팹 XML 로드는 타입에 없는 속성을 거절하고, 대소문자만 다른 속성은 그 칸으로 읽는다
 * @details 칸 이름을 바꾼 뒤 옛 속성이 남은 파일이 기본값으로 조용히 읽히면 안 된다(JSON 읽기와 같은 판정). 변이: 저작 로드를 소프트 읽기로 되돌리면 첫 로드가 통과한다.
 */
SW_TEST_CASE( SerializationTextTest, XMLLoadRejectsUnknownAttributeButAcceptsCaseVariant )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "UnknownAttributeHost" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    const sw::expected<sw::string> saved = sw::ObjectStateSerializer::save( pObject, sw::SerializeFormat::XML, sw::ObjectSaveParams{ sw::SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( saved.has_value() );
    const size_t namePosition = saved->find( "_name=\"" );
    SW_REQUIRE_TRUE( namePosition != sw::string::npos );

    sw::string unknown = *saved;
    unknown.insert( namePosition, "_retiredField=\"1\" " );
    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_FALSE( sw::ObjectStateSerializer::load( pObject, unknown, sw::SerializeFormat::XML, sw::ObjectLoadContext{ sw::SerializePurpose::Authoring } ) );

    sw::string caseVariant = *saved;
    caseVariant.replace( namePosition, 5, "_NAME" );
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    SW_EXPECT_TRUE( sw::ObjectStateSerializer::load( pObject, caseVariant, sw::SerializeFormat::XML, sw::ObjectLoadContext{ sw::SerializePurpose::Authoring } ) );
    SW_EXPECT_EQUAL( sw::string( "UnknownAttributeHost" ), sw::string( pObject->getName().c_str() ) );
}

/**
 * @brief [SerializationTextTest] 오브젝트 상태의 글 저장(XML · JSON)은 결과를 expected 로 돌려준다 — 실패는 빈 글이 아니라 까닭이다
 * @details 예전에는 두 형식 모두 실패를 빈 글로 돌려줘 호출처마다 `empty()` 로 실패를 읽었다(JSON 은 까닭을 로그로만 남겼다). 변이: 없는 오브젝트에 빈 글을 돌려주면 컴파일이 깨진다(형식이 막는다).
 */
SW_TEST_CASE( SerializationTextTest, TextSaveReturnsExpected )
{
    const sw::ObjectSaveParams     params{ sw::SerializePurpose::Authoring };
    const sw::expected<sw::string> missing = sw::ObjectStateSerializer::save( nullptr, sw::SerializeFormat::XML, params );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().kind() == sw::ErrorKind::InvalidArgument );
    SW_EXPECT_FALSE( sw::ObjectStateSerializer::save( nullptr, sw::SerializeFormat::JSON, params ).has_value() );

    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "SavedHost" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const sw::expected<sw::string> xml = sw::ObjectStateSerializer::save( pObject, sw::SerializeFormat::XML, params );
    SW_REQUIRE_TRUE( xml.has_value() );
    SW_EXPECT_TRUE( xml->find( "SavedHost" ) != sw::string::npos );
    const sw::expected<sw::string> json = sw::ObjectStateSerializer::save( pObject, sw::SerializeFormat::JSON, params );
    SW_REQUIRE_TRUE( json.has_value() );
    SW_EXPECT_TRUE( json->find( "SavedHost" ) != sw::string::npos );
}

SW_TEST_FILE_END()
